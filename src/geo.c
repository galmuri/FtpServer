/*
 * geo.c - 국가별 접속 차단 (GeoIP)
 *   - 국가 목록: DB-IP Lite country (CC BY 4.0, https://db-ip.com), 실행 폴더의 geoip.csv.gz
 *   - 자동 갱신: 시작 30초 뒤 + 6시간마다 확인, 목록이 없거나 30일 지났으면 WinHTTP 로 내려받음
 *   - 판정: 차단 국가 목록에 있으면 차단 → 아니면 허용 국가 목록이 있고 거기 없으면 차단
 *           국가를 모르는 IP, 내부망(사설·루프백·VPN 대역)은 항상 허용, 목록이 없으면 전부 허용
 */
#include "common.h"
#include <stdarg.h>
#include <winhttp.h>
#include "geocore.h"

#pragma comment(lib, "winhttp.lib")

#define GEO_FILE      L"geoip.csv.gz"
#define GEO_NEWFILE   L"geoip.new.csv.gz"
#define GEO_MAXDL     (300u * 1024u * 1024u)
#define GEO_MAXOUT    (256u * 1024u * 1024u)
#define GEO_STALE_SEC (30LL * 24 * 3600)

static CRITICAL_SECTION s_lk;
static volatile LONG    s_init;
static GEODB            s_db;
static FILETIME         s_dbTime;              /* 읽은 파일의 수정 시각 */
static WCHAR            s_msg[160];            /* 최근 갱신 결과 */
static volatile LONG    s_busy;                /* 갱신 중 */
static volatile LONG    s_blocked;             /* 차단 건수 (서버 시작 후) */
static HANDLE           s_hStop, s_hThread;
static volatile LONG    s_wantNow;

static void Init(void)
{
    if (InterlockedCompareExchange(&s_init, 1, 0) == 0) {
        InitializeCriticalSection(&s_lk);
        InterlockedExchange(&s_init, 2);
    } else {
        while (s_init != 2) Sleep(1);
    }
}

static void SetMsg(const WCHAR *fmt, ...)
{
    WCHAR t[160];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(t, 159, fmt, ap);
    va_end(ap);
    t[159] = 0;
    EnterCriticalSection(&s_lk);
    WCPY(s_msg, t);
    LeaveCriticalSection(&s_lk);
}

static void FilePath(const WCHAR *name, WCHAR *out)
{
    _snwprintf(out, MAX_PATH, L"%s\\%s", g_exeDir, name);
    out[MAX_PATH - 1] = 0;
}

/* 파일 전체 읽기 */
static BOOL ReadAll(const WCHAR *path, BYTE **buf, size_t *n, FILETIME *ft)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    LARGE_INTEGER sz;
    DWORD got = 0;
    BYTE *b;
    *buf = NULL; *n = 0;
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 16 || sz.QuadPart > (LONGLONG)GEO_MAXDL) { CloseHandle(h); return FALSE; }
    if (ft) GetFileTime(h, NULL, NULL, ft);
    b = (BYTE *)malloc((size_t)sz.QuadPart);
    if (!b) { CloseHandle(h); return FALSE; }
    if (!ReadFile(h, b, (DWORD)sz.QuadPart, &got, NULL) || got != (DWORD)sz.QuadPart) { free(b); CloseHandle(h); return FALSE; }
    CloseHandle(h);
    *buf = b; *n = (size_t)got;
    return TRUE;
}

/* gz 파일을 읽어 파싱만 (검증용 또는 적재용) */
static BOOL LoadDb(const WCHAR *path, GEODB *db, FILETIME *ft)
{
    BYTE *gz, *txt;
    size_t gn, tn;
    int r;
    ZeroMemory(db, sizeof(*db));
    if (!ReadAll(path, &gz, &gn, ft)) return FALSE;
    r = GeoCore_Gunzip(gz, gn, &txt, &tn, GEO_MAXOUT);
    free(gz);
    if (r) return FALSE;
    r = GeoCore_ParseCsv((const char *)txt, tn, db);
    free(txt);
    return r == 0 && db->n > 1000;
}

