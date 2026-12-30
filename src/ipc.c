/*
 * ipc.c - 서비스(엔진)와 관리 창 사이의 통신 (이름 있는 파이프)
 *
 *  구조
 *   - Windows 서비스로 등록되어 있으면 서비스가 항상 FTP 서버를 실행한다.
 *     관리 창(이 프로그램)은 서버를 직접 실행하지 않고 파이프로 서비스에 연결해서
 *     상태·세션·로그를 보고, 시작/정지/설정 다시 읽기를 요청한다. (Serv-U 와 같은 방식)
 *   - 서비스로 등록되어 있지 않으면 관리 창이 예전처럼 자기 프로세스에서 서버를 실행한다.
 *
 *  서비스 쪽 : Ipc_InitLog / Ipc_LogAdd / Ipc_ServerStart / Ipc_ServerStop
 *  관리 창 쪽: Eng_*  (g_remote 가 FALSE 면 이 프로세스의 Server_* 로 그대로 전달)
 *
 *  파이프: \\.\pipe\PersonalFtpServerCtl (메시지 모드, 로컬만, SYSTEM/관리자/로그인한 사용자)
 *  요청 하나 = 연결 하나 (CallNamedPipe).
 */
#include "common.h"
#include "tls.h"
#include <sddl.h>

#define IPC_PIPE     L"\\\\.\\pipe\\PersonalFtpServerCtl"
#define IPC_MAGIC    0x53505446u
#define IPC_PROTO    1
#define IPC_MAXPAY   60000
#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS 0x00000008
#endif

enum { IC_HELLO = 1, IC_STATUS, IC_SESSIONS, IC_KICK, IC_START, IC_STOP, IC_RELOAD, IC_LOG, IC_GEOST, IC_GEOREC };

typedef struct { DWORD magic, proto, cmd, arg; } IPCREQ;
typedef struct { DWORD magic, proto, result, n; } IPCRESP;       /* n = 뒤따르는 데이터 바이트 수 */
typedef struct {
    DWORD    running, tlsReady, sessions, uptime, logSeq, reserved;
    LONG     conn, logins;
    LONGLONG down, up;
    WCHAR    ver[16];
} IPCSTATUS;

BOOL g_remote;          /* 관리 창이 서비스에 연결되어 있음 */

/* ================================================================== */
/*  서비스 쪽: 로그 순환 버퍼                                          */
/* ================================================================== */
#define RING_N    600
#define RING_TXT  400
typedef struct { DWORD seq, kind, sid; WCHAR text[RING_TXT]; } RINGENT;

static RINGENT          *s_ring;
static DWORD             s_ringSeq;              /* 마지막으로 부여한 번호 (1부터) */
static CRITICAL_SECTION  s_ringLock;
static volatile LONG     s_ringReady;

void Ipc_InitLog(void)
{
    if (s_ringReady) return;
    InitializeCriticalSection(&s_ringLock);
    s_ring = (RINGENT *)calloc(RING_N, sizeof(RINGENT));
    InterlockedExchange(&s_ringReady, s_ring ? 1 : 0);
}

void Ipc_LogAdd(int kind, DWORD sid, const WCHAR *line)
{
    RINGENT *e;
    if (!s_ringReady) return;
    EnterCriticalSection(&s_ringLock);
    s_ringSeq++;
    e = &s_ring[s_ringSeq % RING_N];
    e->seq  = s_ringSeq;
    e->kind = (DWORD)kind;
    e->sid  = sid;
    WCpy(e->text, RING_TXT, line);
    LeaveCriticalSection(&s_ringLock);
}

/* ================================================================== */
/*  서비스 쪽: 파이프 서버                                             */
/* ================================================================== */
static HANDLE        s_stop;                    /* 서비스 정지 이벤트 (소유는 service.c) */
static HANDLE        s_hAccept;
static volatile LONG s_clients;

/* 겹친 입출력 하나를 ms 안에 끝낸다. ok = ReadFile/WriteFile/ConnectNamedPipe 의 반환값 */
static BOOL IoDone(HANDLE h, OVERLAPPED *ov, BOOL ok, DWORD ms, DWORD *n)
{
    DWORD dummy;
    if (!n) n = &dummy;
    if (!ok) {
        if (GetLastError() != ERROR_IO_PENDING) return FALSE;
        if (WaitForSingleObject(ov->hEvent, ms) != WAIT_OBJECT_0) {
            CancelIo(h);
            WaitForSingleObject(ov->hEvent, 1000);
            return FALSE;
        }
    }
    return GetOverlappedResult(h, ov, n, FALSE);
}

