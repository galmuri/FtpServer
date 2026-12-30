/*
 * session.c - FTP 세션 스레드 및 명령 처리 (RFC 959 / 2389 / 2428 / 3659)
 *
 * - 사용자는 홈 디렉터리 안에 잠금 (가상 경로 "/" = 홈)
 * - 디렉터리 접근 규칙: 가장 길게 일치하는 경로 규칙 적용 (상속 플래그 고려)
 * - 데이터 전송: 블로킹 소켓 + 타임아웃, 전송 중 ABOR / 연결 끊기 감지
 */
#include "session.h"

void Server_RemoveSession(SESSION *s);

#define XFER_BUF        (64 * 1024)
#define DATA_TIMEOUT_MS 60000
#define LOGIN_TIMEOUT_MS 120000

/* ================================================================== */
/*  제어 연결 송신                                                     */
/* ================================================================== */
static UINT SessCP(const SESSION *s) { return s->utf8 ? CP_UTF8 : CP_ACP; }

static BOOL SendAll(SOCKET sk, const char *p, int n)
{
    while (n > 0) {
        int r = send(sk, p, n, 0);
        if (r <= 0) return FALSE;
        p += r;
        n -= r;
    }
    return TRUE;
}

/* 제어 연결로 원문 전송 (AUTH TLS 후에는 암호화) */
static BOOL CtrlSend(SESSION *s, const char *p, int n)
{
    if (s->ctlTls.active) return Tls_Send(s->ctrl, &s->ctlTls, p, n);
    return SendAll(s->ctrl, p, n);
}

/* 제어 연결 수신 (TLS 이면 복호화) */
static int CtrlRecv(SESSION *s, char *p, int max)
{
    if (s->ctlTls.active) return Tls_Recv(s->ctrl, &s->ctlTls, p, max);
    return recv(s->ctrl, p, max, 0);
}

/* 여러 줄 응답 등 원문 전송 (WCHAR → 세션 인코딩) */
static void SendTextW(SESSION *s, const WCHAR *text, BOOL logIt)
{
    int   n = WideCharToMultiByte(SessCP(s), 0, text, -1, NULL, 0, NULL, NULL);
    char *buf;
    if (n <= 0) return;
    buf = (char *)malloc(n);
    if (!buf) return;
    WideCharToMultiByte(SessCP(s), 0, text, -1, buf, n, NULL, NULL);
    CtrlSend(s, buf, n - 1);
    free(buf);
    if (logIt) {
        WCHAR first[256];
        const WCHAR *e = wcsstr(text, L"\r\n");
        int len = e ? (int)(e - text) : (int)wcslen(text);
        if (len > 255) len = 255;
        wcsncpy(first, text, len);
        first[len] = 0;
        LogMsg(LOG_REPLY, s->id, L"%s", first);
    }
}

static void Reply(SESSION *s, int code, const WCHAR *fmt, ...)
{
    WCHAR   msg[1400], line[1500];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, 1399, fmt, ap);
    va_end(ap);
    msg[1399] = 0;
    _snwprintf(line, 1497, L"%d %s", code, msg);
    line[1497] = 0;
    LogMsg(LOG_REPLY, s->id, L"%s", line);
    WCAT(line, L"\r\n");
    SendTextW(s, line, FALSE);
}

/* ================================================================== */
/*  제어 연결 수신                                                     */
/* ================================================================== */
static DWORD IdleLimitMs(const SESSION *s)
{
    int m;
    if (!s->loggedIn) return LOGIN_TIMEOUT_MS;
    m = s->user.idleMin > 0 ? s->user.idleMin : s->serverIdleMin;
    return m > 0 ? (DWORD)m * 60000 : 0;
}

/* 버퍼에서 한 줄 꺼내기 (텔넷 IAC 시퀀스 제거) */
static BOOL TakeLine(SESSION *s, char *out, int max)
{
    char *nl = (char *)memchr(s->rbuf, '\n', s->rlen);
    int   len, i, j = 0;
    if (!nl) return FALSE;
    len = (int)(nl - s->rbuf);
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s->rbuf[i];
        if (c == 0xFF) { i++; continue; }        /* IAC + 명령 바이트 */
        if (c == '\r' || c == 0) continue;
        if (j < max - 1) out[j++] = (char)c;
    }
    out[j] = 0;
    memmove(s->rbuf, nl + 1, s->rlen - len - 1);
    s->rlen -= len + 1;
    return TRUE;
}

/* 1: 한 줄 수신, 0: 연결 끊김, -1: 강제 종료/유휴 시간 초과 */
static int ReadLine(SESSION *s, char *out, int max)
{
    for (;;) {
        fd_set fs;
        struct timeval tv;
        int    r, n;
        DWORD  lim;

        if (TakeLine(s, out, max)) return 1;
        if (s->rlen >= (int)sizeof(s->rbuf) - 1) {
            s->rlen = 0;
            Reply(s, 500, L"Command line too long.");
        }
        if (Tls_Pending(&s->ctlTls)) {
            r = 1;                                   /* 이미 받아 둔 TLS 데이터 */
        } else {
            FD_ZERO(&fs);
            FD_SET(s->ctrl, &fs);
            tv.tv_sec = 1;
            tv.tv_usec = 0;
            r = select(0, &fs, NULL, NULL, &tv);
        }
        if (s->kick || g_stopping) return -1;
        if (r < 0) return 0;
        if (r == 0) {
            lim = IdleLimitMs(s);
            if (lim && GetTickCount() - s->lastActTick > lim) {
                Reply(s, 421, L"Idle timeout, closing control connection.");
                LogMsg(LOG_SYS, s->id, L"유휴 시간 초과로 연결을 종료합니다.");
                return -1;
            }
            continue;
        }
        n = CtrlRecv(s, s->rbuf + s->rlen, (int)sizeof(s->rbuf) - 1 - s->rlen);
        if (n <= 0) return 0;
        s->rlen += n;
    }
}

/* 전송 중 제어 연결 확인: ABOR 가 오면 TRUE (다른 명령은 버퍼에 남겨둠) */
static BOOL CheckAbort(SESSION *s)
{
    fd_set fs;
    struct timeval tv = { 0, 0 };
    char  *nl, line[32];
    int    i, j = 0, len;

    FD_ZERO(&fs);
    FD_SET(s->ctrl, &fs);
    if (Tls_Pending(&s->ctlTls) || select(0, &fs, NULL, NULL, &tv) > 0) {
        int room = (int)sizeof(s->rbuf) - 1 - s->rlen;
        if (room > 0) {
            int n = CtrlRecv(s, s->rbuf + s->rlen, room);
            if (n <= 0) { InterlockedExchange(&s->kick, 1); return TRUE; }
            s->rlen += n;
        }
    }
    nl = (char *)memchr(s->rbuf, '\n', s->rlen);
    if (!nl) return FALSE;
    len = (int)(nl - s->rbuf);
    for (i = 0; i < len && j < 31; i++) {
        unsigned char c = (unsigned char)s->rbuf[i];
        if (c == 0xFF) { i++; continue; }
        if (c < 0x20) continue;
        line[j++] = (char)c;
    }
    line[j] = 0;
    if (_strnicmp(line, "ABOR", 4) == 0) {
        memmove(s->rbuf, nl + 1, s->rlen - len - 1);
        s->rlen -= len + 1;
        LogMsg(LOG_CMD, s->id, L"ABOR");
        return TRUE;
    }
    return FALSE;
}

/* ================================================================== */
/*  경로 처리                                                          */
/* ================================================================== */
/* cwd + arg → 정규화된 가상 경로 ("/a/b") */
static BOOL MakeVPath(const SESSION *s, const WCHAR *arg, WCHAR *out)
{
    static const int MAXC = 256;
    WCHAR  tmp[VPATH_LEN * 2];
    WCHAR *comps[256];
    WCHAR *p, *tok;
    int    n = 0, i;
    size_t used;

    if (!arg || !arg[0])                         _snwprintf(tmp, VPATH_LEN * 2, L"%s", s->cwd);
    else if (arg[0] == L'/' || arg[0] == L'\\')  _snwprintf(tmp, VPATH_LEN * 2, L"%s", arg);
    else                                         _snwprintf(tmp, VPATH_LEN * 2, L"%s/%s", s->cwd, arg);
    tmp[VPATH_LEN * 2 - 1] = 0;

    for (p = tmp; *p; p++) if (*p == L'\\') *p = L'/';
    p = tmp;
    while (*p) {
        while (*p == L'/') p++;
        if (!*p) break;
        tok = p;
        while (*p && *p != L'/') p++;
        if (*p) { *p = 0; p++; }
        if (wcscmp(tok, L".") == 0) continue;
        if (wcscmp(tok, L"..") == 0) { if (n > 0) n--; continue; }
        if (wcspbrk(tok, L":<>|\"")) return FALSE;
        if (n >= MAXC) return FALSE;
        comps[n++] = tok;
    }
    if (n == 0) { WCpy(out, VPATH_LEN, L"/"); return TRUE; }   /* out: VPATH_LEN */
    out[0] = 0;
    used = 0;
    for (i = 0; i < n; i++) {
        size_t l = wcslen(comps[i]);
        if (used + l + 2 >= VPATH_LEN) return FALSE;
        out[used++] = L'/';
        memcpy(out + used, comps[i], l * sizeof(WCHAR));
        used += l;
    }
    out[used] = 0;
    return TRUE;
}

/* base 와 같거나 그 아래인가 */
static BOOL UnderPath(const WCHAR *path, const WCHAR *base)
{
    size_t n = wcslen(base);
    if (!n || _wcsnicmp(path, base, n) != 0) return FALSE;
    return path[n] == 0 || path[n] == L'\\' || base[n - 1] == L'\\';
}

/* base 아래 나머지 rest 를 붙임 (rest 는 "", "\x\y" 또는 "x\y") */
static BOOL JoinPath(const WCHAR *base, const WCHAR *rest, WCHAR *out, size_t cch)
{
    size_t bl = wcslen(base);
    while (*rest == L'\\') rest++;
    if (!*rest) { return WCpy(out, cch, base); }
    if (bl + wcslen(rest) + 2 >= cch) return FALSE;
    WCpy(out, cch, base);
    if (bl && out[bl - 1] != L'\\') WCat(out, cch, L"\\");
    if (!WCat(out, cch, rest)) return FALSE;
    return TRUE;
}

