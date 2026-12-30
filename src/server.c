/*
 * server.c - 리스너, 세션 목록, 통계, 로그인 실패 차단(anti-hammer)
 */
#include "session.h"

CRITICAL_SECTION   g_sessLock;
volatile LONG      g_stopping;
volatile LONGLONG  g_statDown, g_statUp;
volatile LONG      g_statLogins;
volatile LONG      g_statFilesDown, g_statFilesUp;

static volatile LONG s_running;
static volatile LONG s_statConn;
static volatile LONG s_nextSid;
static SOCKET   s_listen = INVALID_SOCKET;
static HANDLE   s_hAccept;
static SESSION *s_head;
static ULONGLONG s_startTick;   /* GetTickCount64 - 49.7일 넘어도 안전 */
static BOOL     s_inited;

void Server_RemoveSession(SESSION *s);

static void ServerInitOnce(void)
{
    WSADATA wsa;
    if (s_inited) return;
    s_inited = TRUE;
    InitializeCriticalSection(&g_sessLock);
    WSAStartup(MAKEWORD(2, 2), &wsa);
}

/* ------------------------------------------------------------------ */
/* 로그인 실패 차단 */
typedef struct {
    DWORD ip;
    int   fails;
    DWORD firstTick;
    BOOL  banned;
    DWORD banStart;
    DWORD banMs;
} HAMMER;

#define HAMMER_SLOTS 64
static HAMMER s_ham[HAMMER_SLOTS];

static HAMMER *HammerFind(DWORD ip, BOOL create)
{
    int i, oldest = 0;
    DWORD now = GetTickCount();
    for (i = 0; i < HAMMER_SLOTS; i++)
        if (s_ham[i].ip == ip && (s_ham[i].fails || s_ham[i].banned)) return &s_ham[i];
    if (!create) return NULL;
    for (i = 0; i < HAMMER_SLOTS; i++) {
        if (!s_ham[i].fails && !s_ham[i].banned) { oldest = i; break; }
        if (now - s_ham[i].firstTick > now - s_ham[oldest].firstTick) oldest = i;
    }
    ZeroMemory(&s_ham[oldest], sizeof(HAMMER));
    s_ham[oldest].ip = ip;
    s_ham[oldest].firstTick = now;
    return &s_ham[oldest];
}

BOOL Hammer_IsBanned(DWORD ipNet)
{
    HAMMER *h;
    BOOL r = FALSE;
    EnterCriticalSection(&g_sessLock);
    h = HammerFind(ipNet, FALSE);
    if (h && h->banned) {
        if (GetTickCount() - h->banStart < h->banMs) r = TRUE;
        else ZeroMemory(h, sizeof(*h));
    }
    LeaveCriticalSection(&g_sessLock);
    return r;
}

void Hammer_Fail(DWORD ipNet, DWORD sid)
{
    HAMMER *h;
    int n, banMin;
    WCHAR ip[32];
    BOOL banNow = FALSE;

    if (ipNet == htonl(INADDR_LOOPBACK)) return;
    EnterCriticalSection(&g_cfgLock);
    n = g_cfg.hammerFails;
    banMin = g_cfg.hammerBanMin;
    LeaveCriticalSection(&g_cfgLock);
    if (n <= 0 || banMin <= 0) return;

    EnterCriticalSection(&g_sessLock);
    h = HammerFind(ipNet, TRUE);
    if (GetTickCount() - h->firstTick > 10 * 60 * 1000) {      /* 10분 지나면 카운트 리셋 */
        h->fails = 0;
        h->firstTick = GetTickCount();
    }
    if (++h->fails >= n && !h->banned) {
        h->banned   = TRUE;
        h->banStart = GetTickCount();
        h->banMs    = (DWORD)banMin * 60000;
        banNow = TRUE;
    }
    LeaveCriticalSection(&g_sessLock);

    if (banNow) {
        FormatIp(ipNet, ip, 32);
        LogMsg(LOG_SEC, sid, L"로그인 %d회 실패 → IP %s 를 %d분 동안 차단합니다.", n, ip, banMin);
    }
}

void Hammer_Ok(DWORD ipNet)
{
    HAMMER *h;
    EnterCriticalSection(&g_sessLock);
    h = HammerFind(ipNet, FALSE);
    if (h && !h->banned) ZeroMemory(h, sizeof(*h));
    LeaveCriticalSection(&g_sessLock);
}