BOOL Geo_Reload(void)
{
    WCHAR p[MAX_PATH];
    GEODB nd, old;
    FILETIME ft;
    Init();
    FilePath(GEO_FILE, p);
    if (!LoadDb(p, &nd, &ft)) return FALSE;
    EnterCriticalSection(&s_lk);
    old = s_db; s_db = nd; s_dbTime = ft;
    LeaveCriticalSection(&s_lk);
    GeoCore_Free(&old);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 내려받기                                                            */
static BOOL Download(const WCHAR *host, const WCHAR *path, const WCHAR *dest, DWORD *status)
{
    HINTERNET s = NULL, c = NULL, r = NULL;
    HANDLE f = INVALID_HANDLE_VALUE;
    BOOL ok = FALSE;
    DWORD sc = 0, scl = sizeof(sc), got, wr;
    ULONGLONG total = 0, t0 = GetTickCount64();
    BYTE *buf = (BYTE *)malloc(65536);

    *status = 0;
    if (!buf) return FALSE;
    s = WinHttpOpen(L"PersonalFtpServer/1.5", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, NULL, NULL, 0);
    if (!s) goto done;
    WinHttpSetTimeouts(s, 15000, 15000, 30000, 60000);
    c = WinHttpConnect(s, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!c) goto done;
    r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!r) goto done;
    if (!WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) goto done;
    if (!WinHttpReceiveResponse(r, NULL)) goto done;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &sc, &scl, WINHTTP_NO_HEADER_INDEX);
    *status = sc;
    if (sc != 200) goto done;
    f = CreateFileW(dest, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) goto done;
    for (;;) {
        if (!WinHttpReadData(r, buf, 65536, &got)) goto done;
        if (!got) break;
        total += got;
        if (total > GEO_MAXDL || GetTickCount64() - t0 > 5 * 60 * 1000) goto done;   /* 300MB / 5분 상한 */
        if (!WriteFile(f, buf, got, &wr, NULL) || wr != got) goto done;
    }
    ok = TRUE;
done:
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    free(buf);
    if (!ok) DeleteFileW(dest);
    return ok;
}

/* 목록 갱신 1회. 성공하면 바로 재적재 */
static BOOL UpdateOnce(void)
{
    WCHAR np[MAX_PATH], fp[MAX_PATH], url[96];
    SYSTEMTIME st;
    int back;
    DWORD status = 0, lastStatus = 0;
    GEODB chk;
    FILETIME ft;
    BOOL got = FALSE;

    FilePath(GEO_NEWFILE, np);
    FilePath(GEO_FILE, fp);
    GetSystemTime(&st);
    for (back = 0; back < 3 && !got; back++) {
        int y = st.wYear, m = st.wMonth - back;
        while (m < 1) { m += 12; y--; }
        _snwprintf(url, 95, L"/free/dbip-country-lite-%04d-%02d.csv.gz", y, m);
        url[95] = 0;
        if (Download(L"download.db-ip.com", url, np, &status)) got = TRUE;
        else if (status) lastStatus = status;
        if (!got && status == 0) break;                    /* 연결 자체가 안 됨 → 다음 달 시도 무의미 */
    }
    if (!got) {
        if (status == 0 && !lastStatus) SetMsg(L"갱신 실패: 내려받기 연결 오류 (인터넷 연결·방화벽 확인)");
        else SetMsg(L"갱신 실패: 서버 응답 %lu", lastStatus ? lastStatus : status);
        LogMsg(LOG_SEC, 0, L"국가 목록 갱신 실패 (HTTP %lu)", lastStatus ? lastStatus : status);
        return FALSE;
    }
    if (!LoadDb(np, &chk, &ft)) {
        DeleteFileW(np);
        SetMsg(L"갱신 실패: 받은 파일을 읽을 수 없음 (기존 목록 유지)");
        LogMsg(LOG_SEC, 0, L"국가 목록 갱신 실패: 받은 파일이 올바르지 않습니다. 기존 목록을 유지합니다.");
        return FALSE;
    }
    GeoCore_Free(&chk);
    if (!MoveFileExW(np, fp, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(np);
        SetMsg(L"갱신 실패: 파일 교체 오류 %lu", GetLastError());
        return FALSE;
    }
    Geo_Reload();
    {
        SYSTEMTIME t; FILETIME lf; GetLocalTime(&t); (void)lf;
        SetMsg(L"갱신 완료 (%04d-%02d-%02d %02d:%02d)", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute);
    }
    LogMsg(LOG_SYS, 0, L"국가 목록을 갱신했습니다.");
    return TRUE;
}

static BOOL FileAgeSec(LONGLONG *age)
{
    WCHAR p[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA d;
    FILETIME nowF;
    ULARGE_INTEGER a, b;
    FilePath(GEO_FILE, p);
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &d)) return FALSE;
    GetSystemTimeAsFileTime(&nowF);
    a.LowPart = nowF.dwLowDateTime; a.HighPart = nowF.dwHighDateTime;
    b.LowPart = d.ftLastWriteTime.dwLowDateTime; b.HighPart = d.ftLastWriteTime.dwHighDateTime;
    *age = a.QuadPart > b.QuadPart ? (LONGLONG)((a.QuadPart - b.QuadPart) / 10000000ULL) : 0;
    return TRUE;
}