/* 논리 경로(홈 기준) → 가상 경로 연결 적용한 실제 경로. 가장 길게 일치하는 연결 사용 */
static BOOL MapVirtual(const SESSION *s, const WCHAR *logical, WCHAR *real)
{
    int k, best = -1;
    size_t bestLen = 0;
    for (k = 0; k < s->nVp; k++) {
        size_t n = wcslen(s->vpLog[k]);
        if (n > bestLen && UnderPath(logical, s->vpLog[k])) { best = k; bestLen = n; }
    }
    if (best < 0) return WCpy(real, VPATH_LEN, logical);   /* real: VPATH_LEN */
    return JoinPath(s->vpPhys[best], logical + bestLen, real, VPATH_LEN);
}

/* 실제 경로 real 이 가상 경로 대상 그 자체인가 (삭제·이름 변경 금지) */
static BOOL IsVpTarget(const SESSION *s, const WCHAR *real)
{
    int k;
    for (k = 0; k < s->nVp; k++) if (_wcsicmp(real, s->vpPhys[k]) == 0) return TRUE;
    return FALSE;
}

/* 가상 경로 → 실제 경로. 홈 밖으로 나가면 실패. logical: 연결 적용 전 경로 (NULL 가능) */
static BOOL VToRealL(const SESSION *s, const WCHAR *v, WCHAR *real, WCHAR *logical)
{
    WCHAR  tmp[VPATH_LEN + MAX_PATH], full[VPATH_LEN + MAX_PATH];
    const WCHAR *home = s->user.home;
    size_t hl = wcslen(home), l;
    WCHAR *p;
    DWORD  r;

    WCPY(tmp, home);
    if (wcscmp(v, L"/") != 0) {
        l = wcslen(tmp);
        if (l && tmp[l - 1] != L'\\') WCAT(tmp, L"\\");
        if (wcslen(tmp) + wcslen(v) >= VPATH_LEN) return FALSE;
        WCAT(tmp, v + 1);
        for (p = tmp; *p; p++) if (*p == L'/') *p = L'\\';
    }
    r = GetFullPathNameW(tmp, VPATH_LEN, full, NULL);
    if (r == 0 || r >= VPATH_LEN) return FALSE;
    NormalizeDirPath(full);
    /* 홈 디렉터리 안인지 재확인 (".. " 같은 우회 차단) */
    if (_wcsnicmp(full, home, hl) != 0) return FALSE;
    if (full[hl] != 0 && full[hl] != L'\\' && !(hl && home[hl - 1] == L'\\')) return FALSE;
    if (logical && !WCpy(logical, VPATH_LEN, full)) return FALSE;   /* logical: VPATH_LEN */
    return MapVirtual(s, full, real);
}

static BOOL Resolve(const SESSION *s, const WCHAR *arg, WCHAR *v, WCHAR *real)
{
    return MakeVPath(s, arg, v) && VToRealL(s, v, real, NULL);
}

static BOOL ResolveL(const SESSION *s, const WCHAR *arg, WCHAR *v, WCHAR *real, WCHAR *logical)
{
    return MakeVPath(s, arg, v) && VToRealL(s, v, real, logical);
}

/* 경로에 적용되는 권한: 가장 길게 일치하는 규칙. *matched = 적용된 규칙이 있음 */
static DWORD GetPermRaw(const SESSION *s, const WCHAR *real, BOOL *matched)
{
    int   i, bestLen = -1;
    DWORD best = 0;
    /* 사용자 규칙이 앞에 있으므로 같은 길이면 사용자 규칙이 이김 (len > bestLen) */
    for (i = 0; i < s->nEffDir; i++) {
        const DIRACCESS *d = &s->effDir[i];
        int len = (int)wcslen(d->path);
        if (len == 0 || _wcsnicmp(real, d->path, len) != 0) continue;
        if (real[len] == 0) {                                   /* 정확히 일치 */
            if (len > bestLen) { bestLen = len; best = d->perm; }
        } else if ((real[len] == L'\\' || d->path[len - 1] == L'\\') && (d->perm & P_INHERIT)) {
            if (len > bestLen) { bestLen = len; best = d->perm; }
        }
    }
    *matched = (bestLen >= 0);
    return best;
}

/* 실제 경로에 규칙이 있으면 그 규칙 (Serv-U 방식).
   없고 가상 경로 안이면 '보이는 위치'(예: D:\ftp\(1)\x)에 적용되는 규칙을 따름 */
static DWORD GetPerm(const SESSION *s, const WCHAR *real)
{
    BOOL  m;
    DWORD p = GetPermRaw(s, real, &m);
    int   k;
    if (m) return p;
    for (k = 0; k < s->nVp; k++) {
        WCHAR lg[VPATH_LEN];
        if (!UnderPath(real, s->vpPhys[k])) continue;
        if (!JoinPath(s->vpLog[k], real + wcslen(s->vpPhys[k]), lg, VPATH_LEN)) continue;
        p = GetPermRaw(s, lg, &m);
        if (m) return p;
    }
    return 0;
}

static DWORD GetAttr(const WCHAR *real)
{
    return GetFileAttributesW(real);
}
#define IS_DIR(a)  ((a) != INVALID_FILE_ATTRIBUTES && ((a) & FILE_ATTRIBUTE_DIRECTORY))
#define IS_FILE(a) ((a) != INVALID_FILE_ATTRIBUTES && !((a) & FILE_ATTRIBUTE_DIRECTORY))

static void ParentOf(const WCHAR *real, WCHAR *out, size_t cch)
{
    WCHAR *p;
    WCpy(out, cch, real);
    p = wcsrchr(out, L'\\');
    if (p) {
        if (p == out + 2 && out[1] == L':') p[1] = 0;   /* "D:\" */
        else *p = 0;
    }
}

static const WCHAR *BaseName(const WCHAR *path)
{
    const WCHAR *p = wcsrchr(path, L'\\');
    const WCHAR *q = wcsrchr(path, L'/');
    if (q > p) p = q;
    return p ? p + 1 : path;
}

/* PWD 응답용: 큰따옴표를 두 번 */
static void QuotePath(const WCHAR *in, WCHAR *out, int cch)
{
    int j = 0;
    for (; *in && j < cch - 2; in++) {
        if (*in == L'"') out[j++] = L'"';
        out[j++] = *in;
    }
    out[j] = 0;
}

/* ================================================================== */
/*  데이터 연결                                                        */
/* ================================================================== */
static void CloseData(SESSION *s)
{
    Tls_Close(INVALID_SOCKET, &s->dataTls, FALSE);     /* 남아 있으면 해제만 */
    EnterCriticalSection(&g_sessLock);
    if (s->data != INVALID_SOCKET) { closesocket(s->data); s->data = INVALID_SOCKET; }
    LeaveCriticalSection(&g_sessLock);
}

static void ClosePasv(SESSION *s)
{
    EnterCriticalSection(&g_sessLock);
    if (s->pasvSock != INVALID_SOCKET) { closesocket(s->pasvSock); s->pasvSock = INVALID_SOCKET; }
    LeaveCriticalSection(&g_sessLock);
}

static BOOL DoPasv(SESSION *s, USHORT *outPort)
{
    SOCKET ls;
    struct sockaddr_in a;
    int    range, start, i, port = 0;

    ClosePasv(s);
    s->havePort = FALSE;
    ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) return FALSE;

    a = s->local;
    range = s->pasvMax - s->pasvMin + 1;
    if (range <= 0 || s->pasvMin <= 0) {               /* 범위 미설정 → OS 가 선택 */
        a.sin_port = 0;
        if (bind(ls, (struct sockaddr *)&a, sizeof(a)) != 0) { closesocket(ls); return FALSE; }
    } else {
        start = (int)((GetTickCount() ^ (s->id * 7919)) % (DWORD)range);
        for (i = 0; i < range; i++) {
            port = s->pasvMin + (start + i) % range;
            a.sin_port = htons((u_short)port);
            if (bind(ls, (struct sockaddr *)&a, sizeof(a)) == 0) break;
        }
        if (i == range) {
            closesocket(ls);
            LogMsg(LOG_ERR, s->id, L"PASV 포트 범위(%d-%d)에 사용 가능한 포트가 없습니다.", s->pasvMin, s->pasvMax);
            return FALSE;
        }
    }
    if (listen(ls, 1) != 0) { closesocket(ls); return FALSE; }
    i = sizeof(a);
    getsockname(ls, (struct sockaddr *)&a, &i);
    *outPort = ntohs(a.sin_port);

    EnterCriticalSection(&g_sessLock);
    s->pasvSock = ls;
    LeaveCriticalSection(&g_sessLock);
    return TRUE;
}

static BOOL OpenData(SESSION *s)
{
    SOCKET d = INVALID_SOCKET;
    DWORD  to = DATA_TIMEOUT_MS;

    if (s->pasvSock != INVALID_SOCKET) {
        DWORD t0 = GetTickCount();
        for (;;) {
            fd_set fs;
            struct timeval tv = { 0, 500000 };
            int r;
            FD_ZERO(&fs);
            FD_SET(s->pasvSock, &fs);
            r = select(0, &fs, NULL, NULL, &tv);
            if (s->kick || g_stopping) break;
            if (r > 0) {
                struct sockaddr_in a;
                int al = sizeof(a);
                d = accept(s->pasvSock, (struct sockaddr *)&a, &al);
                if (d != INVALID_SOCKET && a.sin_addr.s_addr != s->peer.sin_addr.s_addr) {
                    WCHAR ip[32];
                    FormatIp(a.sin_addr.s_addr, ip, 32);
                    LogMsg(LOG_SEC, s->id, L"다른 IP(%s)의 데이터 연결을 거부했습니다.", ip);
                    closesocket(d);
                    d = INVALID_SOCKET;
                    continue;
                }
                break;
            }
            if (r < 0) break;
            if (GetTickCount() - t0 > 30000) break;
        }
        ClosePasv(s);
    } else if (s->havePort) {
        d = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (d != INVALID_SOCKET && connect(d, (struct sockaddr *)&s->portAddr, sizeof(s->portAddr)) != 0) {
            closesocket(d);
            d = INVALID_SOCKET;
        }
    }
    if (d == INVALID_SOCKET) return FALSE;

    setsockopt(d, SOL_SOCKET, SO_SNDTIMEO, (const char *)&to, sizeof(to));
    setsockopt(d, SOL_SOCKET, SO_RCVTIMEO, (const char *)&to, sizeof(to));
    EnterCriticalSection(&g_sessLock);
    s->data = d;
    LeaveCriticalSection(&g_sessLock);

    /* PROT P: 데이터 연결도 TLS 핸드셰이크 */
    if (s->protP) {
        if (!Tls_Accept(d, &s->dataTls, NULL, 0, 30000, &s->kick)) {
            LogMsg(LOG_ERR, s->id, L"데이터 연결 TLS 핸드셰이크 실패");
            CloseData(s);
            return FALSE;
        }
    }
    return TRUE;
}

