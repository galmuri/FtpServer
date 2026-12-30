/*
 * tls.c - Schannel(SSPI) 기반 TLS 서버 (명시적 FTPS: AUTH TLS)
 *
 * - 인증서: 현재 사용자 "개인(MY)" 저장소
 *     설정(TlsCert = SHA-1 지문)이 비어 있거나 찾을 수 없으면 자체 서명 인증서를 만들어 저장
 * - 프로토콜: 설정 TlsVersion (0 = TLS 1.2 이상, 1 = 1.3만, 2 = 1.2만), SCH_USE_STRONG_CRYPTO
 *     TLS 1.3 은 Windows 11 / Server 2022 이상 Schannel 에서만 (SCH_CREDENTIALS 사용)
 * - 연결 단위: 핸드셰이크(AcceptSecurityContext), Encrypt/DecryptMessage, close_notify
 */
#include "tls.h"
#include <cryptuiapi.h>

#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "cryptui.lib")

#define TLS_IN_CAP   (64 * 1024)
#define ASC_FLAGS    (ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY | \
                      ASC_REQ_EXTENDED_ERROR | ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM)
#define ENC_TYPES    (X509_ASN_ENCODING | PKCS_7_ASN_ENCODING)

extern volatile LONG g_stopping;

/* ---- TLS 1.3 용 정의 (VS2015 의 SDK 에는 없음, Windows 10 1809+ schannel.h 와 같은 배치) ---- */
#ifndef SP_PROT_TLS1_3_SERVER
#define SP_PROT_TLS1_3_SERVER  0x00001000
#endif
#ifndef SP_PROT_TLS1_3_CLIENT
#define SP_PROT_TLS1_3_CLIENT  0x00002000
#endif
#define FTP_SCH_CREDENTIALS_VERSION 0x00000005

typedef struct {
    DWORD  cAlpnIds;
    void  *rgstrAlpnIds;            /* PUNICODE_STRING */
    DWORD  grbitDisabledProtocols;
    DWORD  cDisabledCrypto;
    void  *pDisabledCrypto;         /* PCRYPTO_SETTINGS */
    DWORD  dwFlags;
} FTP_TLS_PARAMETERS;

typedef struct {
    DWORD           dwVersion;
    DWORD           dwCredFormat;
    DWORD           cCreds;
    PCCERT_CONTEXT *paCred;
    HCERTSTORE      hRootStore;
    DWORD           cMappers;
    void          **aphMappers;
    DWORD           dwSessionLifespan;
    DWORD           dwFlags;
    DWORD           cTlsParameters;
    FTP_TLS_PARAMETERS *pTlsParameters;
} FTP_SCH_CREDENTIALS;

static CRITICAL_SECTION s_lock;
static BOOL             s_lockInit;
static CredHandle       s_cred;
static BOOL             s_credValid;
static PCCERT_CONTEXT   s_cert;

static void LockInit(void)
{
    if (!s_lockInit) { InitializeCriticalSection(&s_lock); s_lockInit = TRUE; }
}

/* ================================================================== */
/*  인증서                                                             */
/* ================================================================== */
static void HashToHex(const BYTE *h, DWORD n, WCHAR *out)
{
    static const WCHAR hx[] = L"0123456789ABCDEF";
    DWORD i;
    for (i = 0; i < n; i++) { out[i * 2] = hx[h[i] >> 4]; out[i * 2 + 1] = hx[h[i] & 15]; }
    out[n * 2] = 0;
}

static BOOL HexToHash(const WCHAR *hex, BYTE *h, DWORD n)
{
    DWORD i;
    if (wcslen(hex) != n * 2) return FALSE;
    for (i = 0; i < n * 2; i++) {
        WCHAR c = hex[i];
        int v = (c >= L'0' && c <= L'9') ? c - L'0' :
                (c >= L'A' && c <= L'F') ? c - L'A' + 10 :
                (c >= L'a' && c <= L'f') ? c - L'a' + 10 : -1;
        if (v < 0) return FALSE;
        if (i & 1) h[i / 2] = (BYTE)(h[i / 2] | v);
        else       h[i / 2] = (BYTE)(v << 4);
    }
    return TRUE;
}

static BOOL CertThumb(PCCERT_CONTEXT c, WCHAR *out)
{
    BYTE  h[20];
    DWORD cb = sizeof(h);
    if (!CertGetCertificateContextProperty(c, CERT_HASH_PROP_ID, h, &cb) || cb != 20) return FALSE;
    HashToHex(h, 20, out);
    return TRUE;
}

static HCERTSTORE OpenMyStore(DWORD location)
{
    DWORD fl = location | CERT_STORE_OPEN_EXISTING_FLAG;
    if (location == CERT_SYSTEM_STORE_LOCAL_MACHINE) fl |= CERT_STORE_READONLY_FLAG;   /* 관리자 권한 없이 읽기만 */
    return CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, fl, L"MY");
}

static PCCERT_CONTEXT FindCertByThumb(const WCHAR *hex)
{
    BYTE h[20];
    CRYPT_HASH_BLOB blob;
    PCCERT_CONTEXT c = NULL;
    HCERTSTORE st;
    DWORD locs[2] = { CERT_SYSTEM_STORE_CURRENT_USER, CERT_SYSTEM_STORE_LOCAL_MACHINE };
    int i;

    if (!HexToHash(hex, h, 20)) return NULL;
    blob.cbData = 20;
    blob.pbData = h;
    for (i = 0; i < 2 && !c; i++) {
        st = OpenMyStore(locs[i]);
        if (!st) continue;
        c = CertFindCertificateInStore(st, ENC_TYPES, 0, CERT_FIND_SHA1_HASH, &blob, NULL);
        CertCloseStore(st, 0);
    }
    return c;
}

