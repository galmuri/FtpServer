/*
 * util.c - 공용 유틸리티, 로그
 */
#include "common.h"

HINSTANCE        g_hInst;
HWND             g_hMain;
CONFIG           g_cfg;
CRITICAL_SECTION g_cfgLock;
WCHAR            g_exeDir[MAX_PATH];
WCHAR            g_iniPath[MAX_PATH];

static CRITICAL_SECTION s_logLock;

/* 실행 폴더 기준 상대 경로 → 전체 경로 ("Greeting.txt", "msg\\a.txt", "..\\x.txt") */
void ExeRelToFull(const WCHAR *in, WCHAR *out, int cch)
{
    WCHAR tmp[MAX_PATH * 2];
    if (!in || !in[0]) { out[0] = 0; return; }
    if ((in[0] && in[1] == L':') || in[0] == L'\\' || in[0] == L'/') {    /* 이미 절대 경로 (D:\..., \\server\...) */
        wcsncpy(out, in, cch - 1); out[cch - 1] = 0; return;
    }
    _snwprintf(tmp, MAX_PATH * 2, L"%s\\%s", g_exeDir, in);
    tmp[MAX_PATH * 2 - 1] = 0;
    if (!GetFullPathNameW(tmp, cch, out, NULL)) { wcsncpy(out, tmp, cch - 1); out[cch - 1] = 0; }
}

/* 실행 폴더 안의 파일이면 ".\\이름" 상대 경로로 줄임 (INI 에 저장할 값) */
void FullToExeRel(const WCHAR *in, WCHAR *out, int cch)
{
    size_t n = wcslen(g_exeDir);
    if (n && _wcsnicmp(in, g_exeDir, n) == 0 && in[n] == L'\\' && in[n + 1])
        _snwprintf(out, cch, L".\\%s", in + n + 1);          /* ".\Greeting.txt" */
    else
        wcsncpy(out, in, cch - 1);
    out[cch - 1] = 0;
}

/* 그룹 상자는 흰 배경 브러시로 자기 영역 전체를 칠하므로, 안에 있는 목록 등을
   나중에 덮어 지움 (목록이 비어 보임). → 맨 아래 z-order + WS_CLIPSIBLINGS 로 다른 컨트롤 영역은 안 칠함 */