/* 데이터 연결 송수신 (PROT P 이면 암호화) */
static BOOL DataSend(SESSION *s, const char *p, int n)
{
    if (s->dataTls.active) return Tls_Send(s->data, &s->dataTls, p, n);
    return SendAll(s->data, p, n);
}

static int DataRecv(SESSION *s, char *p, int max)
{
    if (s->dataTls.active) return Tls_Recv(s->data, &s->dataTls, p, max);
    return recv(s->data, p, max, 0);
}

/* 송신 정상 종료: TLS close_notify 후 FIN */
static void DataEnd(SESSION *s)
{
    if (s->dataTls.active) Tls_Close(s->data, &s->dataTls, TRUE);
    shutdown(s->data, SD_SEND);
}

/* ================================================================== */
/*  파일 전송                                                          */
/* ================================================================== */
enum { XR_OK = 0, XR_ABORT = 1, XR_ERROR = 2 };

static void XferBegin(SESSION *s, const WCHAR *name, BOOL upload)
{
    EnterCriticalSection(&g_sessLock);
    wcsncpy(s->xferName, name, 127);
    s->xferName[127] = 0;
    s->xferUpload    = upload;
    s->xferBytes     = 0;
    s->xferStartTick = GetTickCount();
    s->xferring      = TRUE;
    LeaveCriticalSection(&g_sessLock);
}

static void XferEnd(SESSION *s)
{
    EnterCriticalSection(&g_sessLock);
    s->xferring = FALSE;
    LeaveCriticalSection(&g_sessLock);
}

static void Throttle(SESSION *s, int limitKB, LONGLONG bytes, DWORD startTick)
{
    if (limitKB <= 0) return;
    for (;;) {
        LONGLONG expect = bytes * 1000 / ((LONGLONG)limitKB * 1024);
        DWORD    el = GetTickCount() - startTick;
        DWORD    d;
        if ((LONGLONG)el >= expect || s->kick || g_stopping) return;
        d = (DWORD)(expect - el);
        Sleep(d > 200 ? 200 : d);
    }
}

static int ChunkSize(int limitKB)
{
    int c;
    if (limitKB <= 0) return XFER_BUF;
    c = limitKB * 1024 / 5;              /* 약 0.2초 분량 */
    if (c < 4096) c = 4096;
    if (c > XFER_BUF) c = XFER_BUF;
    return c;
}

static int SendFileData(SESSION *s, HANDLE h)
{
    char    *buf = (char *)malloc(XFER_BUF);
    LONGLONG sent = 0;
    DWORD    t0 = GetTickCount(), rd;
    int      chunk = ChunkSize(s->user.dlLimitKB), res = XR_OK;

    if (!buf) return XR_ERROR;
    for (;;) {
        if (s->kick || g_stopping) { res = XR_ERROR; break; }
        if (CheckAbort(s))         { res = XR_ABORT; break; }
        if (!ReadFile(h, buf, chunk, &rd, NULL)) { res = XR_ERROR; break; }
        if (rd == 0) break;
        if (!DataSend(s, buf, (int)rd)) { res = XR_ERROR; break; }
        sent += rd;
        s->xferBytes   = sent;
        s->lastActTick = GetTickCount();
        InterlockedExchangeAdd64(&g_statDown, rd);
        Throttle(s, s->user.dlLimitKB, sent, t0);
    }
    if (res == XR_OK) DataEnd(s);
    free(buf);
    return res;
}

static int RecvFileData(SESSION *s, HANDLE h)
{
    char    *buf = (char *)malloc(XFER_BUF);
    LONGLONG got = 0;
    DWORD    t0 = GetTickCount(), wr;
    int      chunk = ChunkSize(s->user.ulLimitKB), res = XR_OK, n;

    if (!buf) return XR_ERROR;
    for (;;) {
        if (s->kick || g_stopping) { res = XR_ERROR; break; }
        if (CheckAbort(s))         { res = XR_ABORT; break; }
        n = DataRecv(s, buf, chunk);
        if (n == 0) break;                               /* 클라이언트가 전송 완료 */
        if (n < 0) { res = XR_ERROR; break; }
        if (!WriteFile(h, buf, (DWORD)n, &wr, NULL) || wr != (DWORD)n) { res = XR_ERROR; break; }
        got += n;
        s->xferBytes   = got;
        s->lastActTick = GetTickCount();
        InterlockedExchangeAdd64(&g_statUp, n);
        Throttle(s, s->user.ulLimitKB, got, t0);
    }
    free(buf);
    return res;
}

static void FinishXfer(SESSION *s, int r, const WCHAR *okMsg)
{
    CloseData(s);
    XferEnd(s);
    if (r == XR_OK) {
        Reply(s, 226, L"%s", okMsg);
    } else if (r == XR_ABORT) {
        Reply(s, 426, L"Connection closed; transfer aborted.");
        Reply(s, 226, L"ABOR command successful.");
    } else if (!s->kick && !g_stopping) {
        Reply(s, 426, L"Connection closed; transfer aborted.");
    }
}

static void LogXfer(SESSION *s, BOOL up, int r, const WCHAR *v, LONGLONG bytes, DWORD t0)
{
    WCHAR sz[32], sp[32];
    DWORD ms = GetTickCount() - t0;
    if (r == XR_OK) InterlockedIncrement(up ? &g_statFilesUp : &g_statFilesDown);
    FormatBytes((ULONGLONG)bytes, sz, 32);
    FormatBytes(ms ? (ULONGLONG)(bytes * 1000 / ms) : (ULONGLONG)bytes, sp, 32);
    LogMsg(LOG_XFER, s->id, L"%s %s: %s  (%s, %s/s)",
           up ? L"업로드" : L"다운로드",
           r == XR_OK ? L"완료" : (r == XR_ABORT ? L"중단(ABOR)" : L"실패"),
           v, sz, sp);
}

/* ================================================================== */
/*  목록 생성                                                          */
/* ================================================================== */
typedef struct { char *p; size_t len, cap; } DBUF;

static void DbAppendW(SESSION *s, DBUF *b, const WCHAR *w)
{
    char   tmp[4096];
    int    n = WideCharToMultiByte(SessCP(s), 0, w, -1, tmp, sizeof(tmp), NULL, NULL);
    if (n <= 1) return;
    n--;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        char  *np;
        while (nc < b->len + n) nc *= 2;
        np = (char *)realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->len, tmp, n);
    b->len += n;
}

static ULONGLONG FileSize64(DWORD hi, DWORD lo) { return ((ULONGLONG)hi << 32) | lo; }