static void Handle(const IPCREQ *rq, BYTE *pay, DWORD *payN, DWORD *result)
{
    *payN = 0;
    *result = 0;
    switch (rq->cmd) {
    case IC_HELLO:
    case IC_STATUS: {
        IPCSTATUS st;
        LONG conn, logins;
        LONGLONG d, u;
        DWORD up;
        ZeroMemory(&st, sizeof(st));
        Server_GetStats(&conn, &logins, &d, &u, &up);
        st.running  = Server_IsRunning() ? 1 : 0;
        st.tlsReady = Tls_IsReady() ? 1 : 0;
        st.sessions = (DWORD)Server_SessionCount();
        st.uptime   = up;
        st.conn = conn; st.logins = logins; st.down = d; st.up = u;
        if (s_ringReady) {
            EnterCriticalSection(&s_ringLock);
            st.logSeq = s_ringSeq;
            LeaveCriticalSection(&s_ringLock);
        }
        WCpy(st.ver, 16, APP_VERSION);
        memcpy(pay, &st, sizeof(st));
        *payN = sizeof(st);
        break;
    }
    case IC_SESSIONS: {
        int max = (int)(IPC_MAXPAY / sizeof(SESSINFO)), n;
        SESSINFO *tmp = (SESSINFO *)malloc((size_t)max * sizeof(SESSINFO));
        if (!tmp) { *result = 4; break; }
        n = Server_Snapshot(tmp, max);
        if (n < 0) n = 0;
        if (n > max) n = max;
        memcpy(pay, tmp, (size_t)n * sizeof(SESSINFO));
        *payN = (DWORD)n * (DWORD)sizeof(SESSINFO);
        free(tmp);
        break;
    }
    case IC_KICK:
        Server_Kick(rq->arg);
        break;
    case IC_START:
        *result = Svc_EngStart() ? 0 : 1;
        break;
    case IC_STOP:
        Svc_EngStop();
        break;
    case IC_RELOAD:
        Svc_EngReload((rq->arg & 1) != 0);
        break;
    case IC_GEOREC: {                                    /* 최근 접속 기록 (arg&1 = 비우기) */
        GEOREC tmp[200];
        int n;
        if (rq->arg & 1) Geo_ClearRecords();
        n = Geo_Snapshot(tmp, 200);
        memcpy(pay, tmp, (size_t)n * sizeof(GEOREC));
        *payN = (DWORD)n * (DWORD)sizeof(GEOREC);
        break;
    }
    case IC_GEOST: {                                     /* 국가 목록 상태 (arg&1 = 지금 갱신) */
        WCHAR t[200];
        if (rq->arg & 1) Geo_UpdateNow();
        Geo_Status(t, 200);
        memcpy(pay, t, sizeof(t));
        *payN = sizeof(t);
        break;
    }
    case IC_LOG: {
        DWORD last = rq->arg, first, s, off = 0;
        if (!s_ringReady) break;
        EnterCriticalSection(&s_ringLock);
        if (last > s_ringSeq) last = 0;                  /* 서비스가 다시 시작되어 번호가 처음부터 */
        first = s_ringSeq > RING_N ? s_ringSeq - RING_N + 1 : 1;
        if (last + 1 > first) first = last + 1;
        for (s = first; s <= s_ringSeq; s++) {
            RINGENT *e = &s_ring[s % RING_N];
            DWORD len, stride;
            DWORD *h;
            if (e->seq != s) continue;
            len = (DWORD)wcslen(e->text) + 1;
            stride = 16 + (((len + 1) & ~1u) * 2);
            if (off + stride > IPC_MAXPAY) break;
            h = (DWORD *)(pay + off);
            h[0] = s; h[1] = e->kind; h[2] = e->sid; h[3] = len;
            memcpy(pay + off + 16, e->text, len * sizeof(WCHAR));
            if (len & 1) ((WCHAR *)(pay + off + 16))[len] = 0;
            off += stride;
        }
        LeaveCriticalSection(&s_ringLock);
        *payN = off;
        break;
    }
    default:
        *result = 3;
    }
}