static BOOL CertHasPrivateKey(PCCERT_CONTEXT c)
{
    HCRYPTPROV_OR_NCRYPT_KEY_HANDLE hKey = 0;
    DWORD spec = 0;
    BOOL  mustFree = FALSE;
    return CryptAcquireCertificatePrivateKey(c, CRYPT_ACQUIRE_CACHE_FLAG | CRYPT_ACQUIRE_SILENT_FLAG |
                                             CRYPT_ACQUIRE_ALLOW_NCRYPT_KEY_FLAG, NULL, &hKey, &spec, &mustFree);
}

/* 이전에 이 프로그램이 만든 자체 서명 인증서(와 키) 정리 */
static void DeleteOldSelfSigned(HCERTSTORE st, PCCERT_CONTEXT keep)
{
    PCCERT_CONTEXT c = NULL;
    for (;;) {
        c = CertFindCertificateInStore(st, ENC_TYPES, 0, CERT_FIND_SUBJECT_STR_W, L"PersonalFtpServer", c);
        if (!c) break;
        if (keep && CertCompareCertificate(ENC_TYPES, c->pCertInfo, keep->pCertInfo)) continue;
        {
            BYTE  buf[1024];
            DWORD cb = sizeof(buf);
            if (CertGetCertificateContextProperty(c, CERT_KEY_PROV_INFO_PROP_ID, buf, &cb)) {
                CRYPT_KEY_PROV_INFO *kpi = (CRYPT_KEY_PROV_INFO *)buf;
                HCRYPTPROV hp;
                if (kpi->pwszContainerName && wcsncmp(kpi->pwszContainerName, TLS_KEY_CONTAINER, wcslen(TLS_KEY_CONTAINER)) == 0)
                    CryptAcquireContextW(&hp, kpi->pwszContainerName, kpi->pwszProvName, kpi->dwProvType, CRYPT_DELETEKEYSET);
            }
        }
        CertDeleteCertificateFromStore(CertDuplicateCertificateContext(c));
    }
}

/* 자체 서명 인증서 생성 → 현재 사용자 MY 저장소에 저장. 지문(hex) 반환 */
static BOOL MakeSelfSigned(WCHAR *thumbOut, int years)
{
    HCRYPTPROV hProv = 0;
    HCRYPTKEY  hKey = 0;
    WCHAR      container[96];
    BYTE      *nameBuf = NULL, ekuBuf[64];
    DWORD      cbName = 0, cbEku = sizeof(ekuBuf);
    CERT_NAME_BLOB name;
    CRYPT_KEY_PROV_INFO kpi;
    CRYPT_ALGORITHM_IDENTIFIER alg;
    CERT_ENHKEY_USAGE eku;
    LPSTR      ekuOids[1] = { szOID_PKIX_KP_SERVER_AUTH };
    CERT_EXTENSION ext;
    CERT_EXTENSIONS exts;
    SYSTEMTIME st, et;
    FILETIME   ft;
    ULARGE_INTEGER u;
    PCCERT_CONTEXT c = NULL, added = NULL;
    HCERTSTORE store;
    CRYPT_DATA_BLOB fn;
    BOOL ok = FALSE;

    _snwprintf(container, 96, L"%s-%08X", TLS_KEY_CONTAINER, GetTickCount() ^ GetCurrentProcessId());
    container[95] = 0;

    if (!CryptAcquireContextW(&hProv, container, MS_ENH_RSA_AES_PROV_W, PROV_RSA_AES, CRYPT_NEWKEYSET)) {
        LogMsg(LOG_ERR, 0, L"TLS: 키 컨테이너 생성 실패 (0x%08X)", GetLastError());
        return FALSE;
    }
    if (!CryptGenKey(hProv, AT_KEYEXCHANGE, (2048 << 16) | CRYPT_EXPORTABLE, &hKey)) {
        LogMsg(LOG_ERR, 0, L"TLS: RSA 키 생성 실패 (0x%08X)", GetLastError());
        goto done;
    }
    CryptDestroyKey(hKey);

    if (!CertStrToNameW(X509_ASN_ENCODING, TLS_SUBJECT, CERT_X500_NAME_STR, NULL, NULL, &cbName, NULL)) goto done;
    nameBuf = (BYTE *)malloc(cbName);
    if (!nameBuf || !CertStrToNameW(X509_ASN_ENCODING, TLS_SUBJECT, CERT_X500_NAME_STR, NULL, nameBuf, &cbName, NULL)) goto done;
    name.cbData = cbName;
    name.pbData = nameBuf;

    ZeroMemory(&kpi, sizeof(kpi));
    kpi.pwszContainerName = container;
    kpi.pwszProvName = MS_ENH_RSA_AES_PROV_W;
    kpi.dwProvType = PROV_RSA_AES;
    kpi.dwKeySpec = AT_KEYEXCHANGE;

    ZeroMemory(&alg, sizeof(alg));
    alg.pszObjId = szOID_RSA_SHA256RSA;

    eku.cUsageIdentifier = 1;
    eku.rgpszUsageIdentifier = ekuOids;
    if (!CryptEncodeObject(X509_ASN_ENCODING, X509_ENHANCED_KEY_USAGE, &eku, ekuBuf, &cbEku)) goto done;
    ext.pszObjId = szOID_ENHANCED_KEY_USAGE;
    ext.fCritical = FALSE;
    ext.Value.cbData = cbEku;
    ext.Value.pbData = ekuBuf;
    exts.cExtension = 1;
    exts.rgExtension = &ext;

    /* 유효기간: 어제 ~ years 년 후 (2050년 이후는 CryptoAPI 가 GeneralizedTime 으로 인코딩) */
    if (years < 1 || years > 99) years = 10;
    GetSystemTimeAsFileTime(&ft);
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart -= 24ULL * 3600 * 10000000ULL;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    FileTimeToSystemTime(&ft, &st);
    et = st;
    et.wYear = (WORD)(et.wYear + years);
    if (et.wMonth == 2 && et.wDay == 29) et.wDay = 28;

    c = CertCreateSelfSignCertificate(0, &name, 0, &kpi, &alg, &st, &et, &exts);
    if (!c) {
        LogMsg(LOG_ERR, 0, L"TLS: 자체 서명 인증서 생성 실패 (0x%08X)", GetLastError());
        goto done;
    }

    store = OpenMyStore(CERT_SYSTEM_STORE_CURRENT_USER);
    if (!store) store = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0, CERT_SYSTEM_STORE_CURRENT_USER, L"MY");
    if (!store) goto done;
    if (CertAddCertificateContextToStore(store, c, CERT_STORE_ADD_REPLACE_EXISTING, &added)) {
        /* 키 연결 정보가 저장되도록 다시 설정 */
        CertSetCertificateContextProperty(added, CERT_KEY_PROV_INFO_PROP_ID, 0, &kpi);
        fn.pbData = (BYTE *)L"Personal FTP Server (FTPS)";
        fn.cbData = (DWORD)((wcslen(L"Personal FTP Server (FTPS)") + 1) * sizeof(WCHAR));
        CertSetCertificateContextProperty(added, CERT_FRIENDLY_NAME_PROP_ID, 0, &fn);
        DeleteOldSelfSigned(store, added);
        ok = CertThumb(added, thumbOut);
        CertFreeCertificateContext(added);
    }
    CertCloseStore(store, 0);
    if (ok) LogMsg(LOG_SYS, 0, L"TLS: 자체 서명 인증서를 만들었습니다 (SHA-1 %s, %d년)", thumbOut, years);

