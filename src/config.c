/*
 * config.c - 설정 저장/불러오기 (FtpServer.ini, UTF-16LE), 비밀번호 해시
 */
#include "common.h"

/* ------------------------------------------------------------------ */
/* 가변 길이 와이드 문자열 버퍼 */
typedef struct { WCHAR *p; size_t len, cap; } WBUF;

static void WbAdd(WBUF *b, const WCHAR *fmt, ...)
{
    WCHAR tmp[2048];
    va_list ap;
    size_t n;
    va_start(ap, fmt);
    _vsnwprintf(tmp, 2047, fmt, ap);
    va_end(ap);
    tmp[2047] = 0;
    n = wcslen(tmp);
    if (b->len + n + 1 > b->cap) {
        size_t nc = (b->cap ? b->cap * 2 : 16384);
        WCHAR *np;
        while (nc < b->len + n + 1) nc *= 2;
        np = (WCHAR *)realloc(b->p, nc * sizeof(WCHAR));
        if (!np) return;
        b->p = np; b->cap = nc;
    }
    memcpy(b->p + b->len, tmp, (n + 1) * sizeof(WCHAR));
    b->len += n;
}

/* ------------------------------------------------------------------ */
void Config_Defaults(CONFIG *c)
{
    ZeroMemory(c, sizeof(*c));
    c->port         = 21;
    c->pasvMin      = 50000;
    c->pasvMax      = 50100;
    c->maxSessions  = 20;
    c->idleMin      = 10;
    c->utf8         = TRUE;
    c->showHidden   = FALSE;
    WCPY(c->welcome, L"Personal FTP Server ready.");
    WCPY(c->rootDir, L"D:\\ftp");
    c->autoStart    = TRUE;
    c->startMinimized = FALSE;
    c->runAtLogon   = FALSE;
    c->logToFile    = FALSE;
    c->logMaxMB     = 10;
    c->logKeepDays  = 30;
    c->hammerFails  = 5;
    c->hammerBanMin = 10;
    c->logShowCmd   = TRUE;
    c->logShowReply = FALSE;
    c->tlsEnable    = TRUE;
    c->tlsRequire   = FALSE;            /* 기본: 평문도 허용 (설정에서 "암호화 필수" 선택 가능) */
    c->tlsCert[0]   = 0;
    c->tlsYears     = 10;
    c->tlsVersion   = 0;                /* TLS 1.2 이상 */
    c->geoEnable    = FALSE;
    c->geoAuto      = TRUE;
    c->geoAllow[0]  = 0;
    c->geoDeny[0]   = 0;
}

void Config_DefaultUser(USERACCT *u, const WCHAR *name, const WCHAR *home)
{
    ZeroMemory(u, sizeof(*u));
    wcsncpy(u->name, name, NAME_LEN - 1);
    wcsncpy(u->home, home, MAX_PATH - 1);
    NormalizeDirPath(u->home);
    u->nDir = 1;
    WCPY(u->dir[0].path, u->home);
    u->dir[0].perm = P_FULL;
}

/* ------------------------------------------------------------------ */
static void BytesToHex(const BYTE *b, int n, char *out)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) { out[i * 2] = hx[b[i] >> 4]; out[i * 2 + 1] = hx[b[i] & 15]; }
    out[n * 2] = 0;
}