static DWORD WINAPI ClientProc(LPVOID p)
{
    HANDLE     pipe = (HANDLE)p;
    OVERLAPPED ov;
    IPCREQ     rq;
    DWORD      n = 0, payN = 0, result = 0;
    BYTE      *resp = (BYTE *)malloc(sizeof(IPCRESP) + IPC_MAXPAY);
    IPCRESP   *rh = (IPCRESP *)resp;

    ZeroMemory(&ov, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!resp || !ov.hEvent) goto done;

    ResetEvent(ov.hEvent);
    if (!IoDone(pipe, &ov, ReadFile(pipe, &rq, sizeof(rq), NULL, &ov), 3000, &n) || n != sizeof(rq)) goto done;
    if (rq.magic != IPC_MAGIC) goto done;

    if (rq.proto != IPC_PROTO) {
        rh->result = 2;                                  /* 프로토콜 버전이 다름 */
        payN = 0;
    } else {
        Handle(&rq, resp + sizeof(IPCRESP), &payN, &result);
        rh->result = result;
    }
    rh->magic = IPC_MAGIC;
    rh->proto = IPC_PROTO;
    rh->n = payN;

    ResetEvent(ov.hEvent);
    IoDone(pipe, &ov, WriteFile(pipe, resp, (DWORD)sizeof(IPCRESP) + payN, NULL, &ov), 3000, NULL);
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);

done:
    free(resp);
    if (ov.hEvent) CloseHandle(ov.hEvent);
    CloseHandle(pipe);
    InterlockedDecrement(&s_clients);
    return 0;
}

static DWORD WINAPI AcceptProc(LPVOID unused)
{
    SECURITY_ATTRIBUTES sa;
    PSECURITY_DESCRIPTOR sd = NULL;
    BOOL  first = TRUE;
    int   fails = 0;
    (void)unused;

    ZeroMemory(&sa, sizeof(sa));
    sa.nLength = sizeof(sa);
    /* SYSTEM·관리자: 전체, 로그인한 사용자(IU): 읽기/쓰기 (원격 접속은 PIPE_REJECT_REMOTE_CLIENTS 로 거부) */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GA;;;SY)(A;;GA;;;BA)(A;;GRGW;;;IU)", SDDL_REVISION_1, &sd, NULL))
        sa.lpSecurityDescriptor = sd;

    while (WaitForSingleObject(s_stop, 0) != WAIT_OBJECT_0) {
        HANDLE     pipe;
        OVERLAPPED ov;
        HANDLE     waits[2];
        BOOL       connected;

        pipe = CreateNamedPipeW(IPC_PIPE,
                PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (first ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0),
                PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, sd ? &sa : NULL);
        if (pipe == INVALID_HANDLE_VALUE && first) {     /* 같은 이름이 이미 있음: 플래그 없이 한 번 더 */
            first = FALSE;
            pipe = CreateNamedPipeW(IPC_PIPE, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                    PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                    PIPE_UNLIMITED_INSTANCES, 65536, 65536, 0, sd ? &sa : NULL);
        }
        first = FALSE;
        if (pipe == INVALID_HANDLE_VALUE) {
            if (++fails == 1 || fails % 30 == 0)
                LogMsg(LOG_ERR, 0, L"관리 창 통신용 파이프를 만들지 못했습니다 (오류 %u).", GetLastError());
            if (WaitForSingleObject(s_stop, 2000) == WAIT_OBJECT_0) break;
            continue;
        }
        fails = 0;

        ZeroMemory(&ov, sizeof(ov));
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        connected = ConnectNamedPipe(pipe, &ov);
        if (!connected) {
            DWORD e = GetLastError();
            if (e == ERROR_IO_PENDING) {
                waits[0] = ov.hEvent; waits[1] = s_stop;
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0) {   /* 정지 */
                    CancelIo(pipe);
                    CloseHandle(ov.hEvent);
                    CloseHandle(pipe);
                    break;
                }
                connected = TRUE;
            } else if (e == ERROR_PIPE_CONNECTED) {
                connected = TRUE;
            }
        }
        CloseHandle(ov.hEvent);
        if (!connected) { CloseHandle(pipe); continue; }

        if (InterlockedIncrement(&s_clients) > 16) {     /* 동시 연결 제한 */
            InterlockedDecrement(&s_clients);
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
            continue;
        }
        {
            HANDLE t = CreateThread(NULL, 0, ClientProc, pipe, 0, NULL);
            if (t) CloseHandle(t);
            else { InterlockedDecrement(&s_clients); CloseHandle(pipe); }
        }
    }
    if (sd) LocalFree(sd);
    return 0;
}