/* ------------------------------------------------------------------ */
static void SendRawClose(SOCKET c, const char *msg)
{
    send(c, msg, (int)strlen(msg), 0);
    shutdown(c, SD_SEND);
    closesocket(c);
}

static unsigned __stdcall AcceptThread(void *arg)
{
    (void)arg;
    for (;;) {
        struct sockaddr_in a;
        int    al = sizeof(a), maxS, e;
        SOCKET c;
        SESSION *s;
        WCHAR  ip[32];

        c = accept(s_listen, (struct sockaddr *)&a, &al);
        if (c == INVALID_SOCKET) {
            if (g_stopping) break;
            e = WSAGetLastError();
            if (e == WSAENOTSOCK || e == WSAEINVAL || e == WSAEINTR) break;
            Sleep(100);
            continue;
        }
        if (g_stopping) { closesocket(c); break; }

        InterlockedIncrement(&s_statConn);
        FormatIp(a.sin_addr.s_addr, ip, 32);

        {   /* 국가별 차단 (같은 IP 의 로그는 10분에 한 번만) */
            WCHAR cc[3];
            if (Geo_IsBlocked(a.sin_addr.s_addr, cc)) {
                static DWORD  seenIp[64];
                static ULONGLONG seenAt[64];
                int i, slot = -1;
                ULONGLONG now = GetTickCount64();
                BOOL logIt = TRUE;
                for (i = 0; i < 64; i++) {
                    if (seenIp[i] == a.sin_addr.s_addr && now - seenAt[i] < 600000) { logIt = FALSE; break; }
                    if (slot < 0 && (!seenIp[i] || now - seenAt[i] >= 600000)) slot = i;
                }
                if (logIt) {
                    if (slot < 0) slot = (int)(now % 64);
                    seenIp[slot] = a.sin_addr.s_addr; seenAt[slot] = now;
                    LogMsg(LOG_SEC, 0, L"국가 차단 (%s): %s 의 접속을 거부했습니다.", cc, ip);
                }
                closesocket(c);
                continue;
            }
        }
        if (Hammer_IsBanned(a.sin_addr.s_addr)) {
            LogMsg(LOG_SEC, 0, L"차단 중인 IP %s 의 접속을 거부했습니다.", ip);
            SendRawClose(c, "421 Your IP is temporarily blocked.\r\n");
            continue;
        }
        EnterCriticalSection(&g_cfgLock);
        maxS = g_cfg.maxSessions;
        LeaveCriticalSection(&g_cfgLock);
        if (maxS > 0 && Server_SessionCount() >= maxS) {
            LogMsg(LOG_SEC, 0, L"최대 세션 수(%d) 초과 → %s 접속 거부", maxS, ip);
            SendRawClose(c, "421 Too many users, try again later.\r\n");
            continue;
        }

        s = (SESSION *)calloc(1, sizeof(SESSION));
        if (!s) { closesocket(c); continue; }
        s->id       = (DWORD)InterlockedIncrement(&s_nextSid);
        s->ctrl     = c;
        s->data     = INVALID_SOCKET;
        s->pasvSock = INVALID_SOCKET;
        s->peer     = a;
        al = sizeof(s->local);
        getsockname(c, (struct sockaddr *)&s->local, &al);
        {   /* 상대가 전원 차단 등으로 사라진 반쯤 열린 연결도 OS가 정리하도록 */
            BOOL ka = TRUE;
            setsockopt(c, SOL_SOCKET, SO_KEEPALIVE, (const char *)&ka, sizeof(ka));
        }
        GetLocalTime(&s->connectTime);
        s->lastActTick = GetTickCount();
        WCPY(s->cwd, L"/");

        s->hThread = (HANDLE)_beginthreadex(NULL, 0, Session_Thread, s, CREATE_SUSPENDED, NULL);
        if (!s->hThread) {
            closesocket(c);
            free(s);
            continue;
        }
        EnterCriticalSection(&g_sessLock);
        s->next = s_head;
        s_head  = s;
        LeaveCriticalSection(&g_sessLock);
        ResumeThread(s->hThread);
    }
    return 0;
}