done:
    if (c) CertFreeCertificateContext(c);
    free(nameBuf);
    if (hProv) CryptReleaseContext(hProv, 0);
    return ok;
}

/* ================================================================== */
/*  서버 자격 증명                                                     */
/* ================================================================== */
/* 서버 TLS 1.3 지원 OS: Windows 11(22000) / Server 2022(20348) 이상 */
BOOL Tls_Os13(void)
{
    typedef LONG (WINAPI *RTLGETVERSION)(OSVERSIONINFOW *);
    static int cached = -1;
    if (cached < 0) {
        OSVERSIONINFOW vi;
        RTLGETVERSION fn = (RTLGETVERSION)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
        ZeroMemory(&vi, sizeof(vi));
        vi.dwOSVersionInfoSize = sizeof(vi);
        cached = (fn && fn(&vi) == 0 && vi.dwMajorVersion >= 10 && vi.dwBuildNumber >= 20348) ? 1 : 0;
    }
    return cached == 1;
}

static BOOL AcquireCred(PCCERT_CONTEXT cert)
{
    SCHANNEL_CRED sc;
    TimeStamp ts;
    SECURITY_STATUS ss = SEC_E_INTERNAL_ERROR;
    CredHandle h;
    int   mode;
    DWORD allow;
    BOOL  done = FALSE;
    const WCHAR *desc;

    EnterCriticalSection(&g_cfgLock);
    mode = g_cfg.tlsVersion;
    LeaveCriticalSection(&g_cfgLock);

    allow = (mode == 1) ? SP_PROT_TLS1_3_SERVER :
            (mode == 2) ? SP_PROT_TLS1_2_SERVER : (SP_PROT_TLS1_2_SERVER | SP_PROT_TLS1_3_SERVER);
    if (!Tls_Os13() && (allow & SP_PROT_TLS1_3_SERVER)) {
        if (mode == 1)
            LogMsg(LOG_ERR, 0, L"TLS: 이 Windows 는 서버 TLS 1.3 을 지원하지 않아 \"TLS 1.3만\" 대신 TLS 1.2 로 동작합니다. (Windows 11 / Server 2022 이상 필요)");
        allow = SP_PROT_TLS1_2_SERVER;
    }

    if (allow & SP_PROT_TLS1_3_SERVER) {
        /* TLS 1.3: 새 SCH_CREDENTIALS (허용할 것 외에는 모두 끔) */
        FTP_SCH_CREDENTIALS cr;
        FTP_TLS_PARAMETERS  tp;
        ZeroMemory(&cr, sizeof(cr));
        ZeroMemory(&tp, sizeof(tp));
        tp.grbitDisabledProtocols = ~allow;
        cr.dwVersion = FTP_SCH_CREDENTIALS_VERSION;
        cr.cCreds = 1;
        cr.paCred = &cert;
        cr.dwFlags = SCH_USE_STRONG_CRYPTO;
        cr.cTlsParameters = 1;
        cr.pTlsParameters = &tp;
        ss = AcquireCredentialsHandleW(NULL, UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &cr, NULL, NULL, &h, &ts);
        if (ss == SEC_E_OK) done = TRUE;
        else {
            LogMsg(LOG_ERR, 0, L"TLS: TLS 1.3 자격 증명 생성 실패 (0x%08X) - TLS 1.2 로 동작합니다.", ss);
            allow = SP_PROT_TLS1_2_SERVER;
        }
    }
    if (!done) {
        /* TLS 1.2: 기존 SCHANNEL_CRED (Windows 10 에서 검증된 방식) */
        ZeroMemory(&sc, sizeof(sc));
        sc.dwVersion = SCHANNEL_CRED_VERSION;
        sc.cCreds = 1;
        sc.paCred = &cert;
        sc.grbitEnabledProtocols = SP_PROT_TLS1_2_SERVER;
        sc.dwFlags = SCH_USE_STRONG_CRYPTO;
        ss = AcquireCredentialsHandleW(NULL, UNISP_NAME_W, SECPKG_CRED_INBOUND, NULL, &sc, NULL, NULL, &h, &ts);
    }
    if (ss != SEC_E_OK) {
        LogMsg(LOG_ERR, 0, L"TLS: 자격 증명 생성 실패 (0x%08X) - 인증서의 개인 키를 확인하세요.", ss);
        return FALSE;
    }
    desc = (allow == (SP_PROT_TLS1_2_SERVER | SP_PROT_TLS1_3_SERVER)) ? L"TLS 1.2, 1.3" :
           (allow == SP_PROT_TLS1_3_SERVER) ? L"TLS 1.3" : L"TLS 1.2";
    LogMsg(LOG_SYS, 0, L"TLS: 허용 버전 %s", desc);
    EnterCriticalSection(&s_lock);
    /* 이전 자격 증명은 접속 중인 세션이 쓰고 있을 수 있어 세션이 없을 때만 해제 */
    if (s_credValid && Server_SessionCount() == 0) FreeCredentialsHandle(&s_cred);
    if (s_cert) CertFreeCertificateContext(s_cert);
    s_cred = h;
    s_credValid = TRUE;
    s_cert = CertDuplicateCertificateContext(cert);
    LeaveCriticalSection(&s_lock);
    return TRUE;
}