BOOL Ipc_ServerStart(HANDLE stopEvt)
{
    s_stop = stopEvt;
    s_hAccept = CreateThread(NULL, 0, AcceptProc, NULL, 0, NULL);
    return s_hAccept != NULL;
}

void Ipc_ServerStop(void)
{
    int i;
    if (s_hAccept) {
        WaitForSingleObject(s_hAccept, 5000);
        CloseHandle(s_hAccept);
        s_hAccept = NULL;
    }
    for (i = 0; i < 50 && s_clients > 0; i++) Sleep(100);
}

/* ================================================================== */
/*  관리 창 쪽                                                         */
/* ================================================================== */
static CRITICAL_SECTION s_stLock;
static BOOL             s_stLockInit;
static IPCSTATUS        s_st;
static BOOL             s_stValid;
static HANDLE           s_hPoll, s_pollStop;

/* 0 = 성공, >0 = 서비스가 돌려준 오류, -1 = 통신 실패, -2 = 프로토콜 버전이 다름 */
static int Call(DWORD cmd, DWORD arg, void *out, DWORD outCap, DWORD *outN, DWORD ms)
{
    IPCREQ   rq;
    IPCRESP *rh;
    BYTE    *buf;
    DWORD    got = 0;
    int      r;

    rq.magic = IPC_MAGIC; rq.proto = IPC_PROTO; rq.cmd = cmd; rq.arg = arg;
    if (outN) *outN = 0;
    buf = (BYTE *)malloc(sizeof(IPCRESP) + outCap);
    if (!buf) return -1;
    if (!CallNamedPipeW(IPC_PIPE, &rq, sizeof(rq), buf, (DWORD)sizeof(IPCRESP) + outCap, &got, ms) ||
        got < sizeof(IPCRESP)) {
        free(buf);
        return -1;
    }
    rh = (IPCRESP *)buf;
    if (rh->magic != IPC_MAGIC) { free(buf); return -1; }
    if (rh->proto != IPC_PROTO || rh->result == 2) { free(buf); return -2; }
    if (rh->n > outCap || rh->n > got - sizeof(IPCRESP)) { free(buf); return -1; }
    if (out && rh->n) memcpy(out, buf + sizeof(IPCRESP), rh->n);
    if (outN) *outN = rh->n;
    r = (int)rh->result;
    free(buf);
    return r;
}

static void StatusSet(const IPCSTATUS *st, BOOL valid)
{
    EnterCriticalSection(&s_stLock);
    if (st) s_st = *st;
    s_stValid = valid;
    LeaveCriticalSection(&s_stLock);
}

static void PostLogLines(const BYTE *buf, DWORD n, DWORD *lastSeq)
{
    DWORD off = 0;
    while (off + 16 <= n) {
        const DWORD *h = (const DWORD *)(buf + off);
        DWORD len = h[3], stride;
        WCHAR *copy;
        if (len == 0 || len > RING_TXT + 1) break;
        stride = 16 + (((len + 1) & ~1u) * 2);
        if (off + stride > n) break;
        copy = (WCHAR *)malloc((len + 1) * sizeof(WCHAR));
        if (copy) {
            memcpy(copy, buf + off + 16, len * sizeof(WCHAR));
            copy[len] = 0;
            if (g_hMain) Log_UiPush((int)h[1], copy); else free(copy);
        }
        *lastSeq = h[0];
        off += stride;
    }
}

static DWORD WINAPI PollProc(LPVOID unused)
{
    DWORD lastSeq = 0;
    int   fails = 0;
    BOOL  lost = FALSE;
    BYTE *buf = (BYTE *)malloc(IPC_MAXPAY);
    (void)unused;

    for (;;) {
        IPCSTATUS st;
        DWORD n = 0;
        int   r = Call(IC_STATUS, 0, &st, sizeof(st), &n, 1500);
        if (r == 0 && n >= sizeof(st)) {
            int k;
            fails = 0;
            if (lost) { lost = FALSE; LogMsg(LOG_SYS, 0, L"서비스에 다시 연결했습니다."); }
            StatusSet(&st, TRUE);
            if (st.logSeq < lastSeq) lastSeq = 0;        /* 서비스가 다시 시작됨 */
            for (k = 0; buf && k < 4; k++) {
                r = Call(IC_LOG, lastSeq, buf, IPC_MAXPAY, &n, 2000);
                if (r != 0 || n == 0) break;
                PostLogLines(buf, n, &lastSeq);
            }
        } else if (++fails >= 2) {
            StatusSet(NULL, FALSE);
            if (!lost) { lost = TRUE; LogMsg(LOG_ERR, 0, L"서비스와 연결이 끊겼습니다. 다시 연결을 시도합니다."); }
        }
        if (WaitForSingleObject(s_pollStop, 1000) == WAIT_OBJECT_0) break;
    }
    free(buf);
    return 0;
}