/* 세션 스레드 종료 직전에 호출 */
void Server_RemoveSession(SESSION *s)
{
    SESSION **pp;
    HANDLE h;
    EnterCriticalSection(&g_sessLock);
    for (pp = &s_head; *pp; pp = &(*pp)->next)
        if (*pp == s) { *pp = s->next; break; }
    if (s->data != INVALID_SOCKET)     { closesocket(s->data);     s->data = INVALID_SOCKET; }
    if (s->pasvSock != INVALID_SOCKET) { closesocket(s->pasvSock); s->pasvSock = INVALID_SOCKET; }
    if (s->ctrl != INVALID_SOCKET)     { closesocket(s->ctrl);     s->ctrl = INVALID_SOCKET; }
    LeaveCriticalSection(&g_sessLock);
    h = s->hThread;
    SecureZeroMemory(s, sizeof(*s));
    free(s);
    if (h) CloseHandle(h);
}

/* ------------------------------------------------------------------ */
BOOL Server_Start(void)
{
    struct sockaddr_in a;
    int   port, opt = 1;
    WCHAR bindIp[64], ipText[32];

    ServerInitOnce();
    if (s_running) return TRUE;

    EnterCriticalSection(&g_cfgLock);
    port = g_cfg.port;
    WCPY(bindIp, g_cfg.bindIp);
    LeaveCriticalSection(&g_cfgLock);

    ZeroMemory(&a, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port   = htons((u_short)port);
    a.sin_addr.s_addr = INADDR_ANY;
    TrimW(bindIp);
    if (bindIp[0] && InetPtonW(AF_INET, bindIp, &a.sin_addr) != 1) {
        LogMsg(LOG_ERR, 0, L"바인드 IP 형식이 잘못되었습니다: %s", bindIp);
        return FALSE;
    }

    s_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s_listen == INVALID_SOCKET) {
        LogMsg(LOG_ERR, 0, L"소켓 생성 실패 (오류 %d)", WSAGetLastError());
        return FALSE;
    }
    setsockopt(s_listen, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&opt, sizeof(opt));
    if (bind(s_listen, (struct sockaddr *)&a, sizeof(a)) != 0) {
        int e = WSAGetLastError();
        LogMsg(LOG_ERR, 0, L"포트 %d 바인드 실패 (오류 %d)%s", port, e,
               e == WSAEADDRINUSE ? L" - 다른 프로그램이 이미 이 포트를 사용 중입니다." :
               e == WSAEACCES ? L" - 접근 거부(권한/방화벽 확인)" : L"");
        closesocket(s_listen);
        s_listen = INVALID_SOCKET;
        return FALSE;
    }
    if (listen(s_listen, SOMAXCONN) != 0) {
        LogMsg(LOG_ERR, 0, L"listen 실패 (오류 %d)", WSAGetLastError());
        closesocket(s_listen);
        s_listen = INVALID_SOCKET;
        return FALSE;
    }

    InterlockedExchange(&g_stopping, 0);

    /* FTPS: 인증서/자격 증명 준비 (실패해도 일반 FTP 로는 동작) */
    {
        BOOL tls;
        EnterCriticalSection(&g_cfgLock);
        tls = g_cfg.tlsEnable;
        LeaveCriticalSection(&g_cfgLock);
        if (tls && !Tls_IsReady() && !Tls_InitServer())
            LogMsg(LOG_ERR, 0, L"FTPS 를 준비하지 못했습니다. 일반 FTP 로만 동작합니다.");
    }

    Geo_Start();
    s_hAccept = (HANDLE)_beginthreadex(NULL, 0, AcceptThread, NULL, 0, NULL);
    if (!s_hAccept) {
        closesocket(s_listen);
        s_listen = INVALID_SOCKET;
        return FALSE;
    }
    s_startTick = GetTickCount64();
    InterlockedExchange(&s_running, 1);

    if (bindIp[0]) WCPY(ipText, bindIp); else WCPY(ipText, L"모든 IP");   /* ipText(32) < bindIp(64) */
    LogMsg(LOG_SYS, 0, L"서버 시작 - %s : %d 포트에서 대기 중", ipText, port);
    if (g_hMain) PostMessageW(g_hMain, WM_APP_STATE, 0, 0);
    return TRUE;
}