BOOL Tls_InitServer(void)
{
    WCHAR thumb[64];
    PCCERT_CONTEXT c = NULL;
    BOOL ok;

    LockInit();
    EnterCriticalSection(&g_cfgLock);
    WCPY(thumb, g_cfg.tlsCert);
    LeaveCriticalSection(&g_cfgLock);

    if (thumb[0]) {
        c = FindCertByThumb(thumb);
        if (!c) LogMsg(LOG_ERR, 0, L"TLS: 설정된 인증서(%s)를 찾을 수 없어 자체 서명 인증서를 새로 만듭니다.", thumb);
        else if (!CertHasPrivateKey(c)) {
            LogMsg(LOG_ERR, 0, L"TLS: 인증서(%s)의 개인 키에 접근할 수 없어 자체 서명 인증서를 새로 만듭니다.", thumb);
            CertFreeCertificateContext(c);
            c = NULL;
        }
    }
    if (!c) {
        int years;
        EnterCriticalSection(&g_cfgLock);
        years = g_cfg.tlsYears;
        LeaveCriticalSection(&g_cfgLock);
        if (!MakeSelfSigned(thumb, years)) return FALSE;
        EnterCriticalSection(&g_cfgLock);
        WCPY(g_cfg.tlsCert, thumb);
        LeaveCriticalSection(&g_cfgLock);
        Config_Save();
        c = FindCertByThumb(thumb);
        if (!c) return FALSE;
    }
    if (CertVerifyTimeValidity(NULL, c->pCertInfo) != 0)
        LogMsg(LOG_ERR, 0, L"TLS: 인증서가 만료되었거나 아직 유효하지 않습니다. [설정]에서 새로 만드세요.");
    ok = AcquireCred(c);
    CertFreeCertificateContext(c);
    if (ok) LogMsg(LOG_SYS, 0, L"FTPS 준비 완료 (TLS 1.2, 인증서 SHA-1 %s)", thumb);
    return ok;
}

void Tls_CleanupServer(BOOL force)
{
    LockInit();
    EnterCriticalSection(&s_lock);
    if (s_credValid && (force || Server_SessionCount() == 0)) {
        FreeCredentialsHandle(&s_cred);
        s_credValid = FALSE;
    }
    if (s_cert && !s_credValid) { CertFreeCertificateContext(s_cert); s_cert = NULL; }
    LeaveCriticalSection(&s_lock);
}

BOOL Tls_IsReady(void)
{
    return s_credValid;
}

BOOL Tls_CreateSelfSigned(int years)
{
    WCHAR thumb[64];
    LockInit();
    if (!MakeSelfSigned(thumb, years)) return FALSE;
    EnterCriticalSection(&g_cfgLock);
    WCPY(g_cfg.tlsCert, thumb);
    g_cfg.tlsYears = years;
    LeaveCriticalSection(&g_cfgLock);
    Config_Save();
    return Tls_InitServer();
}