static void PollStart(void)
{
    if (s_hPoll) return;
    s_pollStop = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_hPoll = CreateThread(NULL, 0, PollProc, NULL, 0, NULL);
}

static void PollStop(void)
{
    if (!s_hPoll) return;
    SetEvent(s_pollStop);
    WaitForSingleObject(s_hPoll, 5000);
    CloseHandle(s_hPoll);
    CloseHandle(s_pollStop);
    s_hPoll = NULL;
    s_pollStop = NULL;
}

void Eng_Shutdown(void)
{
    PollStop();
}

/* 서비스 등록 상태에 맞춰 이 창의 동작을 맞춘다.
   등록됨 → 서비스를 시작(안 돌고 있으면)하고 연결, 이 창의 서버는 멈춤
   등록 안 됨 → 연결을 끊고 이 창이 서버를 실행 (서비스가 돌리던 상태였으면 이어서 시작)
   반환: TRUE = 서비스에 연결된 상태 */
BOOL Eng_Sync(void)
{
    BOOL inst = Svc_IsInstalled();

    if (!s_stLockInit) { InitializeCriticalSection(&s_stLock); s_stLockInit = TRUE; }

    if (inst && !g_remote) {
        BOOL wasLocal = Server_IsRunning();
        IPCSTATUS st;
        DWORD n = 0;
        int i, r = -1;
        HCURSOR oldCur = SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));

        if (wasLocal) Server_Stop();
        LogMsg(LOG_SYS, 0, L"Windows 서비스에 연결합니다...");
        Svc_StartAndWait(20000);
        for (i = 0; i < 30; i++) {
            r = Call(IC_HELLO, 0, &st, sizeof(st), &n, 1000);
            if (r == 0 || r == -2) break;
            Sleep(500);
        }
        SetCursor(oldCur);
        if (r == 0 && n >= sizeof(st)) {
            StatusSet(&st, TRUE);
            g_remote = TRUE;
            g_logNoFile = TRUE;                          /* 로그 파일은 서비스가 기록 */
            PollStart();
            LogMsg(LOG_SYS, 0, L"Windows 서비스에 연결했습니다. 서버는 서비스가 실행하고, 이 창은 관리만 합니다.");
            if (wcscmp(st.ver, APP_VERSION) != 0)
                LogMsg(LOG_ERR, 0, L"서비스 버전(%s)과 이 창의 버전(%s)이 다릅니다. update.bat 으로 서비스 파일도 갱신하세요.",
                       st.ver, APP_VERSION);
            return TRUE;
        }
        if (r == -2)
            LogMsg(LOG_ERR, 0, L"서비스와 통신 규약 버전이 달라 연결할 수 없습니다. update.bat 으로 서비스 파일을 갱신하세요.");
        else
            LogMsg(LOG_ERR, 0, L"서비스에 연결하지 못했습니다. [설정]에서 서비스 상태를 확인하세요. (로그: Logs 폴더)");
        if (wasLocal && !Svc_IsRunning()) Server_Start();
        return FALSE;
    }
    if (!inst && g_remote) {
        BOOL was = Eng_IsRunning();
        PollStop();
        g_remote = FALSE;
        g_logNoFile = FALSE;
        StatusSet(NULL, FALSE);
        LogMsg(LOG_SYS, 0, L"Windows 서비스 등록이 해제되어 이 창이 서버를 직접 실행합니다.");
        if (was && !Server_IsRunning()) Server_Start();
    }
    return g_remote;
}

BOOL Eng_Connected(void)
{
    BOOL r = TRUE;
    if (!g_remote) return TRUE;
    EnterCriticalSection(&s_stLock);
    r = s_stValid;
    LeaveCriticalSection(&s_stLock);
    return r;
}

BOOL Eng_IsRunning(void)
{
    BOOL r;
    if (!g_remote) return Server_IsRunning();
    EnterCriticalSection(&s_stLock);
    r = s_stValid && s_st.running;
    LeaveCriticalSection(&s_stLock);
    return r;
}