static void CheckAndUpdate(BOOL force)
{
    LONGLONG age = 0;
    BOOL have = FileAgeSec(&age), autoUp, en;
    if (InterlockedCompareExchange(&s_busy, 1, 0) != 0) return;
    EnterCriticalSection(&g_cfgLock);
    autoUp = g_cfg.geoAuto; en = g_cfg.geoEnable;
    LeaveCriticalSection(&g_cfgLock);
    if (have && !s_db.n) Geo_Reload();                      /* 파일은 있는데 아직 안 읽음 */
    if (force || (autoUp && en && (!have || age > GEO_STALE_SEC))) {
        SetMsg(L"갱신 중...");
        UpdateOnce();
    } else if (have && s_db.n && !s_msg[0]) {
        SetMsg(L"목록 사용 중");
    }
    InterlockedExchange(&s_busy, 0);
}

static unsigned __stdcall UpdThread(void *arg)
{
    ULONGLONG elapsed = 0, nextCheck = 30000, lastTry = 0;
    (void)arg;
    for (;;) {
        if (WaitForSingleObject(s_hStop, 5000) == WAIT_OBJECT_0) break;
        elapsed += 5000;
        if (InterlockedExchange(&s_wantNow, 0)) {            /* [지금 갱신] */
            CheckAndUpdate(TRUE);
            elapsed = 0; nextCheck = 6ULL * 3600 * 1000;
        } else if (elapsed >= nextCheck) {                   /* 시작 30초 뒤, 이후 6시간마다 */
            CheckAndUpdate(FALSE);
            elapsed = 0; nextCheck = 6ULL * 3600 * 1000;
            lastTry = GetTickCount64();
        } else {                                             /* 방금 차단을 켰는데 목록이 아직 없으면 바로 시도 (10분 간격) */
            LONGLONG age;
            BOOL en;
            EnterCriticalSection(&g_cfgLock);
            en = g_cfg.geoEnable && g_cfg.geoAuto;
            LeaveCriticalSection(&g_cfgLock);
            if (en && !FileAgeSec(&age) && (!lastTry || GetTickCount64() - lastTry > 10 * 60 * 1000)) {
                CheckAndUpdate(FALSE);
                lastTry = GetTickCount64();
            }
        }
    }
    return 0;
}

void Geo_Start(void)
{
    Init();
    InterlockedExchange(&s_blocked, 0);
    Geo_Reload();                                           /* 없으면 조용히 실패 (fail-open) */
    if (s_hThread) return;
    s_hStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hThread = (HANDLE)_beginthreadex(NULL, 0, UpdThread, NULL, 0, NULL);
}

void Geo_Stop(void)
{
    if (!s_hThread) return;
    SetEvent(s_hStop);
    WaitForSingleObject(s_hThread, 4000);
    CloseHandle(s_hThread); CloseHandle(s_hStop);
    s_hThread = NULL; s_hStop = NULL;
}

static unsigned __stdcall OneShot(void *arg)
{
    (void)arg;
    CheckAndUpdate(TRUE);
    return 0;
}

/* 지금 갱신 (비동기). 갱신 스레드가 있으면(서버 실행 중) 그쪽에 맡기고, 없으면 1회용 스레드 */
void Geo_UpdateNow(void)
{
    HANDLE h;
    Init();
    if (s_busy) return;
    if (s_hThread) { InterlockedExchange(&s_wantNow, 1); return; }
    SetMsg(L"갱신 중...");
    h = (HANDLE)_beginthreadex(NULL, 0, OneShot, NULL, 0, NULL);
    if (h) CloseHandle(h);
}

/* ------------------------------------------------------------------ */
/* 판정                                                                */
static BOOL InList(const WCHAR *list, WCHAR a, WCHAR b)
{
    const WCHAR *p = list;
    while (*p) {
        while (*p == L',' || *p == L' ' || *p == L';') p++;
        if (!*p) break;
        if (p[0] && p[1] && towupper(p[0]) == a && towupper(p[1]) == b) return TRUE;
        while (*p && *p != L',' && *p != L' ' && *p != L';') p++;
    }
    return FALSE;
}

static BOOL IsLocalNet(DWORD h)
{
    BYTE a = (BYTE)(h >> 24), b = (BYTE)(h >> 16);
    return a == 0 || a == 10 || a == 127 || (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31) ||
           (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127) || a >= 224;
}

/* ---- 최근 접속 기록 (IP·결과별 모음, 최대 REC_N 개) ---- */
#define REC_N 200
static GEOREC s_rec[REC_N];
static int    s_nrec;