BOOL Tls_SelectCertificate(HWND owner)
{
    HCERTSTORE st;
    PCCERT_CONTEXT c;
    WCHAR thumb[64];

    LockInit();
    st = OpenMyStore(CERT_SYSTEM_STORE_CURRENT_USER);
    if (!st) { MessageBoxW(owner, L"인증서 저장소를 열 수 없습니다.", APP_TITLE, MB_ICONERROR); return FALSE; }
    c = CryptUIDlgSelectCertificateFromStore(st, owner, L"FTPS 인증서 선택",
            L"FTPS 에 사용할 서버 인증서를 선택하세요. (현재 사용자 - 개인 저장소, 개인 키가 있어야 함)", 0, 0, NULL);
    CertCloseStore(st, 0);
    if (!c) return FALSE;
    if (!CertHasPrivateKey(c)) {
        MessageBoxW(owner, L"이 인증서는 개인 키가 없거나 접근할 수 없습니다.", APP_TITLE, MB_ICONWARNING);
        CertFreeCertificateContext(c);
        return FALSE;
    }
    if (!CertThumb(c, thumb)) { CertFreeCertificateContext(c); return FALSE; }
    CertFreeCertificateContext(c);
    EnterCriticalSection(&g_cfgLock);
    WCPY(g_cfg.tlsCert, thumb);
    LeaveCriticalSection(&g_cfgLock);
    Config_Save();
    return Tls_InitServer();
}

void Tls_DescribeCert(WCHAR *out, int cch)
{
    WCHAR subj[128], thumb[64];
    SYSTEMTIME st;
    PCCERT_CONTEXT c = NULL;

    LockInit();
    EnterCriticalSection(&s_lock);
    if (s_cert) c = CertDuplicateCertificateContext(s_cert);
    LeaveCriticalSection(&s_lock);
    if (!c) {
        EnterCriticalSection(&g_cfgLock);
        WCPY(thumb, g_cfg.tlsCert);
        LeaveCriticalSection(&g_cfgLock);
        if (thumb[0]) c = FindCertByThumb(thumb);
    }
    if (!c) {
        _snwprintf(out, cch, L"인증서: 아직 없음 (FTPS 를 켜고 적용하면 자체 서명 인증서를 자동으로 만듭니다)");
        out[cch - 1] = 0;
        return;
    }
    CertGetNameStringW(c, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, subj, 128);
    FileTimeToSystemTime(&c->pCertInfo->NotAfter, &st);
    if (!CertThumb(c, thumb)) WCPY(thumb, L"?");
    _snwprintf(out, cch, L"인증서: %s%s,  만료 %04d-%02d-%02d\nSHA-1: %s",
               subj, wcscmp(subj, L"PersonalFtpServer") == 0 ? L" (자체 서명)" : L"",
               st.wYear, st.wMonth, st.wDay, thumb);
    out[cch - 1] = 0;
    CertFreeCertificateContext(c);
}

/* ================================================================== */
/*  연결 단위                                                          */
/* ================================================================== */
static BOOL SendRaw(SOCKET s, const char *p, int n)
{
    while (n > 0) {
        int r = send(s, p, n, 0);
        if (r <= 0) return FALSE;
        p += r;
        n -= r;
    }
    return TRUE;
}

static BOOL WaitReadable(SOCKET s, DWORD ms, volatile LONG *cancel)
{
    DWORD t0 = GetTickCount();
    for (;;) {
        fd_set fs;
        struct timeval tv = { 0, 250000 };
        int r;
        FD_ZERO(&fs);
        FD_SET(s, &fs);
        r = select(0, &fs, NULL, NULL, &tv);
        if (r > 0) return TRUE;
        if (r < 0) return FALSE;
        if (cancel && *cancel) return FALSE;
        if (g_stopping) return FALSE;
        if (GetTickCount() - t0 > ms) return FALSE;
    }
}

static void FreeConn(TLSCONN *t)
{
    if (t->ctxValid) DeleteSecurityContext(&t->ctx);
    free(t->in);
    free(t->plain);
    free(t->out);
    ZeroMemory(t, sizeof(*t));
}