void Server_Stop(void)
{
    SESSION *s;
    DWORD t0;

    if (!s_running) return;
    InterlockedExchange(&g_stopping, 1);

    if (s_listen != INVALID_SOCKET) {
        closesocket(s_listen);
        s_listen = INVALID_SOCKET;
    }
    if (s_hAccept) {
        WaitForSingleObject(s_hAccept, 3000);
        CloseHandle(s_hAccept);
        s_hAccept = NULL;
    }

    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s; s = s->next) {
        InterlockedExchange(&s->kick, 1);
        if (s->ctrl != INVALID_SOCKET) shutdown(s->ctrl, SD_BOTH);
        if (s->data != INVALID_SOCKET) shutdown(s->data, SD_BOTH);
    }
    LeaveCriticalSection(&g_sessLock);

    t0 = GetTickCount();
    while (Server_SessionCount() > 0 && GetTickCount() - t0 < 5000)
        Sleep(50);

    InterlockedExchange(&s_running, 0);
    Geo_Stop();
    LogMsg(LOG_SYS, 0, L"서버 정지");
    if (g_hMain) PostMessageW(g_hMain, WM_APP_STATE, 0, 0);
}

BOOL Server_IsRunning(void)
{
    return s_running != 0;
}

int Server_SessionCount(void)
{
    int n = 0;
    SESSION *s;
    if (!s_inited) return 0;
    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s; s = s->next) n++;
    LeaveCriticalSection(&g_sessLock);
    return n;
}

int Server_CountUserSessions(const WCHAR *name, const SESSION *except)
{
    int n = 0;
    SESSION *s;
    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s; s = s->next)
        if (s != except && s->loggedIn && _wcsicmp(s->userName, name) == 0) n++;
    LeaveCriticalSection(&g_sessLock);
    return n;
}

int Server_Snapshot(SESSINFO *out, int max)
{
    int n = 0;
    SESSION *s;
    DWORD now = GetTickCount();
    if (!s_inited) return 0;
    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s && n < max; s = s->next) {
        SESSINFO *o = &out[n++];
        ZeroMemory(o, sizeof(*o));
        o->id = s->id;
        WCPY(o->user, s->loggedIn ? s->userName : L"(로그인 전)");
        FormatIp(s->peer.sin_addr.s_addr, o->ip, 32);
        if (s->ctlTls.active) WCAT(o->ip, s->protP ? L" (TLS)" : L" (TLS-C)");
        o->connected = s->connectTime;
        o->idleSec = (now - s->lastActTick) / 1000;
        wcsncpy(o->lastCmd, s->lastCmd, 127);
        if (s->xferring) {
            WCHAR sz[32], sp[32];
            DWORD ms = now - s->xferStartTick;
            LONGLONG b = s->xferBytes;
            FormatBytes((ULONGLONG)b, sz, 32);
            FormatBytes(ms ? (ULONGLONG)(b * 1000 / ms) : 0, sp, 32);
            _snwprintf(o->status, 255, L"%s %s  (%s, %s/s)", s->xferUpload ? L"↑ 업로드" : L"↓ 다운로드",
                       s->xferName, sz, sp);
            o->status[255] = 0;
        } else {
            WCPY(o->status, s->loggedIn ? L"대기" : L"로그인 대기");
        }
    }
    LeaveCriticalSection(&g_sessLock);
    return n;
}

void Server_Kick(DWORD sid)
{
    SESSION *s;
    if (!s_inited) return;
    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s; s = s->next) {
        if (s->id == sid) {
            InterlockedExchange(&s->kick, 1);
            if (s->ctrl != INVALID_SOCKET) shutdown(s->ctrl, SD_BOTH);
            if (s->data != INVALID_SOCKET) shutdown(s->data, SD_BOTH);
            break;
        }
    }
    LeaveCriticalSection(&g_sessLock);
    LogMsg(LOG_SEC, sid, L"관리자가 세션 연결을 끊었습니다.");
}

void Server_GetStats(LONG *conn, LONG *logins, LONGLONG *down, LONGLONG *up, DWORD *uptimeSec)
{
    *conn   = s_statConn;
    *logins = g_statLogins;
    /* 32비트(x86) 빌드에서도 64비트 값을 찢어짐 없이 읽기 */
    *down   = InterlockedCompareExchange64(&g_statDown, 0, 0);
    *up     = InterlockedCompareExchange64(&g_statUp, 0, 0);
    *uptimeSec = s_running ? (DWORD)((GetTickCount64() - s_startTick) / 1000) : 0;
}