static BOOL CALLBACK FixGroupBoxProc(HWND c, LPARAM lp)
{
    WCHAR cls[16];
    if (GetParent(c) != (HWND)lp) return TRUE;
    GetClassNameW(c, cls, 16);
    if (_wcsicmp(cls, L"Button") == 0 && (GetWindowLongW(c, GWL_STYLE) & BS_TYPEMASK) == BS_GROUPBOX) {
        SetWindowLongW(c, GWL_STYLE, GetWindowLongW(c, GWL_STYLE) | WS_CLIPSIBLINGS);
        SetWindowPos(c, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    return TRUE;
}

void FixGroupBoxes(HWND parent)
{
    EnumChildWindows(parent, FixGroupBoxProc, (LPARAM)parent);
}

/* 안전한 문자열 복사·붙이기: 항상 \0 으로 끝남, 넘치면 잘라 넣고 FALSE
   (wcscpy_s 는 넘치면 기본 처리기가 프로그램을 종료시키므로 서버에는 부적합) */
BOOL WCpy(WCHAR *d, size_t cch, const WCHAR *s)
{
    size_t n;
    if (!d || !cch) return FALSE;
    if (!s) { d[0] = 0; return TRUE; }
    n = wcslen(s);
    if (n >= cch) { wmemcpy(d, s, cch - 1); d[cch - 1] = 0; return FALSE; }
    wmemcpy(d, s, n + 1);
    return TRUE;
}

BOOL WCat(WCHAR *d, size_t cch, const WCHAR *s)
{
    size_t l;
    if (!d || !cch) return FALSE;
    l = wcsnlen(d, cch);
    if (l >= cch) { d[cch - 1] = 0; return FALSE; }
    return WCpy(d + l, cch - l, s);
}

void Util_Init(void)
{
    WCHAR *p;
    InitializeCriticalSection(&g_cfgLock);
    InitializeCriticalSection(&s_logLock);
    GetModuleFileNameW(NULL, g_exeDir, MAX_PATH);
    p = wcsrchr(g_exeDir, L'\\');
    if (p) *p = 0;
    _snwprintf(g_iniPath, MAX_PATH, L"%s\\FtpServer.ini", g_exeDir);
    g_iniPath[MAX_PATH - 1] = 0;
}

/* ------------------------------------------------------------------ */
/* 보관 기간이 지난 로그 파일 삭제 (날짜가 바뀔 때 한 번) */
static void PurgeOldLogs(const WCHAR *dir, const SYSTEMTIME *st, int keepDays)
{
    WCHAR    pat[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE   hf;
    FILETIME now;
    ULONGLONG limit;
    int      y, m, d;

    if (keepDays <= 0) return;
    SystemTimeToFileTime(st, &now);
    limit = (((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime) - (ULONGLONG)keepDays * 864000000000ULL;
    _snwprintf(pat, MAX_PATH, L"%s\\FtpServer_*.log", dir);
    pat[MAX_PATH - 1] = 0;
    hf = FindFirstFileW(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return;
    do {
        SYSTEMTIME ft;
        FILETIME   f;
        if (swscanf(fd.cFileName, L"FtpServer_%4d%2d%2d.log", &y, &m, &d) != 3) continue;
        ZeroMemory(&ft, sizeof(ft));
        ft.wYear = (WORD)y; ft.wMonth = (WORD)m; ft.wDay = (WORD)d;
        if (!SystemTimeToFileTime(&ft, &f)) continue;
        if ((((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime) < limit) {
            _snwprintf(path, MAX_PATH, L"%s\\%s", dir, fd.cFileName);
            path[MAX_PATH - 1] = 0;
            DeleteFileW(path);
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
}

static void WriteLogFile(const SYSTEMTIME *st, const WCHAR *line, int maxMB, int keepDays)
{
    static WORD s_lastDay;                  /* 날짜 바뀜 감지 (s_logLock 안에서만 접근) */
    static BOOL s_full;                     /* 오늘 파일이 한도에 도달 */
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    char  buf[4096];
    int   n;
    HANDLE h;
    DWORD wr;
    LARGE_INTEGER sz;

    _snwprintf(dir, MAX_PATH, L"%s\\Logs", g_exeDir);
    dir[MAX_PATH - 1] = 0;
    if (s_lastDay != st->wDay) {
        s_lastDay = st->wDay;
        s_full = FALSE;
        CreateDirectoryW(dir, NULL);
        PurgeOldLogs(dir, st, keepDays);
    }
    if (s_full) return;
    _snwprintf(path, MAX_PATH, L"%s\\FtpServer_%04d%02d%02d.log", dir, st->wYear, st->wMonth, st->wDay);
    path[MAX_PATH - 1] = 0;

    n = WideCharToMultiByte(CP_UTF8, 0, line, -1, buf, sizeof(buf) - 3, NULL, NULL);
    if (n <= 0) return;
    n--;                                    /* 종료 NUL 제외 */
    buf[n++] = '\r';
    buf[n++] = '\n';

    h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                    OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {        /* Logs 폴더가 지워졌을 수 있음 */
        CreateDirectoryW(dir, NULL);
        h = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) return;
    }
    if (maxMB > 0 && GetFileSizeEx(h, &sz) && sz.QuadPart + n > (LONGLONG)maxMB * 1024 * 1024) {
        /* 한글 문자열은 UTF-8 로 변환해서 씀 (char 리터럴은 CP949 로 컴파일되므로) */
        int k = WideCharToMultiByte(CP_UTF8, 0, L"*** 하루 로그 크기 한도에 도달하여 오늘은 더 기록하지 않습니다 (INI LogMaxMB) ***\r\n",
                                    -1, buf, sizeof(buf), NULL, NULL);
        if (k > 1) WriteFile(h, buf, (DWORD)(k - 1), &wr, NULL);
        s_full = TRUE;
    } else {
        WriteFile(h, buf, (DWORD)n, &wr, NULL);
    }
    CloseHandle(h);
}

BOOL g_logNoFile;                           /* 관리 창이 서비스에 연결된 동안: 로그 파일은 서비스가 기록 */

/* ---- 화면 반영 대기열 (원형, 최대 4096줄. 넘치면 가장 오래된 줄을 버림) ---- */
#define UIQ_N 4096
static LOGENT           s_uiq[UIQ_N];
static int              s_uiHead, s_uiCount, s_uiDropped;
static CRITICAL_SECTION s_uiLock;
static volatile LONG    s_uiInit;

static void UiqInit(void)
{
    if (InterlockedCompareExchange(&s_uiInit, 1, 0) == 0) {
        InitializeCriticalSection(&s_uiLock);
        InterlockedExchange(&s_uiInit, 2);
    } else {
        while (s_uiInit != 2) Sleep(1);
    }
}

void Log_UiPush(int kind, WCHAR *ownedText)
{
    int idx;
    UiqInit();
    EnterCriticalSection(&s_uiLock);
    if (s_uiCount == UIQ_N) {                               /* 가득 참: 가장 오래된 줄 버림 */
        free(s_uiq[s_uiHead].text);
        s_uiHead = (s_uiHead + 1) % UIQ_N;
        s_uiCount--;
        s_uiDropped++;
    }
    idx = (s_uiHead + s_uiCount) % UIQ_N;
    s_uiq[idx].kind = kind;
    s_uiq[idx].text = ownedText;
    s_uiCount++;
    LeaveCriticalSection(&s_uiLock);
}

int Log_UiPop(LOGENT *out, int max, int *dropped)
{
    int n = 0;
    UiqInit();
    EnterCriticalSection(&s_uiLock);
    while (n < max && s_uiCount > 0) {
        out[n++] = s_uiq[s_uiHead];
        s_uiq[s_uiHead].text = NULL;
        s_uiHead = (s_uiHead + 1) % UIQ_N;
        s_uiCount--;
    }
    *dropped = s_uiDropped;
    s_uiDropped = 0;
    LeaveCriticalSection(&s_uiLock);
    return n;
}

void LogMsg(int kind, DWORD sid, const WCHAR *fmt, ...)
{
    WCHAR   text[2048], line[2300], fileLine[2400];
    va_list ap;
    SYSTEMTIME st;
    BOOL    toFile;
    int     maxMB, keepDays;
    WCHAR  *copy;

    va_start(ap, fmt);
    _vsnwprintf(text, 2047, fmt, ap);
    va_end(ap);
    text[2047] = 0;

    GetLocalTime(&st);
    if (sid)
        _snwprintf(line, 2299, L"[%02d:%02d:%02d] (%06u) %s", st.wHour, st.wMinute, st.wSecond, sid, text);
    else
        _snwprintf(line, 2299, L"[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, text);
    line[2299] = 0;

    EnterCriticalSection(&g_cfgLock);
    toFile = g_cfg.logToFile;
    maxMB = g_cfg.logMaxMB;
    keepDays = g_cfg.logKeepDays;
    LeaveCriticalSection(&g_cfgLock);

    if (g_serviceMode) Ipc_LogAdd(kind, sid, line);     /* 관리 창이 가져갈 수 있게 보관 */

    if (toFile && !g_logNoFile) {
        _snwprintf(fileLine, 2399, L"%04d-%02d-%02d %s", st.wYear, st.wMonth, st.wDay, line);
        fileLine[2399] = 0;
        EnterCriticalSection(&s_logLock);
        WriteLogFile(&st, fileLine, maxMB, keepDays);
        LeaveCriticalSection(&s_logLock);
    }

    if (g_hMain) {
        copy = _wcsdup(line);
        if (copy) Log_UiPush(kind, copy);
    }
}

/* ------------------------------------------------------------------ */
void TrimW(WCHAR *s)
{
    WCHAR *p = s;
    size_t n;
    while (*p == L' ' || *p == L'\t') p++;
    if (p != s) memmove(s, p, (wcslen(p) + 1) * sizeof(WCHAR));
    n = wcslen(s);
    while (n > 0 && (s[n - 1] == L' ' || s[n - 1] == L'\t' || s[n - 1] == L'\r' || s[n - 1] == L'\n'))
        s[--n] = 0;
}

/* "D:\ftp\" -> "D:\ftp",  "D:" -> "D:\",  "/" -> "\" */
void NormalizeDirPath(WCHAR *p)
{
    size_t n;
    WCHAR *q;
    TrimW(p);
    for (q = p; *q; q++) if (*q == L'/') *q = L'\\';
    n = wcslen(p);
    if (n == 2 && p[1] == L':') { p[2] = L'\\'; p[3] = 0; return; }
    while (n > 3 && p[n - 1] == L'\\') p[--n] = 0;
}

/* "%USER%" (대소문자 무시) → user */
void ExpandUserVar(const WCHAR *in, const WCHAR *user, WCHAR *out, int cch)
{
    size_t vl = wcslen(USER_VAR);
    int    o = 0;
    while (*in && o < cch - 1) {
        if (_wcsnicmp(in, USER_VAR, vl) == 0) {
            const WCHAR *u = user;
            while (*u && o < cch - 1) out[o++] = *u++;
            in += vl;
        } else {
            out[o++] = *in++;
        }
    }
    out[o] = 0;
}

BOOL DirExists(const WCHAR *p)
{
    DWORD a = GetFileAttributesW(p);
    return (a != INVALID_FILE_ATTRIBUTES) && (a & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL EnsureDir(const WCHAR *p)
{
    int r;
    if (DirExists(p)) return TRUE;
    r = SHCreateDirectoryExW(NULL, p, NULL);
    return (r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS) && DirExists(p);
}

/* ------------------------------------------------------------------ */
BOOL IsPrivateIp(DWORD ipNet)
{
    const unsigned char *b = (const unsigned char *)&ipNet;
    if (b[0] == 10 || b[0] == 127) return TRUE;
    if (b[0] == 172 && b[1] >= 16 && b[1] <= 31) return TRUE;
    if (b[0] == 192 && b[1] == 168) return TRUE;
    if (b[0] == 169 && b[1] == 254) return TRUE;
    if (b[0] == 100 && b[1] >= 64 && b[1] <= 127) return TRUE;     /* CGNAT */
    return FALSE;
}

void FormatIp(DWORD ipNet, WCHAR *out, int cch)
{
    const unsigned char *b = (const unsigned char *)&ipNet;
    _snwprintf(out, cch, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    out[cch - 1] = 0;
}

/* 옥텟 패턴: "*", "n", "a-b"  →  성공 시 lo/hi */
static BOOL ParseOctet(const WCHAR *s, int len, int *lo, int *hi)
{
    WCHAR tmp[16];
    WCHAR *dash, *end;
    long a, b;
    if (len <= 0 || len >= 16) return FALSE;
    wcsncpy(tmp, s, len);
    tmp[len] = 0;
    if (wcscmp(tmp, L"*") == 0) { *lo = 0; *hi = 255; return TRUE; }
    dash = wcschr(tmp, L'-');
    if (dash) {
        *dash = 0;
        a = wcstol(tmp, &end, 10);     if (*end || end == tmp) return FALSE;
        b = wcstol(dash + 1, &end, 10); if (*end || end == dash + 1) return FALSE;
    } else {
        a = wcstol(tmp, &end, 10);     if (*end || end == tmp) return FALSE;
        b = a;
    }
    if (a < 0 || b > 255 || a > b) return FALSE;
    *lo = (int)a; *hi = (int)b;
    return TRUE;
}

static BOOL ParseRule(const WCHAR *rule, int lo[4], int hi[4])
{
    const WCHAR *p = rule, *dot;
    int i;
    if (wcscmp(rule, L"*") == 0) {
        for (i = 0; i < 4; i++) { lo[i] = 0; hi[i] = 255; }
        return TRUE;
    }
    for (i = 0; i < 4; i++) {
        dot = wcschr(p, L'.');
        if (i < 3) {
            if (!dot) return FALSE;
            if (!ParseOctet(p, (int)(dot - p), &lo[i], &hi[i])) return FALSE;
            p = dot + 1;
        } else {
            if (dot) return FALSE;
            if (!ParseOctet(p, (int)wcslen(p), &lo[i], &hi[i])) return FALSE;
        }
    }
    return TRUE;
}

BOOL IpRuleValid(const WCHAR *rule)
{
    int lo[4], hi[4];
    return ParseRule(rule, lo, hi);
}

BOOL IpRuleMatch(const WCHAR *rule, DWORD ipNet)
{
    const unsigned char *b = (const unsigned char *)&ipNet;
    int lo[4], hi[4], i;
    if (!ParseRule(rule, lo, hi)) return FALSE;
    for (i = 0; i < 4; i++)
        if (b[i] < lo[i] || b[i] > hi[i]) return FALSE;
    return TRUE;
}

/* 위에서부터 처음 일치하는 규칙 적용.
 * 일치하는 규칙이 없으면: 허용 규칙이 하나라도 있으면 거부, 없으면 허용. */
BOOL IpRulesAllow(const IPRULE *r, int n, DWORD ipNet)
{
    int i;
    BOOL hasAllow = FALSE;
    for (i = 0; i < n; i++) {
        if (r[i].allow) hasAllow = TRUE;
        if (IpRuleMatch(r[i].rule, ipNet)) return r[i].allow;
    }
    return !hasAllow;
}

/* ------------------------------------------------------------------ */
void FormatBytes(ULONGLONG v, WCHAR *out, int cch)
{
    if (v < 1024ULL)                     _snwprintf(out, cch, L"%llu B", v);
    else if (v < 1024ULL * 1024)         _snwprintf(out, cch, L"%.1f KB", v / 1024.0);
    else if (v < 1024ULL * 1024 * 1024)  _snwprintf(out, cch, L"%.1f MB", v / (1024.0 * 1024));
    else                                 _snwprintf(out, cch, L"%.2f GB", v / (1024.0 * 1024 * 1024));
    out[cch - 1] = 0;
}

/* Serv-U 스타일 권한 문자열: "RWAD LCR I" (없으면 '-') */
void PermToString(DWORD p, WCHAR *out, int cch)
{
    _snwprintf(out, cch, L"%c%c%c%c %c%c%c %c",
        (p & P_FREAD)   ? L'R' : L'-',
        (p & P_FWRITE)  ? L'W' : L'-',
        (p & P_FAPPEND) ? L'A' : L'-',
        (p & P_FDELETE) ? L'D' : L'-',
        (p & P_DLIST)   ? L'L' : L'-',
        (p & P_DCREATE) ? L'C' : L'-',
        (p & P_DREMOVE) ? L'R' : L'-',
        (p & P_INHERIT) ? L'I' : L'-');
    out[cch - 1] = 0;
}

/* ------------------------------------------------------------------ */
static int CALLBACK BrowseCb(HWND hwnd, UINT msg, LPARAM lp, LPARAM data)
{
    (void)lp;
    if (msg == BFFM_INITIALIZED && data && ((const WCHAR *)data)[0])
        SendMessageW(hwnd, BFFM_SETSELECTIONW, TRUE, data);
    return 0;
}

BOOL BrowseFolder(HWND owner, const WCHAR *title, WCHAR *path)
{
    BROWSEINFOW bi;
    PIDLIST_ABSOLUTE pidl;
    WCHAR buf[MAX_PATH];
    BOOL ok = FALSE;

    ZeroMemory(&bi, sizeof(bi));
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    bi.lpfn      = BrowseCb;
    bi.lParam    = (LPARAM)path;
    pidl = SHBrowseForFolderW(&bi);
    if (pidl) {
        if (SHGetPathFromIDListW(pidl, buf)) {
            WCpy(path, MAX_PATH, buf);   /* path: 호출자 MAX_PATH */
            NormalizeDirPath(path);
            ok = TRUE;
        }
        CoTaskMemFree(pidl);
    }
    return ok;
}