BOOL Tls_Accept(SOCKET s, TLSCONN *t, const char *pre, int preLen, DWORD timeoutMs, volatile LONG *cancel)
{
    CredHandle cred;
    BOOL needMore;
    SECURITY_STATUS ss;

    ZeroMemory(t, sizeof(*t));
    EnterCriticalSection(&s_lock);
    if (!s_credValid) { LeaveCriticalSection(&s_lock); return FALSE; }
    cred = s_cred;
    LeaveCriticalSection(&s_lock);

    t->inCap = TLS_IN_CAP;
    t->in = (char *)malloc(t->inCap);
    if (!t->in) return FALSE;
    if (pre && preLen > 0 && preLen <= t->inCap) {
        memcpy(t->in, pre, preLen);
        t->inLen = preLen;
    }
    needMore = (t->inLen == 0);

    for (;;) {
        SecBuffer     ib[2], ob[1];
        SecBufferDesc id, od;
        ULONG         attr = 0;
        TimeStamp     ts;

        if (needMore) {
            int n;
            if (t->inLen >= t->inCap) goto fail;
            if (!WaitReadable(s, timeoutMs, cancel)) goto fail;
            n = recv(s, t->in + t->inLen, t->inCap - t->inLen, 0);
            if (n <= 0) goto fail;
            t->inLen += n;
        }

        ib[0].BufferType = SECBUFFER_TOKEN; ib[0].cbBuffer = (ULONG)t->inLen; ib[0].pvBuffer = t->in;
        ib[1].BufferType = SECBUFFER_EMPTY; ib[1].cbBuffer = 0;               ib[1].pvBuffer = NULL;
        id.ulVersion = SECBUFFER_VERSION; id.cBuffers = 2; id.pBuffers = ib;
        ob[0].BufferType = SECBUFFER_TOKEN; ob[0].cbBuffer = 0; ob[0].pvBuffer = NULL;
        od.ulVersion = SECBUFFER_VERSION; od.cBuffers = 1; od.pBuffers = ob;

        ss = AcceptSecurityContext(&cred, t->ctxValid ? &t->ctx : NULL, &id, ASC_FLAGS, 0,
                                   &t->ctx, &od, &attr, &ts);

        if (ss == SEC_E_INCOMPLETE_MESSAGE) { needMore = TRUE; continue; }
        if (ss == SEC_E_OK || ss == SEC_I_CONTINUE_NEEDED) t->ctxValid = TRUE;
        if (ob[0].pvBuffer) {
            if (ob[0].cbBuffer) SendRaw(s, (const char *)ob[0].pvBuffer, (int)ob[0].cbBuffer);
            FreeContextBuffer(ob[0].pvBuffer);
        }
        if (ss != SEC_E_OK && ss != SEC_I_CONTINUE_NEEDED) {
            LogMsg(LOG_ERR, 0, L"TLS 핸드셰이크 실패 (0x%08X)", ss);
            goto fail;
        }

        if (ib[1].BufferType == SECBUFFER_EXTRA && ib[1].cbBuffer > 0) {
            memmove(t->in, t->in + (t->inLen - ib[1].cbBuffer), ib[1].cbBuffer);
            t->inLen = (int)ib[1].cbBuffer;
        } else {
            t->inLen = 0;
        }

        if (ss == SEC_E_OK) break;
        needMore = (t->inLen == 0);
    }

    t->cred = cred;
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_STREAM_SIZES, &t->sizes) != SEC_E_OK) goto fail;
    t->plain = (char *)malloc(t->sizes.cbMaximumMessage + 16);
    t->out = (char *)malloc(t->sizes.cbHeader + t->sizes.cbMaximumMessage + t->sizes.cbTrailer + 16);
    if (!t->plain || !t->out) goto fail;
    {
        SecPkgContext_ConnectionInfo ci;
        ZeroMemory(&ci, sizeof(ci));
        if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CONNECTION_INFO, &ci) == SEC_E_OK)
            t->tls13 = (ci.dwProtocol & (SP_PROT_TLS1_3_SERVER | SP_PROT_TLS1_3_CLIENT)) != 0;
    }
    t->active = TRUE;
    return TRUE;

fail:
    FreeConn(t);
    return FALSE;
}

BOOL Tls_Send(SOCKET s, TLSCONN *t, const char *p, int n)
{
    if (!t->active) return FALSE;
    while (n > 0) {
        int chunk = n > (int)t->sizes.cbMaximumMessage ? (int)t->sizes.cbMaximumMessage : n;
        SecBuffer b[4];
        SecBufferDesc d;
        SECURITY_STATUS ss;
        char *o = t->out;

        memcpy(o + t->sizes.cbHeader, p, chunk);
        b[0].BufferType = SECBUFFER_STREAM_HEADER;  b[0].cbBuffer = t->sizes.cbHeader;  b[0].pvBuffer = o;
        b[1].BufferType = SECBUFFER_DATA;           b[1].cbBuffer = (ULONG)chunk;       b[1].pvBuffer = o + t->sizes.cbHeader;
        b[2].BufferType = SECBUFFER_STREAM_TRAILER; b[2].cbBuffer = t->sizes.cbTrailer; b[2].pvBuffer = o + t->sizes.cbHeader + chunk;
        b[3].BufferType = SECBUFFER_EMPTY;          b[3].cbBuffer = 0;                  b[3].pvBuffer = NULL;
        d.ulVersion = SECBUFFER_VERSION; d.cBuffers = 4; d.pBuffers = b;
        ss = EncryptMessage(&t->ctx, 0, &d, 0);
        if (ss != SEC_E_OK) return FALSE;
        if (!SendRaw(s, o, (int)(b[0].cbBuffer + b[1].cbBuffer + b[2].cbBuffer))) return FALSE;
        p += chunk;
        n -= chunk;
    }
    return TRUE;
}

/* 버퍼에 완전한 TLS 레코드가 하나 이상 있는가 */
static BOOL HaveFullRecord(const TLSCONN *t)
{
    const unsigned char *b = (const unsigned char *)t->in;
    int len;
    if (t->inLen < 5) return FALSE;
    len = (b[3] << 8) | b[4];
    return t->inLen >= 5 + len;
}

BOOL Tls_Pending(const TLSCONN *t)
{
    if (!t || !t->active) return FALSE;
    return (t->plainLen > t->plainOff) || HaveFullRecord(t);
}

/* TLS 1.3 핸드셰이크 뒤 메시지(KeyUpdate 등): DecryptMessage 가 SEC_I_RENEGOTIATE 를 주면
   남은 데이터를 AcceptSecurityContext 에 넘겨 처리하고 응답이 있으면 보낸다. */