/* ================================================================== */
/*  로그인 메시지 파일 (Serv-U 형식 변수 치환)                          */
/* ================================================================== */
#define LOGIN_RING 4096
static ULONGLONG s_loginTick[LOGIN_RING];   /* 최근 로그인 시각 (GetTickCount64) */
static int       s_loginPos;

void Server_NoteLogin(void)
{
    InterlockedIncrement(&g_statLogins);
    if (!s_inited) return;
    EnterCriticalSection(&g_sessLock);
    s_loginTick[s_loginPos] = GetTickCount64();
    s_loginPos = (s_loginPos + 1) % LOGIN_RING;
    LeaveCriticalSection(&g_sessLock);
}

static int Logins24h(void)
{
    ULONGLONG now = GetTickCount64();
    int i, n = 0;
    if (!s_inited) return 0;
    EnterCriticalSection(&g_sessLock);
    for (i = 0; i < LOGIN_RING; i++)
        if (s_loginTick[i] && now - s_loginTick[i] < 24ULL * 3600 * 1000) n++;
    LeaveCriticalSection(&g_sessLock);
    return n;
}

/* 지금 진행 중인 전송들의 속도 합 (바이트/초) */
static ULONGLONG CurrentRate(int *nowUsers)
{
    SESSION  *s;
    DWORD     now = GetTickCount();
    ULONGLONG sum = 0;
    int       n = 0;
    if (!s_inited) { *nowUsers = 0; return 0; }
    EnterCriticalSection(&g_sessLock);
    for (s = s_head; s; s = s->next) {
        if (s->loggedIn) n++;
        if (s->xferring) {
            DWORD ms = now - s->xferStartTick;
            if (ms) sum += (ULONGLONG)s->xferBytes * 1000 / ms;
        }
    }
    LeaveCriticalSection(&g_sessLock);
    *nowUsers = n;
    return sum;
}

/* 파일 읽기: BOM(UTF-8/UTF-16LE) → 그대로, 아니면 UTF-8 시도 후 실패하면 CP949 */
static WCHAR *ReadTextFile(const WCHAR *path)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    DWORD  size, rd = 0;
    BYTE  *b;
    WCHAR *w = NULL;
    int    n;
    if (h == INVALID_HANDLE_VALUE) return NULL;
    size = GetFileSize(h, NULL);
    if (size == INVALID_FILE_SIZE || size > 64 * 1024) { CloseHandle(h); return NULL; }
    b = (BYTE *)malloc(size + 2);
    if (!b) { CloseHandle(h); return NULL; }
    ReadFile(h, b, size, &rd, NULL);
    CloseHandle(h);
    b[rd] = b[rd + 1] = 0;
    if (rd >= 2 && b[0] == 0xFF && b[1] == 0xFE) {
        n = (int)(rd - 2) / 2;
        w = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
        if (w) { memcpy(w, b + 2, n * sizeof(WCHAR)); w[n] = 0; }
    } else {
        const char *p = (const char *)b;
        int len = (int)rd, cp = CP_UTF8;
        if (rd >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) { p += 3; len -= 3; }
        else if (len && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, len, NULL, 0) <= 0) cp = 949;
        n = len ? MultiByteToWideChar(cp, 0, p, len, NULL, 0) : 0;
        w = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
        if (w) { if (n) MultiByteToWideChar(cp, 0, p, len, w, n); w[n] = 0; }
    }
    free(b);
    return w;
}