static void FmtUtc(const FILETIME *ft, WCHAR *out)
{
    SYSTEMTIME st;
    FileTimeToSystemTime(ft, &st);
    _snwprintf(out, 15, L"%04d%02d%02d%02d%02d%02d", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    out[14] = 0;
}

/* 유닉스 ls -l 형식 */
static void FmtListLine(const WIN32_FIND_DATAW *fd, WCHAR *out, int cch)
{
    static const WCHAR *mon[12] = { L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                    L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec" };
    SYSTEMTIME st;
    FILETIME   lft, nowFt;
    ULONGLONG  now, ft, diff;
    WCHAR      tbuf[8];
    BOOL       dir = (fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    BOOL       ro  = (fd->dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0;

    FileTimeToLocalFileTime(&fd->ftLastWriteTime, &lft);
    FileTimeToSystemTime(&lft, &st);
    GetSystemTimeAsFileTime(&nowFt);
    now  = FileSize64(nowFt.dwHighDateTime, nowFt.dwLowDateTime);
    ft   = FileSize64(fd->ftLastWriteTime.dwHighDateTime, fd->ftLastWriteTime.dwLowDateTime);
    diff = now > ft ? now - ft : ft - now;
    if (diff < 180ULL * 24 * 3600 * 10000000ULL)
        _snwprintf(tbuf, 8, L"%02d:%02d", st.wHour, st.wMinute);
    else
        _snwprintf(tbuf, 8, L"%5d", st.wYear);
    tbuf[7] = 0;
    if (st.wMonth < 1 || st.wMonth > 12) st.wMonth = 1;

    _snwprintf(out, cch, L"%s 1 ftp ftp %14llu %s %2d %s %s\r\n",
               dir ? L"drwxr-xr-x" : (ro ? L"-r--r--r--" : L"-rw-r--r--"),
               dir ? 0ULL : FileSize64(fd->nFileSizeHigh, fd->nFileSizeLow),
               mon[st.wMonth - 1], st.wDay, tbuf, fd->cFileName);
    out[cch - 1] = 0;
}

/* MLSD / MLST 사실(fact) 문자열 */
static void FmtFacts(DWORD attr, const FILETIME *mt, ULONGLONG size, DWORD perm,
                     const WCHAR *typeOverride, WCHAR *out, int cch)
{
    WCHAR mod[16], pf[16];
    int   k = 0;
    BOOL  dir = (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    FmtUtc(mt, mod);
    if (dir) {
        pf[k++] = L'e';
        if (perm & P_DLIST)   pf[k++] = L'l';
        if (perm & P_DCREATE) { pf[k++] = L'c'; pf[k++] = L'm'; }
        if (perm & P_DREMOVE) { pf[k++] = L'd'; pf[k++] = L'f'; }
        if (perm & P_DCREATE) pf[k++] = L'p';
    } else {
        if (perm & P_FREAD)   pf[k++] = L'r';
        if (perm & P_FWRITE)  pf[k++] = L'w';
        if (perm & P_FAPPEND) pf[k++] = L'a';
        if (perm & P_FDELETE) { pf[k++] = L'd'; pf[k++] = L'f'; }
    }
    pf[k] = 0;
    if (dir)
        _snwprintf(out, cch, L"type=%s;modify=%s;perm=%s;", typeOverride ? typeOverride : L"dir", mod, pf);
    else
        _snwprintf(out, cch, L"type=file;size=%llu;modify=%s;perm=%s;", size, mod, pf);
    out[cch - 1] = 0;
}

enum { LM_LIST, LM_NLST, LM_MLSD };

static BOOL SkipEntry(const SESSION *s, const WIN32_FIND_DATAW *fd)
{
    if (wcscmp(fd->cFileName, L".") == 0 || wcscmp(fd->cFileName, L"..") == 0) return TRUE;
    if (!s->showHidden && (fd->dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) return TRUE;
    return FALSE;
}

static void ListAppend(SESSION *s, DBUF *b, int mode, const WIN32_FIND_DATAW *fd, DWORD cperm)
{
    WCHAR line[VPATH_LEN + 128], facts[160];
    if (mode == LM_LIST) {
        FmtListLine(fd, line, VPATH_LEN + 128);
    } else if (mode == LM_NLST) {
        _snwprintf(line, VPATH_LEN + 128, L"%s\r\n", fd->cFileName);
    } else {
        FmtFacts(fd->dwFileAttributes, &fd->ftLastWriteTime,
                 FileSize64(fd->nFileSizeHigh, fd->nFileSizeLow), cperm, NULL, facts, 160);
        _snwprintf(line, VPATH_LEN + 128, L"%s %s\r\n", facts, fd->cFileName);
    }
    line[VPATH_LEN + 127] = 0;
    DbAppendW(s, b, line);
}

/* 논리 폴더 ldir 바로 아래에 보이는 가상 경로의 번호, name 이 주어지면 그 이름만 */
static int VpChildOf(const SESSION *s, const WCHAR *ldir, const WCHAR *name, int from)
{
    int k;
    for (k = from; k < s->nVp; k++) {
        WCHAR par[MAX_PATH];
        const WCHAR *bn = wcsrchr(s->vpLog[k], L'\\');
        if (!bn) continue;
        ParentOf(s->vpLog[k], par, MAX_PATH);
        if (_wcsicmp(par, ldir) != 0) continue;
        if (name && _wcsicmp(bn + 1, name) != 0) continue;
        return k;
    }
    return -1;
}

static void CmdList(SESSION *s, const WCHAR *argIn, int mode)
{
    WCHAR  arg[VPATH_LEN], v[VPATH_LEN], real[VPATH_LEN], search[VPATH_LEN + 4], permDir[VPATH_LEN];
    WCHAR  ldir[VPATH_LEN];
    WCHAR *p;
    WIN32_FIND_DATAW fd;
    HANDLE hf;
    DBUF   b = { 0 };
    DWORD  attr, perm;
    int    r, count = 0;
    BOOL   pattern = FALSE;

    /* "-la" 같은 옵션 제거 (LIST/NLST) */
    wcsncpy(arg, argIn ? argIn : L"", VPATH_LEN - 1);
    arg[VPATH_LEN - 1] = 0;
    if (mode != LM_MLSD) {
        p = arg;
        while (*p == L'-') {
            while (*p && *p != L' ') p++;
            while (*p == L' ') p++;
        }
        memmove(arg, p, (wcslen(p) + 1) * sizeof(WCHAR));
    }

    ldir[0] = 0;
    /* 마지막 구성요소에 와일드카드가 있으면 패턴 목록 */
    p = wcsrchr(arg, L'/');
    if (wcspbrk(p ? p + 1 : arg, L"*?")) {
        WCHAR pat[MAX_PATH];
        pattern = TRUE;
        wcsncpy(pat, p ? p + 1 : arg, MAX_PATH - 1);
        pat[MAX_PATH - 1] = 0;
        if (p) { *p = 0; if (!arg[0]) WCPY(arg, L"/"); }
        else arg[0] = 0;
        if (!Resolve(s, arg, v, real) || !IS_DIR(GetAttr(real))) {
            Reply(s, 550, L"No such directory.");
            return;
        }
        WCPY(permDir, real);
        _snwprintf(search, VPATH_LEN + 4, L"%s%s%s", real, real[wcslen(real) - 1] == L'\\' ? L"" : L"\\", pat);
    } else {
        ldir[0] = 0;
        if (!ResolveL(s, arg, v, real, ldir)) { Reply(s, 550, L"Invalid path."); return; }
        attr = GetAttr(real);
        if (attr == INVALID_FILE_ATTRIBUTES) { Reply(s, 550, L"No such file or directory."); return; }
        if (IS_DIR(attr)) {
            WCPY(permDir, real);
            _snwprintf(search, VPATH_LEN + 4, L"%s%s*", real, real[wcslen(real) - 1] == L'\\' ? L"" : L"\\");
        } else {
            if (mode == LM_MLSD) { Reply(s, 501, L"Not a directory."); return; }
            ldir[0] = 0;                                  /* 파일 하나: 가상 경로 추가 안 함 */
            ParentOf(real, permDir, VPATH_LEN);
            WCPY(search, real);
        }
    }
    search[VPATH_LEN + 3] = 0;

    perm = GetPerm(s, permDir);
    if (!(perm & P_DLIST)) { Reply(s, 550, L"Permission denied."); return; }

    hf = FindFirstFileW(search, &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do {
            WCHAR child[VPATH_LEN];
            DWORD cperm;
            if (SkipEntry(s, &fd)) continue;
            /* 권한 규칙이 하나도 적용되지 않는 항목(다른 사용자 폴더 등)은 목록에서 숨김 */
            _snwprintf(child, VPATH_LEN, L"%s%s%s", permDir, permDir[wcslen(permDir) - 1] == L'\\' ? L"" : L"\\", fd.cFileName);
            child[VPATH_LEN - 1] = 0;
            cperm = GetPerm(s, child);
            if (cperm == 0) continue;
            if (ldir[0] && VpChildOf(s, ldir, fd.cFileName, 0) >= 0) continue;   /* 같은 이름의 가상 경로가 우선 */
            ListAppend(s, &b, mode, &fd, cperm);
            count++;
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }

    /* 이 폴더 아래에 연결된 가상 경로 (다른 디스크의 폴더 등) */
    if (ldir[0] && !pattern) {
        int k = -1;
        while ((k = VpChildOf(s, ldir, NULL, k + 1)) >= 0) {
            WIN32_FILE_ATTRIBUTE_DATA ad;
            WIN32_FIND_DATAW vfd;
            DWORD cperm;
            if (!GetFileAttributesExW(s->vpPhys[k], GetFileExInfoStandard, &ad) ||
                !(ad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;      /* 대상 없음 (디스크 빠짐 등) */
            cperm = GetPerm(s, s->vpPhys[k]);
            if (cperm == 0) continue;
            ZeroMemory(&vfd, sizeof(vfd));
            vfd.dwFileAttributes = FILE_ATTRIBUTE_DIRECTORY;
            vfd.ftLastWriteTime = ad.ftLastWriteTime;
            if (!vfd.ftLastWriteTime.dwLowDateTime && !vfd.ftLastWriteTime.dwHighDateTime)
                GetSystemTimeAsFileTime(&vfd.ftLastWriteTime);                  /* 드라이브 루트 */
            wcsncpy(vfd.cFileName, wcsrchr(s->vpLog[k], L'\\') + 1, MAX_PATH - 1);
            ListAppend(s, &b, mode, &vfd, cperm);
            count++;
        }
    }

    Reply(s, 150, L"Opening ASCII mode data connection for directory list.");
    if (!OpenData(s)) {
        free(b.p);
        Reply(s, 425, L"Can't open data connection.");
        return;
    }
    XferBegin(s, L"(목록)", FALSE);
    r = XR_OK;
    if (b.len && !DataSend(s, b.p, (int)b.len)) r = XR_ERROR;
    if (r == XR_OK) DataEnd(s);
    free(b.p);
    {
        WCHAR msg[64];
        _snwprintf(msg, 64, L"Transfer complete. %d matches total", count);
        FinishXfer(s, r, msg);
    }
}

/* ================================================================== */
/*  명령 처리                                                          */
/* ================================================================== */
/* 로그인 시 실제 적용할 홈/규칙/제한 계산
   - 홈: 사용자 홈, 비어 있으면 그룹 홈. %USER% → 사용자 이름
   - 디렉터리 규칙: 사용자 규칙 뒤에 그룹 규칙 (최장 일치, 같은 길이면 사용자 우선)
   - IP 규칙: 사용자 규칙 뒤에 그룹 규칙 (먼저 일치하는 규칙 적용)
   - 제한: 사용자 값이 0 이면 그룹 값 */
static void BuildEffective(SESSION *s, const USERACCT *g, BOOL haveGroup, IPRULE *ip, int *nIp)
{
    USERACCT *u = &s->user;
    WCHAR tmp[MAX_PATH];
    int   i, n = 0, m = 0;

    s->groupName[0] = 0;
    if (haveGroup) WCPY(s->groupName, g->name);
    if (!u->home[0] && haveGroup) WCPY(u->home, g->home);
    ExpandUserVar(u->home, u->name, tmp, MAX_PATH);
    NormalizeDirPath(tmp);
    WCPY(u->home, tmp);

    for (i = 0; i < u->nDir && n < MAX_DIRS * 2; i++, n++) {
        s->effDir[n].perm = u->dir[i].perm;
        s->effAuto[n] = wcschr(u->dir[i].path, L'%') != NULL;
        ExpandUserVar(u->dir[i].path, u->name, s->effDir[n].path, MAX_PATH);
        NormalizeDirPath(s->effDir[n].path);
    }
    for (i = 0; i < u->nIp; i++) ip[m++] = u->ip[i];
    if (haveGroup) {
        for (i = 0; i < g->nDir && n < MAX_DIRS * 2; i++, n++) {
            s->effDir[n].perm = g->dir[i].perm;
            s->effAuto[n] = wcschr(g->dir[i].path, L'%') != NULL;
            ExpandUserVar(g->dir[i].path, u->name, s->effDir[n].path, MAX_PATH);
            NormalizeDirPath(s->effDir[n].path);
        }
        for (i = 0; i < g->nIp; i++) ip[m++] = g->ip[i];
        if (!u->maxSessions) u->maxSessions = g->maxSessions;
        if (!u->idleMin)     u->idleMin     = g->idleMin;
        if (!u->dlLimitKB)   u->dlLimitKB   = g->dlLimitKB;
        if (!u->ulLimitKB)   u->ulLimitKB   = g->ulLimitKB;
    }
    s->nEffDir = n;
    *nIp = m;
}

/* 로그인 메시지 파일 → "230-..." 여러 줄 (마지막 "230 ..." 은 호출한 쪽에서) */
static void SendSignon(SESSION *s, const WCHAR *ip)
{
    WCHAR  file[MAX_PATH], *text, *out, *o;
    const WCHAR *p, *e;
    size_t n;

    EnterCriticalSection(&g_cfgLock);
    WCPY(file, g_cfg.signonFile);
    LeaveCriticalSection(&g_cfgLock);
    if (!file[0]) return;
    text = Server_BuildSignon(file, s->user.name, ip);
    if (!text) { LogMsg(LOG_SYS, s->id, L"로그인 메시지 파일을 읽을 수 없습니다: %s", file); return; }
    n = 0;
    for (p = text; *p; p++) if (*p == L'\n') n++;
    out = (WCHAR *)malloc((wcslen(text) + (n + 2) * 8) * sizeof(WCHAR));
    if (out) {
        o = out;
        for (p = text; *p; p = *e ? e + 1 : e) {
            size_t len;
            e = wcschr(p, L'\n');
            if (!e) e = p + wcslen(p);
            len = (size_t)(e - p);
            if (len && p[len - 1] == L'\r') len--;
            if (!*e && !len) break;                     /* 끝의 빈 줄 */
            wmemcpy(o, L"230-", 4); o += 4;   /* 버퍼는 줄 수 × 8 여유로 할당 */
            wmemcpy(o, p, len); o += len;
            *o++ = L'\r'; *o++ = L'\n';
        }
        *o = 0;
        {   /* 로그인 직후는 대부분 클라이언트(FileZilla 등)가 아직 OPTS UTF8 전이라
               응답을 PC 기본 문자셋(한글 Windows = CP949)으로 읽음 → 합의 전이면 CP949 로 보냄 */
            BOOL saved = s->utf8;
            if (!s->utf8Neg) s->utf8 = FALSE;
            SendTextW(s, out, FALSE);
            s->utf8 = saved;
        }
        free(out);
    }
    free(text);
}

/* %HOME% (대소문자 무시) 치환 */
static void ExpandHomeVar(const WCHAR *in, const WCHAR *home, WCHAR *out, int cch)
{
    size_t vl = wcslen(HOME_VAR);
    int    o = 0;
    while (*in && o < cch - 1) {
        if (_wcsnicmp(in, HOME_VAR, vl) == 0) {
            const WCHAR *h = home;
            while (*h && o < cch - 1) out[o++] = *h++;
            in += vl;
        } else out[o++] = *in++;
    }
    out[o] = 0;
}

/* 로그인 시: 이 사용자 홈 안에 보이는 가상 경로만 골라 둠 */
static void BuildVPaths(SESSION *s)
{
    VPATHDEF *defs;
    int  n, i;
    size_t hl = wcslen(s->user.home);

    s->nVp = 0;
    defs = (VPATHDEF *)malloc(sizeof(VPATHDEF) * MAX_VPATHS);
    if (!defs) return;
    EnterCriticalSection(&g_cfgLock);
    n = g_cfg.nVPaths;
    memcpy(defs, g_cfg.vpaths, sizeof(VPATHDEF) * n);
    LeaveCriticalSection(&g_cfgLock);

    for (i = 0; i < n && s->nVp < MAX_VPATHS; i++) {
        WCHAR t1[MAX_PATH], t2[MAX_PATH], loc[MAX_PATH + NAME_LEN + 2];
        WCHAR *lg = s->vpLog[s->nVp], *ph = s->vpPhys[s->nVp];
        DWORD r;
        ExpandHomeVar(defs[i].map, s->user.home, t1, MAX_PATH);
        ExpandUserVar(t1, s->user.name, t2, MAX_PATH);
        NormalizeDirPath(t2);
        _snwprintf(loc, MAX_PATH + NAME_LEN + 2, L"%s%s%s", t2, (t2[0] && t2[wcslen(t2) - 1] == L'\\') ? L"" : L"\\", defs[i].name);
        loc[MAX_PATH + NAME_LEN + 1] = 0;
        r = GetFullPathNameW(loc, MAX_PATH, lg, NULL);
        if (r == 0 || r >= MAX_PATH) continue;
        NormalizeDirPath(lg);
        /* 홈 안쪽(홈 자체는 제외)이어야 보임 */
        if (_wcsnicmp(lg, s->user.home, hl) != 0 || wcslen(lg) <= hl) continue;
        if (lg[hl] != L'\\' && s->user.home[hl - 1] != L'\\') continue;
        ExpandUserVar(defs[i].phys, s->user.name, t1, MAX_PATH);
        r = GetFullPathNameW(t1, MAX_PATH, ph, NULL);
        if (r == 0 || r >= MAX_PATH) continue;
        NormalizeDirPath(ph);
        if (!DirExists(ph)) LogMsg(LOG_ERR, s->id, L"가상 경로 대상 폴더가 없습니다: %s", ph);
        s->nVp++;
    }
    free(defs);
}

static void CmdPass(SESSION *s, const WCHAR *pw, BOOL *quit)
{
    int   idx, cnt, gi, nEffIp = 0;
    IPRULE effIp[MAX_IPRULES * 2];
    USERACCT *grp;
    WCHAR ip[32];
    const WCHAR *reason = NULL;
    DWORD peerIp = s->peer.sin_addr.s_addr;

    if (!s->userName[0]) { Reply(s, 503, L"Login with USER first."); return; }
    if (s->loggedIn)     { Reply(s, 230, L"Already logged in."); return; }
    FormatIp(peerIp, ip, 32);
    grp = (USERACCT *)malloc(sizeof(USERACCT));
    if (!grp) { Reply(s, 421, L"Out of memory."); *quit = TRUE; return; }

    EnterCriticalSection(&g_cfgLock);
    idx = Config_FindUser(s->userName);
    gi = -1;
    if (idx >= 0) {
        s->user = g_cfg.users[idx];
        gi = Config_FindGroup(s->user.group);
        if (gi >= 0) *grp = g_cfg.groups[gi];
    }
    LeaveCriticalSection(&g_cfgLock);
    if (gi < 0) ZeroMemory(grp, sizeof(*grp));
    if (idx >= 0) BuildEffective(s, grp, gi >= 0, effIp, &nEffIp);

    if (idx < 0)                                         reason = L"없는 사용자";
    else if (s->user.disabled)                           reason = L"비활성화된 계정";
    else if (!s->user.home[0])                           reason = L"홈 디렉터리 미설정";
    else if (!IpRulesAllow(effIp, nEffIp, peerIp))       reason = L"IP 접근 규칙에 의해 거부";
    else if (!Config_CheckPassword(&s->user, pw))        reason = L"비밀번호 불일치";

    free(grp);
    if (reason) {
        LogMsg(LOG_SEC, s->id, L"로그인 실패: 사용자 '%s' (%s) - %s", s->userName, ip, reason);
        Hammer_Fail(peerIp, s->id);
        Sleep(1000);                                       /* 무차별 대입 지연 */
        Reply(s, 530, L"Not logged in, user name or password incorrect.");
        SecureZeroMemory(&s->user, sizeof(s->user));
        s->nEffDir = 0;
        if (++s->loginFails >= 3 || Hammer_IsBanned(peerIp)) *quit = TRUE;
        return;
    }

    if (s->user.maxSessions > 0) {
        cnt = Server_CountUserSessions(s->user.name, s);
        if (cnt >= s->user.maxSessions) {
            LogMsg(LOG_SEC, s->id, L"사용자 '%s' 동시 접속 수 초과 (%d)", s->user.name, s->user.maxSessions);
            Reply(s, 421, L"Too many connections for this user.");
            *quit = TRUE;
            return;
        }
    }
    if (!DirExists(s->user.home)) {                       /* 첫 접속: 홈 자동 생성 */
        if (!EnsureDir(s->user.home)) {
            LogMsg(LOG_ERR, s->id, L"홈 디렉터리를 만들 수 없습니다: %s", s->user.home);
            Reply(s, 530, L"Home directory unavailable.");
            return;
        }
        LogMsg(LOG_SYS, s->id, L"홈 디렉터리를 만들었습니다: %s", s->user.home);
    }
    {   /* %USER% 가 든 규칙 폴더(예: home\%USER%)도 없으면 만듦 - 홈 안쪽만 */
        int k;
        size_t hl = wcslen(s->user.home);
        for (k = 0; k < s->nEffDir; k++) {
            const WCHAR *d = s->effDir[k].path;
            if (!s->effAuto[k] || !s->effDir[k].perm || DirExists(d)) continue;
            if (_wcsnicmp(d, s->user.home, hl) != 0 || (d[hl] != L'\\' && d[hl] != 0 && s->user.home[hl - 1] != L'\\')) continue;
            if (EnsureDir(d)) LogMsg(LOG_SYS, s->id, L"개인 폴더를 만들었습니다: %s", d);
        }
    }

    BuildVPaths(s);

    EnterCriticalSection(&g_sessLock);
    WCPY(s->userName, s->user.name);
    s->loggedIn = TRUE;
    LeaveCriticalSection(&g_sessLock);
    WCPY(s->cwd, L"/");
    Hammer_Ok(peerIp);
    Server_NoteLogin();
    if (s->groupName[0]) LogMsg(LOG_SYS, s->id, L"사용자 '%s' 로그인 (%s, 그룹 %s)", s->user.name, ip, s->groupName);
    else                 LogMsg(LOG_SYS, s->id, L"사용자 '%s' 로그인 (%s)", s->user.name, ip);
    SendSignon(s, ip);
    Reply(s, 230, L"User logged in, proceed.");
}

static void CmdRetr(SESSION *s, const WCHAR *arg)
{
    WCHAR    v[VPATH_LEN], real[VPATH_LEN];
    HANDLE   h;
    LARGE_INTEGER sz, off;
    LONGLONG rest = s->restOffset;
    DWORD    t0;
    int      r;

    s->restOffset = 0;
    if (!arg[0] || !Resolve(s, arg, v, real)) { Reply(s, 550, L"Invalid path."); return; }
    if (!IS_FILE(GetAttr(real)))              { Reply(s, 550, L"%s: No such file.", BaseName(v)); return; }
    if (!(GetPerm(s, real) & P_FREAD))        { Reply(s, 550, L"Permission denied."); return; }

    h = CreateFileW(real, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                    FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) { Reply(s, 550, L"Cannot open file (in use?)."); return; }
    GetFileSizeEx(h, &sz);
    if (rest > sz.QuadPart) { CloseHandle(h); Reply(s, 554, L"Restart offset beyond end of file."); return; }
    if (rest > 0) {
        off.QuadPart = rest;
        SetFilePointerEx(h, off, NULL, FILE_BEGIN);
    }

    Reply(s, 150, L"Opening BINARY mode data connection for %s (%lld bytes).", BaseName(v), sz.QuadPart - rest);
    if (!OpenData(s)) {
        CloseHandle(h);
        Reply(s, 425, L"Can't open data connection.");
        return;
    }
    XferBegin(s, BaseName(v), FALSE);
    t0 = GetTickCount();
    r = SendFileData(s, h);
    CloseHandle(h);
    LogXfer(s, FALSE, r, v, s->xferBytes, t0);
    FinishXfer(s, r, L"Transfer complete.");
}

static void CmdStor(SESSION *s, const WCHAR *arg, BOOL append)
{
    WCHAR    v[VPATH_LEN], real[VPATH_LEN];
    HANDLE   h;
    LONGLONG rest = s->restOffset;
    DWORD    attr, perm, need, t0;
    BOOL     exists;
    LARGE_INTEGER off;
    int      r;

    s->restOffset = 0;
    if (!arg[0] || !Resolve(s, arg, v, real) || wcscmp(v, L"/") == 0) { Reply(s, 553, L"Invalid file name."); return; }
    attr = GetAttr(real);
    if (IS_DIR(attr)) { Reply(s, 553, L"A directory with that name exists."); return; }
    exists = (attr != INVALID_FILE_ATTRIBUTES);
    perm = GetPerm(s, real);

    if (append || rest > 0) need = exists ? P_FAPPEND : P_FWRITE;
    else                    need = exists ? (P_FWRITE | P_FDELETE) : P_FWRITE;   /* 덮어쓰기는 삭제 권한 필요 */
    if ((perm & need) != need) { Reply(s, 550, L"Permission denied."); return; }

    h = CreateFileW(real, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                    (append || rest > 0) ? OPEN_ALWAYS : CREATE_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (h == INVALID_HANDLE_VALUE) { Reply(s, 550, L"Cannot create file (in use?)."); return; }
    if (append) {
        off.QuadPart = 0;
        SetFilePointerEx(h, off, NULL, FILE_END);
    } else if (rest > 0) {
        off.QuadPart = rest;
        SetFilePointerEx(h, off, NULL, FILE_BEGIN);
        SetEndOfFile(h);
    }

    Reply(s, 150, L"Opening BINARY mode data connection for %s.", BaseName(v));
    if (!OpenData(s)) {
        CloseHandle(h);
        Reply(s, 425, L"Can't open data connection.");
        return;
    }
    XferBegin(s, BaseName(v), TRUE);
    t0 = GetTickCount();
    r = RecvFileData(s, h);
    CloseHandle(h);
    LogXfer(s, TRUE, r, v, s->xferBytes, t0);
    FinishXfer(s, r, L"Transfer complete.");
}

static BOOL ParseTime14(const WCHAR *t, FILETIME *ft)
{
    SYSTEMTIME st;
    int y, mo, d, h, mi, se;
    int i;
    for (i = 0; i < 14; i++) if (t[i] < L'0' || t[i] > L'9') return FALSE;
    if (swscanf(t, L"%4d%2d%2d%2d%2d%2d", &y, &mo, &d, &h, &mi, &se) != 6) return FALSE;
    ZeroMemory(&st, sizeof(st));
    st.wYear = (WORD)y; st.wMonth = (WORD)mo; st.wDay = (WORD)d;
    st.wHour = (WORD)h; st.wMinute = (WORD)mi; st.wSecond = (WORD)se;
    return SystemTimeToFileTime(&st, ft);
}

static void CmdSetTime(SESSION *s, const WCHAR *arg, int code)
{
    WCHAR    v[VPATH_LEN], real[VPATH_LEN], mod[16];
    FILETIME ft;
    HANDLE   h;
    const WCHAR *path;

    if (wcslen(arg) < 16 || arg[14] != L' ' || !ParseTime14(arg, &ft)) { Reply(s, 501, L"Syntax error."); return; }
    path = arg + 15;
    if (!Resolve(s, path, v, real) || GetAttr(real) == INVALID_FILE_ATTRIBUTES) { Reply(s, 550, L"No such file."); return; }
    if (!(GetPerm(s, real) & P_FWRITE)) { Reply(s, 550, L"Permission denied."); return; }
    h = CreateFileW(real, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE || !SetFileTime(h, NULL, NULL, &ft)) {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        Reply(s, 550, L"Could not set file time.");
        return;
    }
    CloseHandle(h);
    FmtUtc(&ft, mod);
    if (code == 213) Reply(s, 213, L"Modify=%s; %s", mod, path);
    else             Reply(s, 253, L"Date/time changed okay.");
}

/* 인자 바이트 → WCHAR (UTF-8 이 깨져 있으면 CP949 로 재시도) */
/* 인자 변환. 버퍼보다 길면 FALSE (빈 인자로 바뀌어 현재 폴더에 명령이 적용되는 것 방지) */
static BOOL ArgToWide(SESSION *s, const char *in, WCHAR *out, int cch)
{
    int n;
    out[0] = 0;
    if (!*in) return TRUE;
    if (s->utf8) {
        n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, NULL, 0);
        if (n > 0) {
            if (n > cch) return FALSE;
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, in, -1, out, cch);
            out[cch - 1] = 0;
            return TRUE;
        }
    }
    n = MultiByteToWideChar(CP_ACP, 0, in, -1, NULL, 0);
    if (n <= 0 || n > cch) { out[0] = 0; return FALSE; }
    MultiByteToWideChar(CP_ACP, 0, in, -1, out, cch);
    out[cch - 1] = 0;
    return TRUE;
}

static const char *FEAT_HEAD = "211-Features:\r\n";
static const char *FEAT_TLS  = " AUTH TLS\r\n PBSZ\r\n PROT\r\n";
static const char *FEAT_TEXT =
    " UTF8\r\n"
    " MLST type*;size*;modify*;perm*;\r\n"
    " MLSD\r\n"
    " SIZE\r\n"
    " MDTM\r\n"
    " MFMT\r\n"
    " REST STREAM\r\n"
    " EPSV\r\n"
    " EPRT\r\n"
    " PASV\r\n"
    " TVFS\r\n"
    "211 End\r\n";

static const char *HELP_TEXT =
    "214-The following commands are recognized:\r\n"
    " USER PASS QUIT SYST FEAT OPTS TYPE MODE STRU NOOP HELP STAT ALLO CLNT\r\n"
    " PWD  CWD  CDUP MKD  RMD  DELE RNFR RNTO SIZE MDTM MFMT REST ABOR\r\n"
    " AUTH PBSZ PROT\r\n"
    " PASV EPSV PORT EPRT LIST NLST MLSD MLST RETR STOR APPE\r\n"
    " XPWD XCWD XCUP XMKD XRMD\r\n"
    "214 Help OK.\r\n";

/* 명령 처리. FALSE 를 반환하면 세션 종료 */
static BOOL HandleCommand(SESSION *s, const char *line)
{
    char   cmd[16];
    const char *a;
    WCHAR  arg[VPATH_LEN], v[VPATH_LEN], real[VPATH_LEN], q[VPATH_LEN * 2];
    int    i;
    BOOL   quit = FALSE;
    DWORD  attr, perm;

#define IS(x) (strcmp(cmd, x) == 0)

    for (i = 0; line[i] && line[i] != ' ' && i < 15; i++)
        cmd[i] = (char)((line[i] >= 'a' && line[i] <= 'z') ? line[i] - 32 : line[i]);
    cmd[i] = 0;
    a = line + i;
    while (*a && *a != ' ') a++;            /* 15자 넘는 이상한 명령 */
    if (*a == ' ') a++;
    if (!ArgToWide(s, a, arg, VPATH_LEN)) {
        LogMsg(LOG_SEC, s->id, L"너무 긴 인자를 거부했습니다 (%S)", cmd);
        Reply(s, 501, L"Argument too long.");
        return TRUE;
    }

    /* 로그 & 상태 */
    {
        WCHAR shown[300];
        if (IS("PASS")) WCPY(shown, L"PASS ********");
        else {
            WCHAR cw[16];
            MultiByteToWideChar(CP_ACP, 0, cmd, -1, cw, 16);
            if (arg[0]) _snwprintf(shown, 299, L"%s %s", cw, arg);
            else        _snwprintf(shown, 299, L"%s", cw);
            shown[299] = 0;
        }
        LogMsg(LOG_CMD, s->id, L"%s", shown);
        EnterCriticalSection(&g_sessLock);
        wcsncpy(s->lastCmd, shown, 127);
        s->lastCmd[127] = 0;
        LeaveCriticalSection(&g_sessLock);
    }

    /* --- 로그인 없이 가능한 명령 --- */
    if (IS("USER")) {
        if (s->loggedIn) { Reply(s, 530, L"Already logged in; reconnect to change user."); return TRUE; }
        if (s->tlsRequired && !s->ctlTls.active) {
            LogMsg(LOG_SEC, s->id, L"암호화 없이 로그인 시도 - 거부 (FTPS 필수)");
            Reply(s, 530, L"This server requires an encrypted connection (AUTH TLS).");
            return TRUE;
        }
        TrimW(arg);
        wcsncpy(s->userName, arg, NAME_LEN - 1);
        s->userName[NAME_LEN - 1] = 0;
        Reply(s, 331, L"User name okay, need password.");
        return TRUE;
    }
    if (IS("PASS")) {
        CmdPass(s, arg, &quit);
        SecureZeroMemory(arg, sizeof(arg));
        return !quit;
    }
    if (IS("QUIT")) { Reply(s, 221, L"Goodbye!"); return FALSE; }
    if (IS("SYST")) { Reply(s, 215, L"UNIX Type: L8"); return TRUE; }
    if (IS("FEAT")) {
        CtrlSend(s, FEAT_HEAD, (int)strlen(FEAT_HEAD));
        if (s->tlsEnabled) CtrlSend(s, FEAT_TLS, (int)strlen(FEAT_TLS));
        CtrlSend(s, FEAT_TEXT, (int)strlen(FEAT_TEXT));
        LogMsg(LOG_REPLY, s->id, L"211 Features");
        return TRUE;
    }
    if (IS("HELP")) { CtrlSend(s, HELP_TEXT, (int)strlen(HELP_TEXT)); LogMsg(LOG_REPLY, s->id, L"214 Help"); return TRUE; }
    if (IS("NOOP")) { Reply(s, 200, L"NOOP command successful."); return TRUE; }
    if (IS("CLNT")) { Reply(s, 200, L"Noted."); return TRUE; }
    if (IS("OPTS")) {
        if (_wcsicmp(arg, L"UTF8 ON") == 0 || _wcsicmp(arg, L"UTF8") == 0) { s->utf8 = TRUE;  s->utf8Neg = TRUE; Reply(s, 200, L"UTF8 set to on"); }
        else if (_wcsicmp(arg, L"UTF8 OFF") == 0)                          { s->utf8 = FALSE; s->utf8Neg = TRUE; Reply(s, 200, L"UTF8 set to off"); }
        else if (_wcsnicmp(arg, L"MLST", 4) == 0)                          Reply(s, 200, L"MLST OPTS type;size;modify;perm;");
        else                                                               Reply(s, 501, L"Option not understood.");
        return TRUE;
    }
    if (IS("AUTH")) {
        WCHAR info[64];
        if (!s->tlsEnabled)       { Reply(s, 502, L"TLS/SSL not available."); return TRUE; }
        if (s->ctlTls.active)     { Reply(s, 503, L"Already using TLS."); return TRUE; }
        if (_wcsicmp(arg, L"TLS") != 0 && _wcsicmp(arg, L"TLS-C") != 0 &&
            _wcsicmp(arg, L"SSL") != 0 && _wcsicmp(arg, L"TLS-P") != 0) {
            Reply(s, 504, L"Unsupported AUTH type.");
            return TRUE;
        }
        Reply(s, 234, L"AUTH %s successful.", arg);
        /* 234 응답 뒤에 이미 도착한 ClientHello 는 rbuf 에 있을 수 있음 */
        if (!Tls_Accept(s->ctrl, &s->ctlTls, s->rbuf, s->rlen, 30000, &s->kick)) {
            LogMsg(LOG_SEC, s->id, L"제어 연결 TLS 핸드셰이크 실패 - 연결을 끊습니다.");
            s->rlen = 0;
            return FALSE;
        }
        s->rlen = 0;
        /* RFC 4217: 보안 연결 후 로그인 상태 초기화 */
        s->loggedIn = FALSE;
        s->userName[0] = 0;
        s->protP = (_wcsicmp(arg, L"SSL") == 0 || _wcsicmp(arg, L"TLS-P") == 0);
        Tls_ConnInfo(&s->ctlTls, info, 64);
        LogMsg(LOG_SEC, s->id, L"제어 연결 암호화됨 (%s)", info);
        return TRUE;
    }
    if (IS("PBSZ")) {
        if (!s->ctlTls.active) { Reply(s, 503, L"PBSZ requires AUTH first."); return TRUE; }
        Reply(s, 200, L"PBSZ=0");
        return TRUE;
    }
    if (IS("PROT")) {
        WCHAR c = (WCHAR)towupper(arg[0]);
        if (!s->ctlTls.active) { Reply(s, 503, L"PROT requires AUTH first."); return TRUE; }
        if (c == L'P')      { s->protP = TRUE;  Reply(s, 200, L"Protection level set to P"); }
        else if (c == L'C') {
            if (s->tlsRequired) Reply(s, 534, L"Clear data connections are not allowed.");
            else { s->protP = FALSE; Reply(s, 200, L"Protection level set to C"); }
        }
        else if (c == L'S' || c == L'E') Reply(s, 536, L"Protection level not supported.");
        else Reply(s, 504, L"Unknown protection level.");
        return TRUE;
    }
    if (IS("CCC"))  { Reply(s, 534, L"Clearing the control channel is not allowed."); return TRUE; }
    if (IS("ADAT")) { Reply(s, 502, L"Command not implemented."); return TRUE; }

    if (!s->loggedIn) { Reply(s, 530, L"Please login with USER and PASS."); return TRUE; }

    /* --- 로그인 후 명령 --- */
    if (s->tlsRequired && !s->protP &&
        (IS("LIST") || IS("NLST") || IS("MLSD") || IS("RETR") || IS("STOR") || IS("APPE"))) {
        Reply(s, 521, L"Data connections must be encrypted (PROT P).");
        return TRUE;
    }
    if (IS("PWD") || IS("XPWD")) {
        QuotePath(s->cwd, q, VPATH_LEN * 2);
        Reply(s, 257, L"\"%s\" is current directory.", q);
    }
    else if (IS("CWD") || IS("XCWD") || IS("CDUP") || IS("XCUP")) {
        const WCHAR *target = (IS("CDUP") || IS("XCUP")) ? L".." : arg;
        if (!target[0]) target = L"/";
        if (!Resolve(s, target, v, real) || !IS_DIR(GetAttr(real))) {
            Reply(s, 550, L"%s: No such directory.", target);
        } else if (GetPerm(s, real) == 0) {
            Reply(s, 550, L"Permission denied.");
        } else {
            WCPY(s->cwd, v);
            QuotePath(v, q, VPATH_LEN * 2);
            Reply(s, 250, L"Directory changed to \"%s\".", q);
        }
    }
    else if (IS("TYPE")) {
        WCHAR t = (WCHAR)towupper(arg[0]);
        if (t == L'A' || t == L'I' || t == L'L') Reply(s, 200, L"Type set to %c.", t == L'L' ? L'I' : t);
        else Reply(s, 504, L"Type not supported.");
    }
    else if (IS("MODE")) {
        if (towupper(arg[0]) == L'S') Reply(s, 200, L"Mode S ok.");
        else Reply(s, 504, L"Only stream mode supported.");
    }
    else if (IS("STRU")) {
        if (towupper(arg[0]) == L'F') Reply(s, 200, L"Structure F ok.");
        else Reply(s, 504, L"Only file structure supported.");
    }
    else if (IS("ALLO")) { Reply(s, 202, L"ALLO command ignored."); }
    else if (IS("REST")) {
        LONGLONG off = _wcstoi64(arg, NULL, 10);
        if (off < 0) Reply(s, 501, L"Invalid offset.");
        else { s->restOffset = off; Reply(s, 350, L"Restarting at %lld. Send STORE or RETRIEVE.", off); }
    }
    else if (IS("PASV")) {
        USHORT port;
        DWORD  ip;
        const unsigned char *b;
        if (!DoPasv(s, &port)) { Reply(s, 425, L"Can't open passive connection."); return TRUE; }
        ip = s->pasvIpNet ? s->pasvIpNet : s->local.sin_addr.s_addr;
        b = (const unsigned char *)&ip;
        Reply(s, 227, L"Entering Passive Mode (%u,%u,%u,%u,%u,%u)", b[0], b[1], b[2], b[3], port >> 8, port & 0xFF);
    }
    else if (IS("EPSV")) {
        USHORT port;
        if (_wcsicmp(arg, L"ALL") == 0) { Reply(s, 200, L"EPSV ALL ok."); return TRUE; }
        if (arg[0] && wcscmp(arg, L"1") != 0) { Reply(s, 522, L"Network protocol not supported, use (1)"); return TRUE; }
        if (!DoPasv(s, &port)) { Reply(s, 425, L"Can't open passive connection."); return TRUE; }
        Reply(s, 229, L"Entering Extended Passive Mode (|||%u|)", port);
    }
    else if (IS("PORT") || IS("EPRT")) {
        unsigned h1, h2, h3, h4, p1 = 0, p2 = 0, port = 0;
        BOOL ok = FALSE;
        struct sockaddr_in pa;
        ZeroMemory(&pa, sizeof(pa));
        pa.sin_family = AF_INET;
        if (IS("PORT")) {
            if (swscanf(arg, L"%u,%u,%u,%u,%u,%u", &h1, &h2, &h3, &h4, &p1, &p2) == 6 &&
                h1 < 256 && h2 < 256 && h3 < 256 && h4 < 256 && p1 < 256 && p2 < 256) {
                unsigned char *bb = (unsigned char *)&pa.sin_addr.s_addr;
                bb[0] = (unsigned char)h1; bb[1] = (unsigned char)h2; bb[2] = (unsigned char)h3; bb[3] = (unsigned char)h4;
                port = p1 * 256 + p2;
                ok = TRUE;
            }
        } else {
            /* EPRT |1|132.235.1.2|6275| */
            WCHAR d = arg[0], ipb[64], *f1, *f2, *f3;
            if (d && (f1 = wcschr(arg + 1, d)) && (f2 = wcschr(f1 + 1, d)) && (f3 = wcschr(f2 + 1, d))) {
                if (f1 - arg == 2 && arg[1] == L'1' && f2 - f1 - 1 < 64) {
                    wcsncpy(ipb, f1 + 1, f2 - f1 - 1);
                    ipb[f2 - f1 - 1] = 0;
                    port = (unsigned)_wtoi(f2 + 1);
                    ok = InetPtonW(AF_INET, ipb, &pa.sin_addr) == 1;
                } else {
                    Reply(s, 522, L"Network protocol not supported, use (1)");
                    return TRUE;
                }
            }
        }
        if (!ok || port == 0 || port > 65535) { Reply(s, 501, L"Syntax error in parameters."); return TRUE; }
        if (pa.sin_addr.s_addr != s->peer.sin_addr.s_addr || port < 1024) {
            LogMsg(LOG_SEC, s->id, L"허용되지 않는 PORT 주소 요청을 거부했습니다.");
            Reply(s, 504, L"Command not allowed with that address.");
            return TRUE;
        }
        pa.sin_port = htons((u_short)port);
        ClosePasv(s);
        s->portAddr = pa;
        s->havePort = TRUE;
        Reply(s, 200, L"%s command successful.", IS("PORT") ? L"PORT" : L"EPRT");
    }
    else if (IS("LIST")) CmdList(s, arg, LM_LIST);
    else if (IS("NLST")) CmdList(s, arg, LM_NLST);
    else if (IS("MLSD")) CmdList(s, arg, LM_MLSD);
    else if (IS("MLST")) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        WCHAR facts[160], text[VPATH_LEN * 2 + 256];
        if (!Resolve(s, arg, v, real) || !GetFileAttributesExW(real, GetFileExInfoStandard, &fa)) {
            Reply(s, 550, L"No such file or directory.");
            return TRUE;
        }
        perm = GetPerm(s, real);
        FmtFacts(fa.dwFileAttributes, &fa.ftLastWriteTime, FileSize64(fa.nFileSizeHigh, fa.nFileSizeLow),
                 perm, wcscmp(v, s->cwd) == 0 ? L"cdir" : NULL, facts, 160);
        _snwprintf(text, VPATH_LEN * 2 + 256, L"250-Listing %s\r\n %s %s\r\n250 End\r\n", v, facts, v);
        text[VPATH_LEN * 2 + 255] = 0;
        SendTextW(s, text, TRUE);
    }
    else if (IS("RETR")) CmdRetr(s, arg);
    else if (IS("STOR")) CmdStor(s, arg, FALSE);
    else if (IS("APPE")) CmdStor(s, arg, TRUE);
    else if (IS("SIZE")) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!Resolve(s, arg, v, real) || !GetFileAttributesExW(real, GetFileExInfoStandard, &fa) ||
            (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            Reply(s, 550, L"%s: No such file.", arg);
        else
            Reply(s, 213, L"%llu", FileSize64(fa.nFileSizeHigh, fa.nFileSizeLow));
    }
    else if (IS("MDTM")) {
        WIN32_FILE_ATTRIBUTE_DATA fa;
        WCHAR mod[16];
        if (wcslen(arg) > 15 && arg[14] == L' ' && iswdigit(arg[0]) && iswdigit(arg[13])) {
            CmdSetTime(s, arg, 253);           /* 일부 클라이언트의 MDTM 시간 설정 형식 */
        } else if (!Resolve(s, arg, v, real) || !GetFileAttributesExW(real, GetFileExInfoStandard, &fa)) {
            Reply(s, 550, L"%s: No such file.", arg);
        } else {
            FmtUtc(&fa.ftLastWriteTime, mod);
            Reply(s, 213, L"%s", mod);
        }
    }
    else if (IS("MFMT")) CmdSetTime(s, arg, 213);
    else if (IS("DELE")) {
        if (!Resolve(s, arg, v, real) || !IS_FILE(GetAttr(real))) Reply(s, 550, L"%s: No such file.", arg);
        else if (!(GetPerm(s, real) & P_FDELETE) || IsVpTarget(s, real)) Reply(s, 550, L"Permission denied.");
        else if (!DeleteFileW(real))                              Reply(s, 550, L"Cannot delete file (in use?).");
        else { LogMsg(LOG_XFER, s->id, L"파일 삭제: %s", v); Reply(s, 250, L"DELE command successful."); }
    }
    else if (IS("MKD") || IS("XMKD")) {
        if (!arg[0] || !Resolve(s, arg, v, real) || wcscmp(v, L"/") == 0) Reply(s, 550, L"Invalid directory name.");
        else if (GetAttr(real) != INVALID_FILE_ATTRIBUTES)               Reply(s, 550, L"%s: Directory already exists.", arg);
        else if (!(GetPerm(s, real) & P_DCREATE))                         Reply(s, 550, L"Permission denied.");
        else if (!CreateDirectoryW(real, NULL))                           Reply(s, 550, L"Cannot create directory.");
        else {
            QuotePath(v, q, VPATH_LEN * 2);
            LogMsg(LOG_XFER, s->id, L"디렉터리 생성: %s", v);
            Reply(s, 257, L"\"%s\" directory created.", q);
        }
    }
    else if (IS("RMD") || IS("XRMD")) {
        if (!Resolve(s, arg, v, real) || wcscmp(v, L"/") == 0 || !IS_DIR(GetAttr(real))) Reply(s, 550, L"%s: No such directory.", arg);
        else if (IsVpTarget(s, real))             Reply(s, 550, L"Cannot remove a virtual directory.");
        else if (!(GetPerm(s, real) & P_DREMOVE)) Reply(s, 550, L"Permission denied.");
        else if (!RemoveDirectoryW(real))         Reply(s, 550, L"Cannot remove directory (not empty?).");
        else { LogMsg(LOG_XFER, s->id, L"디렉터리 제거: %s", v); Reply(s, 250, L"RMD command successful."); }
    }
    else if (IS("RNFR")) {
        s->haveRnfr = FALSE;
        if (!Resolve(s, arg, v, real) || wcscmp(v, L"/") == 0 || (attr = GetAttr(real)) == INVALID_FILE_ATTRIBUTES) {
            Reply(s, 550, L"%s: No such file or directory.", arg);
        } else {
            perm = GetPerm(s, real);
            if (IsVpTarget(s, real)) Reply(s, 550, L"Cannot rename a virtual directory.");
            else if (!(perm & (IS_DIR(attr) ? P_DREMOVE : P_FDELETE))) Reply(s, 550, L"Permission denied.");
            else {
                WCPY(s->rnfr, real);
                s->rnfrIsDir = IS_DIR(attr);
                s->haveRnfr = TRUE;
                Reply(s, 350, L"File or directory exists, ready for destination name.");
            }
        }
    }
    else if (IS("RNTO")) {
        if (!s->haveRnfr) { Reply(s, 503, L"Bad sequence of commands."); return TRUE; }
        s->haveRnfr = FALSE;
        if (!Resolve(s, arg, v, real) || wcscmp(v, L"/") == 0) Reply(s, 553, L"Invalid name.");
        else if (GetAttr(real) != INVALID_FILE_ATTRIBUTES && _wcsicmp(real, s->rnfr) != 0) Reply(s, 553, L"Destination already exists.");
        else if (!(GetPerm(s, real) & (s->rnfrIsDir ? P_DCREATE : P_FWRITE))) Reply(s, 550, L"Permission denied.");
        else if (!MoveFileExW(s->rnfr, real, s->rnfrIsDir ? 0 : MOVEFILE_COPY_ALLOWED)) Reply(s, 553, L"Rename failed.");   /* 파일은 다른 디스크로도 이동 */
        else { LogMsg(LOG_XFER, s->id, L"이름 변경: %s → %s", BaseName(s->rnfr), v); Reply(s, 250, L"RNTO command successful."); }
    }
    else if (IS("ABOR")) {
        ClosePasv(s);
        CloseData(s);
        Reply(s, 226, L"ABOR command successful.");
    }
    else if (IS("STAT")) {
        if (arg[0]) { Reply(s, 502, L"STAT with argument not supported."); }
        else {
            WCHAR ip[32], text[512];
            FormatIp(s->peer.sin_addr.s_addr, ip, 32);
            _snwprintf(text, 511, L"211-FTP server status:\r\n Connected to %s\r\n Logged in as %s\r\n TYPE: BINARY, STRUcture: File, MODE: Stream\r\n211 End of status\r\n", ip, s->userName);
            text[511] = 0;
            SendTextW(s, text, TRUE);
        }
    }
    else if (IS("SITE")) Reply(s, 502, L"SITE commands not supported.");
    else if (IS("STOU") || IS("SMNT") || IS("REIN")) Reply(s, 502, L"Command not implemented.");
    else Reply(s, 500, L"'%S': command not understood.", cmd);

#undef IS
    return TRUE;
}

/* ================================================================== */
/*  세션 스레드                                                        */
/* ================================================================== */
unsigned __stdcall Session_Thread(void *arg)
{
    SESSION *s = (SESSION *)arg;
    char  line[4096];
    WCHAR ip[32], lip[32], welcome[256], pasvText[128];
    int   one = 1, r;

    setsockopt(s->ctrl, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof(one));

    EnterCriticalSection(&g_cfgLock);
    s->utf8          = g_cfg.utf8;
    s->utf8Neg       = FALSE;
    s->pasvMin       = g_cfg.pasvMin;
    s->pasvMax       = g_cfg.pasvMax;
    s->showHidden    = g_cfg.showHidden;
    s->serverIdleMin = g_cfg.idleMin;
    s->tlsEnabled    = g_cfg.tlsEnable;
    s->tlsRequired   = g_cfg.tlsEnable && g_cfg.tlsRequire;
    WCPY(welcome, g_cfg.welcome);
    WCPY(pasvText, g_cfg.pasvIp);
    LeaveCriticalSection(&g_cfgLock);

    /* 외부(인터넷)에서 접속한 경우에만 PASV 외부 IP 사용 */
    TrimW(pasvText);
    if (pasvText[0] && !IsPrivateIp(s->peer.sin_addr.s_addr)) {
        struct in_addr ia;
        if (InetPtonW(AF_INET, pasvText, &ia) == 1) {
            s->pasvIpNet = ia.s_addr;
        } else {
            ADDRINFOW hints, *res = NULL;
            ZeroMemory(&hints, sizeof(hints));
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            if (GetAddrInfoW(pasvText, NULL, &hints, &res) == 0 && res) {
                s->pasvIpNet = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
                FreeAddrInfoW(res);
            } else {
                LogMsg(LOG_ERR, s->id, L"PASV 외부 주소 '%s' 를 해석할 수 없습니다.", pasvText);
            }
        }
    }

    if (s->tlsEnabled && !Tls_IsReady()) {
        s->tlsEnabled = FALSE;            /* 인증서 준비 실패 */
        if (s->tlsRequired) {
            s->tlsRequired = FALSE;
            LogMsg(LOG_ERR, s->id, L"FTPS 필수로 설정되어 있지만 인증서가 준비되지 않았습니다.");
        }
    }

    FormatIp(s->peer.sin_addr.s_addr, ip, 32);
    FormatIp(s->local.sin_addr.s_addr, lip, 32);
    LogMsg(LOG_SYS, s->id, L"%s 에서 접속 (서버 주소 %s:%u)", ip, lip, ntohs(s->local.sin_port));
    if (!welcome[0]) WCPY(welcome, L"FTP server ready.");
    {   /* 접속 인사도 문자셋 합의 전 → PC 기본 문자셋 */
        BOOL saved = s->utf8;
        s->utf8 = FALSE;
        Reply(s, 220, L"%s", welcome);
        s->utf8 = saved;
    }

    for (;;) {
        r = ReadLine(s, line, sizeof(line));
        if (r <= 0) break;
        s->lastActTick = GetTickCount();
        if (!line[0]) continue;
        if (!HandleCommand(s, line)) break;
    }

    if (s->loggedIn) LogMsg(LOG_SYS, s->id, L"사용자 '%s' 연결 종료 (%s)", s->userName, ip);
    else             LogMsg(LOG_SYS, s->id, L"연결 종료 (%s)", ip);
    Tls_Close(INVALID_SOCKET, &s->dataTls, FALSE);
    Tls_Close(s->ctrl, &s->ctlTls, !s->kick && !g_stopping);
    Server_RemoveSession(s);
    return 0;
}