static BOOL PostHandshake(SOCKET s, TLSCONN *t)
{
    SecBuffer     ib[2], ob[1];
    SecBufferDesc id, od;
    ULONG         attr = 0;
    TimeStamp     ts;
    SECURITY_STATUS ss;

    ib[0].BufferType = SECBUFFER_TOKEN; ib[0].cbBuffer = (ULONG)t->inLen; ib[0].pvBuffer = t->in;
    ib[1].BufferType = SECBUFFER_EMPTY; ib[1].cbBuffer = 0;               ib[1].pvBuffer = NULL;
    id.ulVersion = SECBUFFER_VERSION; id.cBuffers = 2; id.pBuffers = ib;
    ob[0].BufferType = SECBUFFER_TOKEN; ob[0].cbBuffer = 0; ob[0].pvBuffer = NULL;
    od.ulVersion = SECBUFFER_VERSION; od.cBuffers = 1; od.pBuffers = ob;

    ss = AcceptSecurityContext(&t->cred, &t->ctx, &id, ASC_FLAGS, 0, NULL, &od, &attr, &ts);
    if (ob[0].pvBuffer) {
        if (ob[0].cbBuffer) SendRaw(s, (const char *)ob[0].pvBuffer, (int)ob[0].cbBuffer);
        FreeContextBuffer(ob[0].pvBuffer);
    }
    if (ss != SEC_E_OK) {
        LogMsg(LOG_ERR, 0, L"TLS 1.3 후속 메시지 처리 실패 (0x%08X)", ss);
        return FALSE;
    }
    if (ib[1].BufferType == SECBUFFER_EXTRA && ib[1].cbBuffer > 0 && ib[1].cbBuffer <= (ULONG)t->inLen) {
        memmove(t->in, t->in + (t->inLen - ib[1].cbBuffer), ib[1].cbBuffer);
        t->inLen = (int)ib[1].cbBuffer;
    } else {
        t->inLen = 0;
    }
    return TRUE;
}

int Tls_Recv(SOCKET s, TLSCONN *t, char *buf, int max)
{
    if (!t->active) return -1;
    for (;;) {
        if (t->plainLen > t->plainOff) {
            int n = t->plainLen - t->plainOff;
            if (n > max) n = max;
            memcpy(buf, t->plain + t->plainOff, n);
            t->plainOff += n;
            return n;
        }
        if (t->closed) return 0;

        if (t->inLen > 0) {
            SecBuffer b[4];
            SecBufferDesc d;
            SECURITY_STATUS ss;
            int i;

            b[0].BufferType = SECBUFFER_DATA;  b[0].cbBuffer = (ULONG)t->inLen; b[0].pvBuffer = t->in;
            for (i = 1; i < 4; i++) { b[i].BufferType = SECBUFFER_EMPTY; b[i].cbBuffer = 0; b[i].pvBuffer = NULL; }
            d.ulVersion = SECBUFFER_VERSION; d.cBuffers = 4; d.pBuffers = b;
            ss = DecryptMessage(&t->ctx, &d, 0, NULL);

            if (ss == SEC_E_OK || ss == SEC_I_CONTEXT_EXPIRED) {
                SecBuffer *data = NULL, *extra = NULL;
                for (i = 1; i < 4; i++) {
                    if (b[i].BufferType == SECBUFFER_DATA && !data)  data = &b[i];
                    if (b[i].BufferType == SECBUFFER_EXTRA && !extra) extra = &b[i];
                }
                t->plainLen = t->plainOff = 0;
                if (data && data->cbBuffer) {
                    if (data->cbBuffer > t->sizes.cbMaximumMessage + 16) return -1;   /* 방어: 버퍼보다 큰 레코드 */
                    memcpy(t->plain, data->pvBuffer, data->cbBuffer);
                    t->plainLen = (int)data->cbBuffer;
                }
                if (extra && extra->cbBuffer) {
                    memmove(t->in, extra->pvBuffer, extra->cbBuffer);
                    t->inLen = (int)extra->cbBuffer;
                } else {
                    t->inLen = 0;
                }
                if (ss == SEC_I_CONTEXT_EXPIRED) t->closed = TRUE;   /* 상대가 close_notify 보냄 */
                continue;
            }
            if (ss == SEC_I_RENEGOTIATE) {
                SecBuffer *extra = NULL;
                if (!t->tls13) return -1;                           /* TLS 1.2 재협상은 미지원 */
                for (i = 1; i < 4; i++)
                    if (b[i].BufferType == SECBUFFER_EXTRA && !extra) extra = &b[i];
                if (extra && extra->cbBuffer && extra->cbBuffer <= (ULONG)t->inLen) {
                    memmove(t->in, extra->pvBuffer, extra->cbBuffer);
                    t->inLen = (int)extra->cbBuffer;
                } else {
                    t->inLen = 0;
                }
                if (!PostHandshake(s, t)) return -1;
                continue;
            }
            if (ss != SEC_E_INCOMPLETE_MESSAGE) return -1;
        }

        /* 암호문 더 받기 */
        {
            int n;
            if (t->inLen >= t->inCap) return -1;
            n = recv(s, t->in + t->inLen, t->inCap - t->inLen, 0);
            if (n == 0) return 0;
            if (n < 0) return -1;
            t->inLen += n;
        }
    }
}

void Tls_Close(SOCKET s, TLSCONN *t, BOOL notify)
{
    if (!t) return;
    if (t->active && t->ctxValid && notify && s != INVALID_SOCKET) {
        DWORD type = SCHANNEL_SHUTDOWN;
        SecBuffer b, ob;
        SecBufferDesc d, od;
        ULONG attr = 0;
        TimeStamp ts;
        SECURITY_STATUS ss;

        b.BufferType = SECBUFFER_TOKEN; b.cbBuffer = sizeof(type); b.pvBuffer = &type;
        d.ulVersion = SECBUFFER_VERSION; d.cBuffers = 1; d.pBuffers = &b;
        if (ApplyControlToken(&t->ctx, &d) == SEC_E_OK) {
            ob.BufferType = SECBUFFER_TOKEN; ob.cbBuffer = 0; ob.pvBuffer = NULL;
            od.ulVersion = SECBUFFER_VERSION; od.cBuffers = 1; od.pBuffers = &ob;
            ss = AcceptSecurityContext(&t->cred, &t->ctx, NULL, ASC_FLAGS, 0, NULL, &od, &attr, &ts);
            if ((ss == SEC_E_OK || ss == SEC_I_CONTEXT_EXPIRED) && ob.pvBuffer && ob.cbBuffer)
                SendRaw(s, (const char *)ob.pvBuffer, (int)ob.cbBuffer);
            if (ob.pvBuffer) FreeContextBuffer(ob.pvBuffer);
        }
    }
    FreeConn(t);
}