/* file 을 읽어 변수를 채운 결과 (malloc, 호출자가 free). 파일이 없으면 NULL */
WCHAR *Server_BuildSignon(const WCHAR *file, const WCHAR *user, const WCHAR *ip)
{
    enum { V_NAME, V_IP, V_DATE, V_TIME, V_U24, V_UALL, V_UNOW, V_SD, V_SH, V_SM, V_SS,
           V_KBDN, V_KBUP, V_FDN, V_FUP, V_AVG, V_KBPS, V_DAYS, V_HOURS, V_MINS, V_SECS };
    static const struct { const WCHAR *name; int id; } vars[] = {   /* 긴 이름부터 비교 */
        { L"%ServerFilesDown", V_FDN }, { L"%ServerFilesUp", V_FUP }, { L"%ServerKbDown", V_KBDN },
        { L"%ServerHours", V_SH }, { L"%ServerKbUp", V_KBUP }, { L"%ServerKBps", V_KBPS },
        { L"%ServerDays", V_SD }, { L"%ServerMins", V_SM }, { L"%ServerSecs", V_SS },
        { L"%ServerAvg", V_AVG }, { L"%Hours", V_HOURS }, { L"%Name", V_NAME }, { L"%Date", V_DATE },
        { L"%Time", V_TIME }, { L"%U24h", V_U24 }, { L"%UAll", V_UALL }, { L"%UNow", V_UNOW },
        { L"%Days", V_DAYS }, { L"%Mins", V_MINS }, { L"%Secs", V_SECS }, { L"%IP", V_IP }
    };
    WCHAR    *src, *out, *o, val[64];
    const WCHAR *p;
    size_t    cap;
    LONG      conn, logins;
    LONGLONG  down, up;
    DWORD     upSec;
    SYSTEMTIME st;
    ULONGLONG rate;
    int       nowUsers, k;

    if (!file || !file[0]) return NULL;
    {   /* 상대 경로는 실행 폴더(FtpServer.exe 위치) 기준 */
        WCHAR full[MAX_PATH];
        ExeRelToFull(file, full, MAX_PATH);
        src = ReadTextFile(full);
    }
    if (!src) return NULL;
    Server_GetStats(&conn, &logins, &down, &up, &upSec);
    rate = CurrentRate(&nowUsers);
    GetLocalTime(&st);

    cap = wcslen(src) * 2 + 1024;
    out = (WCHAR *)malloc(cap * sizeof(WCHAR));
    if (!out) { free(src); return NULL; }
    o = out;
    for (p = src; *p; ) {
        int hit = -1;
        size_t nl = 0;
        if (*p == L'%') {
            for (k = 0; k < (int)(sizeof(vars) / sizeof(vars[0])); k++) {
                nl = wcslen(vars[k].name);
                if (_wcsnicmp(p, vars[k].name, nl) == 0) { hit = vars[k].id; break; }
            }
        }
        if (hit < 0) {
            if ((size_t)(o - out) + 2 >= cap) break;
            *o++ = *p++;
            continue;
        }
        val[0] = 0;
        switch (hit) {
        case V_NAME:  wcsncpy(val, user ? user : L"", 63); val[63] = 0; break;
        case V_IP:    wcsncpy(val, ip ? ip : L"", 63); val[63] = 0; break;
        case V_DATE:  _snwprintf(val, 64, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay); break;
        case V_TIME:  _snwprintf(val, 64, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond); break;
        case V_U24:   _snwprintf(val, 64, L"%d", Logins24h()); break;
        case V_UALL:  _snwprintf(val, 64, L"%ld", logins); break;
        case V_UNOW:  _snwprintf(val, 64, L"%d", nowUsers); break;
        case V_SD: case V_DAYS:  _snwprintf(val, 64, L"%lu", upSec / 86400); break;
        case V_SH: case V_HOURS: _snwprintf(val, 64, L"%lu", (upSec / 3600) % 24); break;
        case V_SM: case V_MINS:  _snwprintf(val, 64, L"%lu", (upSec / 60) % 60); break;
        case V_SS: case V_SECS:  _snwprintf(val, 64, L"%lu", upSec % 60); break;
        case V_KBDN:  _snwprintf(val, 64, L"%I64d", down / 1024); break;
        case V_KBUP:  _snwprintf(val, 64, L"%I64d", up / 1024); break;
        case V_FDN:   _snwprintf(val, 64, L"%ld", g_statFilesDown); break;
        case V_FUP:   _snwprintf(val, 64, L"%ld", g_statFilesUp); break;
        case V_AVG:   _snwprintf(val, 64, L"%.1f", upSec ? (double)(down + up) / 1024.0 / upSec : 0.0); break;
        case V_KBPS:  _snwprintf(val, 64, L"%.1f", (double)rate / 1024.0); break;
        }
        val[63] = 0;
        if ((size_t)(o - out) + wcslen(val) + 2 >= cap) break;
        WCpy(o, cap - (size_t)(o - out), val);
        o += wcslen(val);
        p += nl;
    }
    *o = 0;
    free(src);
    return out;
}