static void Record(DWORD ipNet, const WCHAR *cc, BOOL blocked)
{
    int i, slot = -1;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    EnterCriticalSection(&s_lk);
    for (i = 0; i < s_nrec; i++)
        if (s_rec[i].ip == ipNet && (s_rec[i].blocked != 0) == (blocked != 0)) { slot = i; break; }
    if (slot >= 0) {
        s_rec[slot].count++;
    } else {
        if (s_nrec < REC_N) slot = s_nrec++;
        else {                                              /* 가장 오래된 줄을 덮어씀 */
            slot = 0;
            for (i = 1; i < REC_N; i++)
                if (CompareFileTime(&s_rec[i].last, &s_rec[slot].last) < 0) slot = i;
        }
        ZeroMemory(&s_rec[slot], sizeof(GEOREC));
        s_rec[slot].ip = ipNet;
        s_rec[slot].blocked = blocked ? 1 : 0;
        s_rec[slot].count = 1;
        WCpy(s_rec[slot].cc, 4, cc);
    }
    s_rec[slot].last = now;
    LeaveCriticalSection(&s_lk);
}

static int CmpRecNew(const void *a, const void *b)
{
    return -CompareFileTime(&((const GEOREC *)a)->last, &((const GEOREC *)b)->last);
}

int Geo_Snapshot(GEOREC *out, int max)
{
    int n;
    Init();
    EnterCriticalSection(&s_lk);
    n = s_nrec < max ? s_nrec : max;
    memcpy(out, s_rec, (size_t)n * sizeof(GEOREC));
    LeaveCriticalSection(&s_lk);
    qsort(out, (size_t)n, sizeof(GEOREC), CmpRecNew);        /* 최근 순 */
    return n;
}

void Geo_ClearRecords(void)
{
    Init();
    EnterCriticalSection(&s_lk);
    s_nrec = 0;
    LeaveCriticalSection(&s_lk);
}

BOOL Geo_IsBlocked(DWORD ipNet, WCHAR cc[3])
{
    DWORD h = ntohl(ipNet);
    WCHAR allow[128], deny[128];
    BOOL en, blocked = FALSE;
    uint16_t c;
    WCHAR a, b;

    cc[0] = 0; cc[1] = 0; cc[2] = 0;
    if (IsLocalNet(h)) return FALSE;                        /* 내부망·VPN 은 판정·기록 대상 아님 */
    EnterCriticalSection(&g_cfgLock);
    en = g_cfg.geoEnable;
    WCPY(allow, g_cfg.geoAllow);
    WCPY(deny, g_cfg.geoDeny);
    LeaveCriticalSection(&g_cfgLock);
    Init();
    EnterCriticalSection(&s_lk);
    c = GeoCore_Lookup(&s_db, h);
    LeaveCriticalSection(&s_lk);
    if (c) {                                                /* 목록 없음 / 국가 모름이면 c == 0 → 허용 */
        a = (WCHAR)(c >> 8); b = (WCHAR)(c & 255);
        cc[0] = a; cc[1] = b;
        if (en) {
            if (InList(deny, a, b)) blocked = TRUE;
            else if (allow[0] && InList(allow, a, b) == FALSE) {
                const WCHAR *p = allow;                     /* 허용 목록에 유효한 코드가 하나라도 있을 때만 */
                while (*p && !(iswalpha(p[0]) && iswalpha(p[1]))) p++;
                if (*p) blocked = TRUE;
            }
        }
    }
    if (blocked) InterlockedIncrement(&s_blocked);
    Record(ipNet, cc, blocked);
    return blocked;
}

LONG Geo_BlockedCount(void) { return s_blocked; }

/* 설정 화면 / IPC 용 상태 문장 */
void Geo_Status(WCHAR *out, int cch)
{
    WCHAR p[MAX_PATH], msg[160];
    WIN32_FILE_ATTRIBUTE_DATA d;
    size_t n;
    Init();
    FilePath(GEO_FILE, p);
    EnterCriticalSection(&s_lk);
    n = s_db.n;
    WCPY(msg, s_msg);
    LeaveCriticalSection(&s_lk);
    if (GetFileAttributesExW(p, GetFileExInfoStandard, &d)) {
        FILETIME lf; SYSTEMTIME t;
        FileTimeToLocalFileTime(&d.ftLastWriteTime, &lf);
        FileTimeToSystemTime(&lf, &t);
        if (n) _snwprintf(out, cch, L"목록 있음 (%u개 구간, %04d-%02d-%02d). %s", (unsigned)n, t.wYear, t.wMonth, t.wDay, msg);
        else   _snwprintf(out, cch, L"목록 파일 있음 (%04d-%02d-%02d). %s", t.wYear, t.wMonth, t.wDay, msg);
    } else {
        _snwprintf(out, cch, L"목록 없음 - 차단은 목록을 받은 뒤부터 동작합니다. %s", msg);
    }
    out[cch - 1] = 0;
}