static BOOL Sha256Hex(const char *salt, const WCHAR *pw, char out[65])
{
    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    char   pw8[512];
    BYTE   digest[32];
    DWORD  dlen = sizeof(digest);
    BOOL   ok = FALSE;
    int    n;

    n = WideCharToMultiByte(CP_UTF8, 0, pw, -1, pw8, sizeof(pw8), NULL, NULL);
    if (n <= 0) return FALSE;
    if (!CryptAcquireContextW(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) return FALSE;
    if (CryptCreateHash(hProv, CALG_SHA_256, 0, 0, &hHash)) {
        if (CryptHashData(hHash, (const BYTE *)salt, (DWORD)strlen(salt), 0) &&
            CryptHashData(hHash, (const BYTE *)pw8, (DWORD)(n - 1), 0) &&
            CryptGetHashParam(hHash, HP_HASHVAL, digest, &dlen, 0)) {
            BytesToHex(digest, 32, out);
            ok = TRUE;
        }
        CryptDestroyHash(hHash);
    }
    CryptReleaseContext(hProv, 0);
    SecureZeroMemory(pw8, sizeof(pw8));
    return ok;
}

void Config_SetPassword(USERACCT *u, const WCHAR *pw)
{
    BYTE rnd[16];
    HCRYPTPROV hProv;
    if (!pw || !pw[0]) { u->passSalt[0] = 0; u->passHash[0] = 0; return; }
    if (CryptAcquireContextW(&hProv, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        CryptGenRandom(hProv, sizeof(rnd), rnd);
        CryptReleaseContext(hProv, 0);
    } else {
        DWORD t = GetTickCount();
        memcpy(rnd, &t, 4); memcpy(rnd + 4, &t, 4); memcpy(rnd + 8, &t, 4); memcpy(rnd + 12, &t, 4);
    }
    BytesToHex(rnd, 16, u->passSalt);
    if (!Sha256Hex(u->passSalt, pw, u->passHash)) { u->passSalt[0] = 0; u->passHash[0] = 0; }
}

BOOL Config_HasPassword(const USERACCT *u)
{
    return u->passHash[0] != 0;
}

BOOL Config_CheckPassword(const USERACCT *u, const WCHAR *pw)
{
    char h[65];
    if (!Config_HasPassword(u)) return TRUE;            /* 비밀번호 없음 → 아무거나 허용 */
    if (!Sha256Hex(u->passSalt, pw ? pw : L"", h)) return FALSE;
    return strcmp(h, u->passHash) == 0;
}

int Config_FindUser(const WCHAR *name)
{
    int i;
    for (i = 0; i < g_cfg.nUsers; i++)
        if (_wcsicmp(g_cfg.users[i].name, name) == 0) return i;
    return -1;
}

int Config_FindGroup(const WCHAR *name)
{
    int i;
    if (!name || !name[0]) return -1;
    for (i = 0; i < g_cfg.nGroups; i++)
        if (_wcsicmp(g_cfg.groups[i].name, name) == 0) return i;
    return -1;
}

/* ------------------------------------------------------------------ */
static int RdInt(const WCHAR *sec, const WCHAR *key, int def)
{
    WCHAR b[32];
    GetPrivateProfileStringW(sec, key, L"", b, 32, g_iniPath);
    if (!b[0]) return def;
    return _wtoi(b);
}

static void RdStr(const WCHAR *sec, const WCHAR *key, const WCHAR *def, WCHAR *out, int cch)
{
    GetPrivateProfileStringW(sec, key, def, out, cch, g_iniPath);
}

static void HexFromW(const WCHAR *w, char *out, int max)
{
    int i;
    for (i = 0; i < max - 1 && w[i]; i++) out[i] = (char)w[i];
    out[i] = 0;
}

/* [User%d] / [Group%d] 섹션 하나 읽기. 이름이 없으면 FALSE */
static BOOL LoadAcct(const WCHAR *sec, USERACCT *u, const WCHAR *defHome, BOOL group)
{
    WCHAR key[32], buf[MAX_PATH + 64];
    int   j;

    ZeroMemory(u, sizeof(*u));
    RdStr(sec, L"Name", L"", u->name, NAME_LEN);
    TrimW(u->name);
    if (!u->name[0]) return FALSE;
    if (!group) {
        RdStr(sec, L"Group", L"", u->group, NAME_LEN);
        TrimW(u->group);
        RdStr(sec, L"Salt", L"", buf, 64);  HexFromW(buf, u->passSalt, sizeof(u->passSalt));
        RdStr(sec, L"Hash", L"", buf, 80);  HexFromW(buf, u->passHash, sizeof(u->passHash));
        u->disabled = RdInt(sec, L"Disabled", 0);
    }
    RdStr(sec, L"Home", defHome, u->home, MAX_PATH);
    NormalizeDirPath(u->home);
    u->maxSessions = RdInt(sec, L"MaxSessions", 0);
    u->idleMin     = RdInt(sec, L"IdleMin", 0);
    u->dlLimitKB   = RdInt(sec, L"DownKB", 0);
    u->ulLimitKB   = RdInt(sec, L"UpKB", 0);

    u->nDir = 0;
    for (j = 0; j < MAX_DIRS; j++) {
        WCHAR *bar;
        _snwprintf(key, 32, L"Dir%d", j);
        RdStr(sec, key, L"", buf, MAX_PATH + 64);
        if (!buf[0]) break;
        bar = wcschr(buf, L'|');
        if (!bar) continue;
        *bar = 0;
        u->dir[u->nDir].perm = wcstoul(buf, NULL, 16);
        wcsncpy(u->dir[u->nDir].path, bar + 1, MAX_PATH - 1);
        NormalizeDirPath(u->dir[u->nDir].path);
        u->nDir++;
    }
    u->nIp = 0;
    for (j = 0; j < MAX_IPRULES; j++) {
        _snwprintf(key, 32, L"Ip%d", j);
        RdStr(sec, key, L"", buf, 128);
        if (!buf[0]) break;
        if (buf[1] != L'|') continue;
        u->ip[u->nIp].allow = (buf[0] == L'A');
        wcsncpy(u->ip[u->nIp].rule, buf + 2, RULE_LEN - 1);
        u->nIp++;
    }
    return TRUE;
}

void Config_Load(void)
{
    WCHAR sec[32], buf[MAX_PATH + 64];
    int   i, n;
    CONFIG *c = &g_cfg;

    EnterCriticalSection(&g_cfgLock);
    Config_Defaults(c);

    if (GetFileAttributesW(g_iniPath) == INVALID_FILE_ATTRIBUTES) {
        LeaveCriticalSection(&g_cfgLock);
        g_firstRun = TRUE;                  /* 처음 실행: 메인 창에서 처음 설정 창을 띄움 */
        return;
    }

    c->port         = RdInt(L"Server", L"Port", c->port);
    RdStr(L"Server", L"BindIP", L"", c->bindIp, 64);
    c->pasvMin      = RdInt(L"Server", L"PasvMin", c->pasvMin);
    c->pasvMax      = RdInt(L"Server", L"PasvMax", c->pasvMax);
    RdStr(L"Server", L"PasvIP", L"", c->pasvIp, 128);
    c->maxSessions  = RdInt(L"Server", L"MaxSessions", c->maxSessions);
    c->idleMin      = RdInt(L"Server", L"IdleMin", c->idleMin);
    c->utf8         = RdInt(L"Server", L"UTF8", c->utf8);
    c->showHidden   = RdInt(L"Server", L"ShowHidden", c->showHidden);
    WCPY(buf, c->welcome);
    RdStr(L"Server", L"Welcome", buf, c->welcome, 256);
    RdStr(L"Server", L"SignonFile", L"", c->signonFile, MAX_PATH);
    WCPY(buf, c->rootDir);
    RdStr(L"Server", L"RootDir", buf, c->rootDir, MAX_PATH);
    NormalizeDirPath(c->rootDir);
    c->autoStart    = RdInt(L"Server", L"AutoStart", c->autoStart);
    c->startMinimized = RdInt(L"Server", L"StartMinimized", c->startMinimized);
    c->runAtLogon   = RdInt(L"Server", L"RunAtLogon", c->runAtLogon);
    c->logToFile    = RdInt(L"Server", L"LogToFile", c->logToFile);
    c->logMaxMB     = RdInt(L"Server", L"LogMaxMB", c->logMaxMB);
    c->logKeepDays  = RdInt(L"Server", L"LogKeepDays", c->logKeepDays);
    if (c->logMaxMB < 0 || c->logMaxMB > 4000) c->logMaxMB = 10;
    if (c->logKeepDays < 0 || c->logKeepDays > 3650) c->logKeepDays = 30;
    c->hammerFails  = RdInt(L"Server", L"HammerFails", c->hammerFails);
    c->hammerBanMin = RdInt(L"Server", L"HammerBanMin", c->hammerBanMin);
    c->tlsEnable    = RdInt(L"Server", L"TlsEnable", c->tlsEnable);
    c->tlsRequire   = RdInt(L"Server", L"TlsRequire", c->tlsRequire);
    RdStr(L"Server", L"TlsCert", L"", c->tlsCert, 48);
    c->tlsYears     = RdInt(L"Server", L"TlsYears", c->tlsYears);
    if (c->tlsYears < 1 || c->tlsYears > 99) c->tlsYears = 10;
    c->tlsVersion   = RdInt(L"Server", L"TlsVersion", c->tlsVersion);
    if (c->tlsVersion < 0 || c->tlsVersion > 2) c->tlsVersion = 0;
    c->geoEnable    = RdInt(L"Server", L"GeoEnable", c->geoEnable) != 0;
    c->geoAuto      = RdInt(L"Server", L"GeoAuto", c->geoAuto) != 0;
    RdStr(L"Server", L"GeoAllow", L"", c->geoAllow, 128);
    RdStr(L"Server", L"GeoDeny", L"", c->geoDeny, 128);
    c->logShowCmd   = RdInt(L"UI", L"LogShowCmd", c->logShowCmd);
    c->logShowReply = RdInt(L"UI", L"LogShowReply", c->logShowReply);

    n = RdInt(L"Users", L"Count", 0);
    if (n > MAX_USERS) n = MAX_USERS;
    c->nUsers = 0;
    for (i = 0; i < n; i++) {
        _snwprintf(sec, 32, L"User%d", i);
        if (LoadAcct(sec, &c->users[c->nUsers], c->rootDir, FALSE)) c->nUsers++;
    }
    n = RdInt(L"Groups", L"Count", 0);
    if (n > MAX_GROUPS) n = MAX_GROUPS;
    c->nGroups = 0;
    for (i = 0; i < n; i++) {
        _snwprintf(sec, 32, L"Group%d", i);
        if (LoadAcct(sec, &c->groups[c->nGroups], L"", TRUE)) c->nGroups++;
    }
    n = RdInt(L"VirtualPaths", L"Count", 0);
    if (n > MAX_VPATHS) n = MAX_VPATHS;
    c->nVPaths = 0;
    for (i = 0; i < n; i++) {
        VPATHDEF *vp = &c->vpaths[c->nVPaths];
        WCHAR key[32];
        _snwprintf(key, 32, L"Phys%d", i); RdStr(L"VirtualPaths", key, L"", vp->phys, MAX_PATH);
        _snwprintf(key, 32, L"Map%d", i);  RdStr(L"VirtualPaths", key, L"", vp->map, MAX_PATH);
        _snwprintf(key, 32, L"Name%d", i); RdStr(L"VirtualPaths", key, L"", vp->name, NAME_LEN);
        if (vp->phys[0] && vp->map[0] && vp->name[0]) c->nVPaths++;
    }
    LeaveCriticalSection(&g_cfgLock);
    EnsureDir(g_cfg.rootDir);
}

static void SaveAcct(WBUF *b, const WCHAR *sec, const USERACCT *u, BOOL group)
{
    int j;
    WbAdd(b, L"\r\n[%s]\r\n", sec);
    WbAdd(b, L"Name=%s\r\n", u->name);
    if (!group) {
        WbAdd(b, L"Group=%s\r\n", u->group);
        WbAdd(b, L"Salt=%S\r\nHash=%S\r\n", u->passSalt, u->passHash);
        WbAdd(b, L"Disabled=%d\r\n", u->disabled);
    }
    WbAdd(b, L"Home=%s\r\n", u->home);
    WbAdd(b, L"MaxSessions=%d\r\nIdleMin=%d\r\n", u->maxSessions, u->idleMin);
    WbAdd(b, L"DownKB=%d\r\nUpKB=%d\r\n", u->dlLimitKB, u->ulLimitKB);
    for (j = 0; j < u->nDir; j++)
        WbAdd(b, L"Dir%d=%04X|%s\r\n", j, u->dir[j].perm, u->dir[j].path);
    for (j = 0; j < u->nIp; j++)
        WbAdd(b, L"Ip%d=%c|%s\r\n", j, u->ip[j].allow ? L'A' : L'D', u->ip[j].rule);
}

BOOL Config_Save(void)
{
    WBUF  b = { 0 };
    int   i;
    WCHAR sec[32];
    HANDLE h;
    DWORD wr;
    BOOL  ok = FALSE;
    WCHAR tmpPath[MAX_PATH + 8];
    CONFIG *c = &g_cfg;

    if (g_serviceMode) return TRUE;      /* 서비스는 설정 파일을 읽기만 (관리 창이 담당) */
    EnterCriticalSection(&g_cfgLock);
    WbAdd(&b, L"\xFEFF");   /* BOM → GetPrivateProfileString 이 유니코드로 읽음 */
    WbAdd(&b, L"; 개인용 FTP 서버 설정 파일 (프로그램에서 수정하세요)\r\n");
    WbAdd(&b, L"[Server]\r\n");
    WbAdd(&b, L"Port=%d\r\n", c->port);
    WbAdd(&b, L"BindIP=%s\r\n", c->bindIp);
    WbAdd(&b, L"PasvMin=%d\r\nPasvMax=%d\r\n", c->pasvMin, c->pasvMax);
    WbAdd(&b, L"PasvIP=%s\r\n", c->pasvIp);
    WbAdd(&b, L"MaxSessions=%d\r\nIdleMin=%d\r\n", c->maxSessions, c->idleMin);
    WbAdd(&b, L"UTF8=%d\r\nShowHidden=%d\r\n", c->utf8, c->showHidden);
    WbAdd(&b, L"Welcome=%s\r\nSignonFile=%s\r\n", c->welcome, c->signonFile);
    WbAdd(&b, L"RootDir=%s\r\n", c->rootDir);
    WbAdd(&b, L"AutoStart=%d\r\nStartMinimized=%d\r\nRunAtLogon=%d\r\n", c->autoStart, c->startMinimized, c->runAtLogon);
    WbAdd(&b, L"LogToFile=%d\r\nLogMaxMB=%d\r\nLogKeepDays=%d\r\n", c->logToFile, c->logMaxMB, c->logKeepDays);
    WbAdd(&b, L"HammerFails=%d\r\nHammerBanMin=%d\r\n", c->hammerFails, c->hammerBanMin);
    WbAdd(&b, L"TlsEnable=%d\r\nTlsRequire=%d\r\nTlsCert=%s\r\nTlsYears=%d\r\nTlsVersion=%d\r\n",
          c->tlsEnable, c->tlsRequire, c->tlsCert, c->tlsYears, c->tlsVersion);
    WbAdd(&b, L"GeoEnable=%d\r\nGeoAuto=%d\r\nGeoAllow=%s\r\nGeoDeny=%s\r\n", c->geoEnable, c->geoAuto, c->geoAllow, c->geoDeny);
    WbAdd(&b, L"\r\n[UI]\r\nLogShowCmd=%d\r\nLogShowReply=%d\r\n", c->logShowCmd, c->logShowReply);
    WbAdd(&b, L"\r\n[Users]\r\nCount=%d\r\n", c->nUsers);

    for (i = 0; i < c->nUsers; i++) {
        _snwprintf(sec, 32, L"User%d", i);
        SaveAcct(&b, sec, &c->users[i], FALSE);
    }
    WbAdd(&b, L"\r\n[Groups]\r\nCount=%d\r\n", c->nGroups);
    for (i = 0; i < c->nGroups; i++) {
        _snwprintf(sec, 32, L"Group%d", i);
        SaveAcct(&b, sec, &c->groups[i], TRUE);
    }
    WbAdd(&b, L"\r\n[VirtualPaths]\r\nCount=%d\r\n", c->nVPaths);
    for (i = 0; i < c->nVPaths; i++)
        WbAdd(&b, L"Phys%d=%s\r\nMap%d=%s\r\nName%d=%s\r\n",
              i, c->vpaths[i].phys, i, c->vpaths[i].map, i, c->vpaths[i].name);
    LeaveCriticalSection(&g_cfgLock);

    if (!b.p) return FALSE;

    /* 임시 파일에 쓰고 교체 (쓰는 도중 끊겨도 기존 설정 보존) */
    _snwprintf(tmpPath, MAX_PATH + 8, L"%s.tmp", g_iniPath);
    tmpPath[MAX_PATH + 7] = 0;
    h = CreateFileW(tmpPath, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        ok = WriteFile(h, b.p, (DWORD)(b.len * sizeof(WCHAR)), &wr, NULL) && wr == b.len * sizeof(WCHAR);
        CloseHandle(h);
        if (ok) ok = MoveFileExW(tmpPath, g_iniPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        else DeleteFileW(tmpPath);
    }
    free(b.p);
    if (!ok) LogMsg(LOG_ERR, 0, L"설정 파일 저장 실패: %s", g_iniPath);
    else if (g_remote) Eng_Reload(FALSE);       /* 서비스가 서버를 돌리고 있으면 설정을 다시 읽게 함 */
    return ok;
}

/* Windows 로그온 시 자동 실행 (HKCU\...\Run) */
void Config_ApplyRunAtLogon(BOOL on)
{
    HKEY  hk;
    WCHAR exe[MAX_PATH], val[MAX_PATH + 16];
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &hk) != ERROR_SUCCESS) return;
    if (on) {
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        _snwprintf(val, MAX_PATH + 16, L"\"%s\" /min", exe);
        val[MAX_PATH + 15] = 0;
        RegSetValueExW(hk, RUN_KEY_NAME, 0, REG_SZ, (const BYTE *)val, (DWORD)((wcslen(val) + 1) * sizeof(WCHAR)));
    } else {
        RegDeleteValueW(hk, RUN_KEY_NAME);
    }
    RegCloseKey(hk);
}