int Eng_SessionCount(void)
{
    int r;
    if (!g_remote) return Server_SessionCount();
    EnterCriticalSection(&s_stLock);
    r = s_stValid ? (int)s_st.sessions : 0;
    LeaveCriticalSection(&s_stLock);
    return r;
}

BOOL Eng_TlsReady(void)
{
    BOOL r;
    if (!g_remote) return Tls_IsReady();
    EnterCriticalSection(&s_stLock);
    r = s_stValid && s_st.tlsReady;
    LeaveCriticalSection(&s_stLock);
    return r;
}

void Eng_GetStats(LONG *conn, LONG *logins, LONGLONG *down, LONGLONG *up, DWORD *uptimeSec)
{
    if (!g_remote) { Server_GetStats(conn, logins, down, up, uptimeSec); return; }
    EnterCriticalSection(&s_stLock);
    *conn = s_st.conn; *logins = s_st.logins; *down = s_st.down; *up = s_st.up;
    *uptimeSec = s_stValid ? s_st.uptime : 0;
    LeaveCriticalSection(&s_stLock);
}

int Eng_Snapshot(SESSINFO *out, int max)
{
    BYTE *buf;
    DWORD n = 0;
    int   cnt;
    if (!g_remote) return Server_Snapshot(out, max);
    buf = (BYTE *)malloc(IPC_MAXPAY);
    if (!buf) return 0;
    if (Call(IC_SESSIONS, 0, buf, IPC_MAXPAY, &n, 2000) != 0) { free(buf); return 0; }
    cnt = (int)(n / sizeof(SESSINFO));
    if (cnt > max) cnt = max;
    memcpy(out, buf, (size_t)cnt * sizeof(SESSINFO));
    free(buf);
    return cnt;
}

void Eng_Kick(DWORD sid)
{
    if (!g_remote) { Server_Kick(sid); return; }
    Call(IC_KICK, sid, NULL, 0, NULL, 3000);
}

/* 요청 직후 상태를 바로 갱신 (1초 폴링을 기다리지 않고 화면에 반영) */
static void StatusRefresh(void)
{
    IPCSTATUS st;
    DWORD n = 0;
    if (Call(IC_STATUS, 0, &st, sizeof(st), &n, 2000) == 0 && n >= sizeof(st)) StatusSet(&st, TRUE);
}

BOOL Eng_Start(void)
{
    BOOL ok;
    if (!g_remote) return Server_Start();
    ok = (Call(IC_START, 0, NULL, 0, NULL, 15000) == 0);
    StatusRefresh();
    return ok;
}

void Eng_Stop(void)
{
    if (!g_remote) { Server_Stop(); return; }
    Call(IC_STOP, 0, NULL, 0, NULL, 20000);
    StatusRefresh();
}

/* 설정 파일을 서비스가 다시 읽게 함 (Config_Save 직후). forceTls = FTPS 인증서 다시 읽기 */
BOOL Eng_Reload(BOOL forceTls)
{
    if (!g_remote) return TRUE;
    return Call(IC_RELOAD, forceTls ? 1 : 0, NULL, 0, NULL, 15000) == 0;
}

/* 국가 차단 목록 상태. update = TRUE 이면 지금 갱신 시작 */
void Eng_GeoStatus(BOOL update, WCHAR *out, int cch)
{
    if (!g_remote) {
        if (update) Geo_UpdateNow();
        Geo_Status(out, cch);
        return;
    }
    {
        WCHAR t[200];
        DWORD n = 0;
        ZeroMemory(t, sizeof(t));
        if (Call(IC_GEOST, update ? 1 : 0, t, sizeof(t), &n, 3000) == 0 && n >= sizeof(t)) {
            t[199] = 0;
            WCpy(out, (size_t)cch, t);
        } else {
            WCpy(out, (size_t)cch, L"서비스에서 상태를 읽지 못했습니다.");
        }
    }
}

/* 최근 접속 기록(국가별). clear = TRUE 이면 비운 뒤 읽음. 반환 = 줄 수 */
int Eng_GeoRecords(GEOREC *out, int max, BOOL clear)
{
    DWORD n = 0;
    if (!g_remote) {
        if (clear) Geo_ClearRecords();
        return Geo_Snapshot(out, max);
    }
    if (max > 200) max = 200;
    if (Call(IC_GEOREC, clear ? 1 : 0, out, (DWORD)max * (DWORD)sizeof(GEOREC), &n, 3000) != 0) return 0;
    return (int)(n / sizeof(GEOREC));
}