void Tls_ConnInfo(TLSCONN *t, WCHAR *out, int cch)
{
    SecPkgContext_ConnectionInfo ci;
    const WCHAR *proto = L"TLS", *cipher = L"";
    WCHAR cbuf[32];

    out[0] = 0;
    if (!t || !t->active) return;
    ZeroMemory(&ci, sizeof(ci));
    if (QueryContextAttributesW(&t->ctx, SECPKG_ATTR_CONNECTION_INFO, &ci) != SEC_E_OK) {
        wcsncpy(out, L"TLS", cch);
        return;
    }
    if (ci.dwProtocol & (SP_PROT_TLS1_3_SERVER | SP_PROT_TLS1_3_CLIENT)) proto = L"TLS 1.3";
    else if (ci.dwProtocol & SP_PROT_TLS1_2) proto = L"TLS 1.2";
    else if (ci.dwProtocol & SP_PROT_TLS1_1) proto = L"TLS 1.1";
    else if (ci.dwProtocol & SP_PROT_TLS1_0) proto = L"TLS 1.0";
    if (ci.aiCipher == CALG_AES_256)      cipher = L"AES-256";
    else if (ci.aiCipher == CALG_AES_128) cipher = L"AES-128";
    else { _snwprintf(cbuf, 32, L"0x%X/%u", ci.aiCipher, ci.dwCipherStrength); cbuf[31] = 0; cipher = cbuf; }
    _snwprintf(out, cch, L"%s %s", proto, cipher);
    out[cch - 1] = 0;
}

/* ------------------------------------------------------------------ */
/* 서비스(LocalSystem)도 같은 인증서를 쓰도록 현재 사용자 저장소의 인증서와
   개인 키를 로컬 컴퓨터(MY) 저장소로 복사. 관리자 권한 필요.
   설정된 인증서가 없거나 이미 로컬 컴퓨터에 있으면 TRUE. */
BOOL Tls_CopyCertToMachine(void)
{
    WCHAR      thumb[64];
    BYTE       h[20];
    CRYPT_HASH_BLOB hb;
    CRYPT_DATA_BLOB pfx = { 0 };
    HCERTSTORE cu = NULL, lm = NULL, mem = NULL, imp = NULL;
    PCCERT_CONTEXT c = NULL, ic = NULL;
    BOOL       ok = FALSE;

    EnterCriticalSection(&g_cfgLock);
    WCPY(thumb, g_cfg.tlsCert);
    LeaveCriticalSection(&g_cfgLock);
    if (!thumb[0] || !HexToHash(thumb, h, 20)) return TRUE;
    hb.cbData = 20;
    hb.pbData = h;

    lm = CertOpenStore(CERT_STORE_PROV_SYSTEM_W, 0, 0,
                       CERT_SYSTEM_STORE_LOCAL_MACHINE | CERT_STORE_OPEN_EXISTING_FLAG, L"MY");
    if (!lm) goto done;
    c = CertFindCertificateInStore(lm, ENC_TYPES, 0, CERT_FIND_SHA1_HASH, &hb, NULL);
    if (c && CertHasPrivateKey(c)) { ok = TRUE; goto done; }          /* 이미 있음 */
    if (c) { CertFreeCertificateContext(c); c = NULL; }

    cu = OpenMyStore(CERT_SYSTEM_STORE_CURRENT_USER);
    if (!cu) goto done;
    c = CertFindCertificateInStore(cu, ENC_TYPES, 0, CERT_FIND_SHA1_HASH, &hb, NULL);
    if (!c) goto done;

    mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
    if (!mem || !CertAddCertificateContextToStore(mem, c, CERT_STORE_ADD_ALWAYS, NULL)) goto done;
    if (!PFXExportCertStoreEx(mem, &pfx, L"", NULL, EXPORT_PRIVATE_KEYS | REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY)) goto done;
    pfx.pbData = (BYTE *)malloc(pfx.cbData);
    if (!pfx.pbData) goto done;
    if (!PFXExportCertStoreEx(mem, &pfx, L"", NULL, EXPORT_PRIVATE_KEYS | REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY)) goto done;

    imp = PFXImportCertStore(&pfx, L"", CRYPT_MACHINE_KEYSET);
    if (!imp) goto done;
    ic = CertFindCertificateInStore(imp, ENC_TYPES, 0, CERT_FIND_SHA1_HASH, &hb, NULL);
    if (!ic) goto done;
    ok = CertAddCertificateContextToStore(lm, ic, CERT_STORE_ADD_REPLACE_EXISTING, NULL);

done:
    if (ic)  CertFreeCertificateContext(ic);
    if (c)   CertFreeCertificateContext(c);
    if (imp) CertCloseStore(imp, 0);
    if (mem) CertCloseStore(mem, 0);
    if (cu)  CertCloseStore(cu, 0);
    if (lm)  CertCloseStore(lm, 0);
    if (pfx.pbData) { SecureZeroMemory(pfx.pbData, pfx.cbData); free(pfx.pbData); }
    return ok;
}
