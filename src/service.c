/*
 * service.c - Windows 서비스 (엔진)
 *
 *  동작 방식
 *   - 등록(관리자): "FtpServer.exe /service" 를 자동 시작 서비스(LocalSystem)로 등록.
 *     PC 를 켜면 로그인하지 않아도 서버가 돈다. (화면 없음, 로그는 Logs 폴더에 항상 기록)
 *   - 서비스가 항상 서버를 실행한다. 관리 창(이 프로그램)은 서버를 넘겨받지 않고
 *     이름 있는 파이프(ipc.c)로 서비스에 연결해서 상태·세션·로그를 보고 명령을 보낸다.
 *     (창을 열고 닫아도 서버는 끊기지 않는다. 설정은 INI 에 저장 후 "다시 읽기" 요청)
 *   - 등록할 때 사용자/일반 사용자도 서비스를 시작·정지할 수 있도록 권한을 준다.
 *   - 서비스가 비정상 종료되면 Windows 가 자동으로 다시 시작한다.
 */
#include "common.h"
#include "tls.h"
#include <sddl.h>

#define SVC_NAME      L"PersonalFtpServer"
#define SVC_DISPLAY   L"개인용 FTP 서버"
#define SVC_DESC      L"개인용 FTP 서버 (FtpServer.exe) - PC 를 켜면 로그인 없이 FTP 서버를 실행합니다."

/* 관리자 권한 하위 프로세스 종료 코드 */
#define RC_OK         0
#define RC_CERTWARN   0x20000001          /* 서비스는 됐지만 인증서 복사 실패 */
#define RC_SCMERR     0x20010000          /* | Win32 오류 하위 16비트 */

BOOL g_serviceMode = FALSE;

static SERVICE_STATUS_HANDLE s_hStatus;
static SERVICE_STATUS        s_status;
static HANDLE                s_stopEvt;

/* ================================================================== */
/*  서비스 프로세스                                                    */
/* ================================================================== */
static void ReportStatus(DWORD state, DWORD exitCode, DWORD waitHint)
{
    static DWORD chk = 1;
    s_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    s_status.dwCurrentState = state;
    s_status.dwWin32ExitCode = exitCode;
    s_status.dwWaitHint = waitHint;
    s_status.dwControlsAccepted = (state == SERVICE_RUNNING) ? (SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN) : 0;
    s_status.dwCheckPoint = (state == SERVICE_RUNNING || state == SERVICE_STOPPED) ? 0 : chk++;
    SetServiceStatus(s_hStatus, &s_status);
}

/* ---- 엔진 제어 (ipc.c 의 요청 처리기와 아래 주 루프가 함께 사용) ---- */
static CRITICAL_SECTION s_eng;                 /* 서버 시작/정지/설정 다시 읽기를 한 번에 하나만 */
static volatile LONG    s_wantRun = 1;         /* 0 = 관리 창에서 "정지"를 눌러 일부러 멈춘 상태 */

BOOL Svc_EngStart(void)
{
    BOOL ok;
    InterlockedExchange(&s_wantRun, 1);
    EnterCriticalSection(&s_eng);
    ok = Server_IsRunning() || Server_Start();
    LeaveCriticalSection(&s_eng);
    return ok;
}

void Svc_EngStop(void)
{
    InterlockedExchange(&s_wantRun, 0);
    EnterCriticalSection(&s_eng);
    Server_Stop();
    LeaveCriticalSection(&s_eng);
    LogMsg(LOG_SYS, 0, L"관리 창에서 서버를 정지했습니다. (서비스는 계속 실행 중, [시작]을 누르면 다시 서버를 실행)");
}

/* 관리 창이 INI 를 저장한 뒤: 설정을 다시 읽는다. 사용자·권한 등은 다음 로그인부터,
   FTPS 설정(사용/인증서/버전)이 바뀌었거나 forceTls 면 TLS 자격 증명도 다시 만든다. */
void Svc_EngReload(BOOL forceTls)
{
    BOOL  oldEn, newEn, changed;
    WCHAR oldCert[48];
    int   oldVer;

    EnterCriticalSection(&s_eng);
    EnterCriticalSection(&g_cfgLock);
    oldEn = g_cfg.tlsEnable; WCPY(oldCert, g_cfg.tlsCert); oldVer = g_cfg.tlsVersion;
    LeaveCriticalSection(&g_cfgLock);

    Config_Load();

    EnterCriticalSection(&g_cfgLock);
    g_cfg.logToFile = TRUE;                    /* 서비스는 로그 파일을 항상 기록 */
    newEn = g_cfg.tlsEnable;
    changed = (oldEn != g_cfg.tlsEnable) || wcscmp(oldCert, g_cfg.tlsCert) != 0 || oldVer != g_cfg.tlsVersion;
    LeaveCriticalSection(&g_cfgLock);

    if (newEn && (changed || forceTls)) Tls_InitServer();
    LogMsg(LOG_SYS, 0, L"관리 창의 요청으로 설정을 다시 읽었습니다.");
    LeaveCriticalSection(&s_eng);
}

static DWORD WINAPI SvcCtrl(DWORD ctrl, DWORD type, LPVOID data, LPVOID ctx)
{
    (void)type; (void)data; (void)ctx;
    switch (ctrl) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
        ReportStatus(SERVICE_STOP_PENDING, NO_ERROR, 10000);
        SetEvent(s_stopEvt);
        return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

static void WINAPI SvcMain(DWORD argc, LPWSTR *argv)
{
    DWORD wait = 0;
    int   fails = 0;
    (void)argc; (void)argv;

    s_hStatus = RegisterServiceCtrlHandlerExW(SVC_NAME, SvcCtrl, NULL);
    if (!s_hStatus) return;
    ReportStatus(SERVICE_START_PENDING, NO_ERROR, 5000);

    s_stopEvt = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeCriticalSection(&s_eng);
    Util_Init();
    Ipc_InitLog();
    Config_Load();
    EnterCriticalSection(&g_cfgLock);
    g_cfg.logToFile = TRUE;              /* 화면이 없으므로 로그 파일은 항상 기록 (한도 설정은 그대로) */
    LeaveCriticalSection(&g_cfgLock);
    LogMsg(LOG_SYS, 0, L"%s v%s - Windows 서비스 모드로 시작 (설정: %s)", APP_TITLE, APP_VERSION, g_iniPath);

    if (!Ipc_ServerStart(s_stopEvt))
        LogMsg(LOG_ERR, 0, L"관리 창 통신 스레드를 시작하지 못했습니다. (서버는 계속 동작하지만 관리 창이 연결되지 않습니다)");

    ReportStatus(SERVICE_RUNNING, NO_ERROR, 0);

    /* 부팅 직후 네트워크가 아직 준비 안 됐을 수 있으므로 시작에 실패하면 다시 시도 */
    while (WaitForSingleObject(s_stopEvt, wait) == WAIT_TIMEOUT) {
        BOOL started;
        if (!s_wantRun) { wait = 1000; continue; }       /* 관리 창에서 일부러 정지한 상태 */
        EnterCriticalSection(&s_eng);
        if (Server_IsRunning()) { LeaveCriticalSection(&s_eng); wait = 5000; continue; }
        started = Server_Start();
        LeaveCriticalSection(&s_eng);
        if (started) {
            if (fails) LogMsg(LOG_SYS, 0, L"서버 시작 성공 (%d번 재시도 후)", fails);
            fails = 0;
            wait = 5000;
        } else {
            fails++;
            wait = fails < 6 ? 10000 : 60000;          /* 처음 1분은 10초, 이후 1분 간격 */
            if (fails == 1 || fails % 30 == 0)
                LogMsg(LOG_ERR, 0, L"서버를 시작하지 못했습니다. %d초 후 다시 시도합니다.", wait / 1000);
        }
    }

    Ipc_ServerStop();
    EnterCriticalSection(&s_eng);
    Server_Stop();
    LeaveCriticalSection(&s_eng);
    Tls_CleanupServer(TRUE);
    LogMsg(LOG_SYS, 0, L"Windows 서비스 정지");
    CloseHandle(s_stopEvt);
    ReportStatus(SERVICE_STOPPED, NO_ERROR, 0);
}

int Svc_RunAsService(void)
{
    SERVICE_TABLE_ENTRYW tbl[2];
    g_serviceMode = TRUE;
    tbl[0].lpServiceName = (LPWSTR)SVC_NAME;
    tbl[0].lpServiceProc = SvcMain;
    tbl[1].lpServiceName = NULL;
    tbl[1].lpServiceProc = NULL;
    if (!StartServiceCtrlDispatcherW(tbl)) return (int)GetLastError();   /* 콘솔/탐색기에서 직접 실행한 경우 */
    return 0;
}

/* ================================================================== */
/*  관리자 권한 하위 프로세스 (/svc-install, /svc-remove, /svc-cert)   */
/* ================================================================== */
static DWORD DoInstall(void)
{
    SC_HANDLE scm, svc;
    WCHAR exe[MAX_PATH], cmd[MAX_PATH + 32];
    SERVICE_DESCRIPTIONW desc;
    SERVICE_FAILURE_ACTIONSW fa;
    SC_ACTION acts[3];
    PSECURITY_DESCRIPTOR sd = NULL;
    DWORD err;

    GetModuleFileNameW(NULL, exe, MAX_PATH);
    _snwprintf(cmd, MAX_PATH + 32, L"\"%s\" /service", exe);
    cmd[MAX_PATH + 31] = 0;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
    if (!scm) return RC_SCMERR | (GetLastError() & 0xFFFF);

    svc = OpenServiceW(scm, SVC_NAME, SERVICE_ALL_ACCESS);
    if (svc) {                                         /* 이미 등록됨: 실행 파일 위치만 갱신 */
        ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             cmd, NULL, NULL, NULL, NULL, NULL, SVC_DISPLAY);
    } else {
        svc = CreateServiceW(scm, SVC_NAME, SVC_DISPLAY, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                             SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, cmd, NULL, NULL, NULL, NULL, NULL);
        if (!svc) {
            err = GetLastError();
            CloseServiceHandle(scm);
            return RC_SCMERR | (err & 0xFFFF);
        }
    }

    desc.lpDescription = (LPWSTR)SVC_DESC;
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    /* 비정상 종료 시 자동 재시작: 5초, 10초, 30초 후 / 하루 지나면 횟수 초기화 */
    acts[0].Type = SC_ACTION_RESTART; acts[0].Delay = 5000;
    acts[1].Type = SC_ACTION_RESTART; acts[1].Delay = 10000;
    acts[2].Type = SC_ACTION_RESTART; acts[2].Delay = 30000;
    ZeroMemory(&fa, sizeof(fa));
    fa.dwResetPeriod = 24 * 3600;
    fa.cActions = 3;
    fa.lpsaActions = acts;
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    /* 로그인한(대화형) 사용자도 시작/정지/상태 조회 가능하도록 */
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;CCLCSWRPWPDTLOCRRC;;;SY)"
            L"(A;;CCDCLCSWRPWPDTLOCRSDRCWDWO;;;BA)"
            L"(A;;CCLCSWRPWPLOCRRC;;;IU)"
            L"(A;;CCLCSWLOCRRC;;;SU)",
            SDDL_REVISION_1, &sd, NULL)) {
        SetServiceObjectSecurity(svc, DACL_SECURITY_INFORMATION, sd);
        LocalFree(sd);
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);

    /* 서비스(LocalSystem)도 같은 FTPS 인증서를 쓰도록 */
    return Tls_CopyCertToMachine() ? RC_OK : RC_CERTWARN;
}

static DWORD DoRemove(void)
{
    SC_HANDLE scm, svc;
    SERVICE_STATUS ss;
    DWORD err, i;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return RC_SCMERR | (GetLastError() & 0xFFFF);
    svc = OpenServiceW(scm, SVC_NAME, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (!svc) {
        err = GetLastError();
        CloseServiceHandle(scm);
        return err == ERROR_SERVICE_DOES_NOT_EXIST ? RC_OK : (RC_SCMERR | (err & 0xFFFF));
    }
    if (ControlService(svc, SERVICE_CONTROL_STOP, &ss)) {
        for (i = 0; i < 30 && QueryServiceStatus(svc, &ss) && ss.dwCurrentState != SERVICE_STOPPED; i++)
            Sleep(500);
    }
    err = DeleteService(svc) ? RC_OK : (RC_SCMERR | (GetLastError() & 0xFFFF));
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return err;
}

/* 명령줄이 관리자 작업이면 처리하고 TRUE (*rc = 종료 코드) */
BOOL Svc_HandleAdminArgs(const WCHAR *cmdLine, int *rc)
{
    if (wcsstr(cmdLine, L"/svc-install")) {
        Util_Init(); Config_Load();
        *rc = (int)DoInstall();
        return TRUE;
    }
    if (wcsstr(cmdLine, L"/svc-remove")) {
        *rc = (int)DoRemove();
        return TRUE;
    }
    if (wcsstr(cmdLine, L"/svc-cert")) {
        Util_Init(); Config_Load();
        *rc = Tls_CopyCertToMachine() ? RC_OK : RC_CERTWARN;
        return TRUE;
    }
    return FALSE;
}

/* ================================================================== */
/*  관리 창 쪽                                                          */
/* ================================================================== */
static DWORD QueryState(void)            /* 0 = 등록 안 됨 */
{
    SC_HANDLE scm, svc;
    SERVICE_STATUS ss;
    DWORD st = 0;
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    svc = OpenServiceW(scm, SVC_NAME, SERVICE_QUERY_STATUS);
    if (svc) {
        st = QueryServiceStatus(svc, &ss) ? ss.dwCurrentState : SERVICE_STOPPED;
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return st;
}

BOOL Svc_IsInstalled(void)
{
    return QueryState() != 0;
}

/* 관리자 권한으로 자기 자신을 실행 (UAC 확인 창) */
static BOOL RunElevated(HWND owner, const WCHAR *arg, DWORD *rc)
{
    SHELLEXECUTEINFOW se;
    WCHAR exe[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    ZeroMemory(&se, sizeof(se));
    se.cbSize = sizeof(se);
    se.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    se.hwnd = owner;
    se.lpVerb = L"runas";
    se.lpFile = exe;
    se.lpParameters = arg;
    se.nShow = SW_HIDE;
    if (!ShellExecuteExW(&se) || !se.hProcess) return FALSE;      /* 사용자가 UAC 를 취소 */
    WaitForSingleObject(se.hProcess, 60000);
    if (!GetExitCodeProcess(se.hProcess, rc)) *rc = RC_SCMERR;
    CloseHandle(se.hProcess);
    return TRUE;
}

static void ShowRcError(HWND owner, const WCHAR *what, DWORD rc)
{
    WCHAR m[256];
    _snwprintf(m, 256, L"%s 실패 (오류 %u)", what, rc & 0xFFFF);
    m[255] = 0;
    MessageBoxW(owner, m, APP_TITLE, MB_ICONERROR);
}

/* 등록된 서비스의 실행 경로가 지금 실행 파일과 다른가 (옮겼거나 다른 폴더에서 실행 중) */
static BOOL RegPathMismatch(void)
{
    SC_HANDLE scm, svc;
    BYTE  *buf = NULL;
    DWORD need = 0;
    BOOL  diff = FALSE;
    WCHAR exe[MAX_PATH], want[MAX_PATH + 32];

    GetModuleFileNameW(NULL, exe, MAX_PATH);
    _snwprintf(want, MAX_PATH + 32, L"\"%s\" /service", exe);
    want[MAX_PATH + 31] = 0;
    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return FALSE;
    svc = OpenServiceW(scm, SVC_NAME, SERVICE_QUERY_CONFIG);
    if (svc) {
        QueryServiceConfigW(svc, NULL, 0, &need);
        if (need > 0 && need < 65536 && (buf = (BYTE *)malloc(need)) != NULL) {
            if (QueryServiceConfigW(svc, (LPQUERY_SERVICE_CONFIGW)buf, need, &need))
                diff = _wcsicmp(((LPQUERY_SERVICE_CONFIGW)buf)->lpBinaryPathName, want) != 0;
            free(buf);
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return diff;
}

/* 설정 화면/로컬 서버 화면에 보여줄 상태 글 */
void Svc_Describe(WCHAR *out, int cch, BOOL *installed)
{
    DWORD st = QueryState();
    const WCHAR *t;
    if (installed) *installed = (st != 0);
    if (st == 0)
        t = L"등록 안 됨 - Windows 에 로그인해야 서버가 실행됩니다.";
    else if (st == SERVICE_RUNNING)
        t = L"등록됨 - 서비스가 서버를 실행 중 (이 창은 관리만 하며, 닫아도 서버는 계속 실행)";
    else if (st == SERVICE_STOPPED)
        t = L"등록됨 - 서비스가 멈춰 있음 (이 창을 다시 열거나 [적용]하면 서비스를 시작)";
    else
        t = L"등록됨 - 서비스 상태 변경 중";
    WCpy(out, cch, t);
    if (st != 0 && RegPathMismatch())
        WCat(out, cch, L" / 등록된 경로가 지금 실행 파일과 다름 - [적용]하면 갱신");
}

/* 설정의 "Windows 서비스로 등록" 체크 상태(want)에 맞게 등록/해제/갱신. 실제 변경이 없으면 아무 것도 안 함 */
BOOL Svc_Apply(HWND owner, BOOL want)
{
    DWORD st = QueryState(), rc;
    BOOL  inst = (st != 0);
    WCHAR exe[MAX_PATH], m[1024];

    GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (want && inst && !RegPathMismatch()) return TRUE;
    if (!want && !inst) return TRUE;

    if (want) {
        if (!inst) {
            _snwprintf(m, 1024,
                L"Windows 서비스로 등록하면 PC 를 켰을 때 로그인하지 않아도 FTP 서버가 자동으로 실행됩니다.\n\n"
                L"• 서비스가 항상 서버를 실행하고, 이 관리 창은 서비스에 연결해서 상태 확인·설정만 합니다.\n"
                L"   (창을 닫거나 로그오프해도 서버는 계속 실행됩니다)\n"
                L"• 설정을 [적용]하면 서비스가 바로 다시 읽습니다. 포트 변경만 서버 재시작이 필요합니다.\n"
                L"• 로그 파일(Logs 폴더)은 항상 기록됩니다.\n"
                L"• 이 실행 파일 위치가 그대로 등록됩니다:\n   %s\n"
                L"   (고정된 폴더에 두고 등록하세요. 새 버전은 update.bat 으로 교체합니다)\n"
                L"• 네트워크 드라이브(드라이브 문자로 연결한 공유 폴더)는 서비스에서 보이지 않습니다.\n\n"
                L"관리자 권한이 필요합니다. 등록하시겠습니까?", exe);
            m[1023] = 0;
            if (MessageBoxW(owner, m, L"Windows 서비스 등록", MB_YESNO | MB_ICONQUESTION) != IDYES) return FALSE;
        }
        if (!RunElevated(owner, L"/svc-install", &rc)) return FALSE;       /* UAC 취소 */
        if (rc == RC_OK || rc == RC_CERTWARN) {
            LogMsg(LOG_SYS, 0, inst ? L"Windows 서비스 등록 정보를 갱신했습니다."
                                    : L"Windows 서비스로 등록했습니다. 다음 부팅부터 로그인 없이 서버가 실행됩니다.");
            if (rc == RC_CERTWARN)
                MessageBoxW(owner, L"서비스는 등록했지만 FTPS 인증서를 서비스용으로 복사하지 못했습니다.\n"
                                   L"서비스로 실행될 때는 임시 자체 서명 인증서가 쓰일 수 있습니다.\n"
                                   L"(인증서의 개인 키를 내보낼 수 없는 경우입니다)", APP_TITLE, MB_ICONWARNING);
            return TRUE;
        }
        ShowRcError(owner, L"서비스 등록", rc);
        return FALSE;
    }

    if (MessageBoxW(owner,
            L"Windows 서비스 등록을 해제하시겠습니까?\n"
            L"해제하면 PC 를 켰을 때 로그인 전에는 서버가 실행되지 않습니다.\n"
            L"(로그온 시 자동 실행 설정은 그대로 동작합니다)",
            L"Windows 서비스", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return FALSE;
    if (!RunElevated(owner, L"/svc-remove", &rc)) return FALSE;
    if (rc == RC_OK) { LogMsg(LOG_SYS, 0, L"Windows 서비스 등록을 해제했습니다."); return TRUE; }
    ShowRcError(owner, L"서비스 해제", rc);
    return FALSE;
}

/* 인증서를 바꾼 뒤: 서비스가 등록되어 있으면 서비스용으로도 복사할지 묻는다 */
void Svc_OfferCertSync(HWND owner)
{
    DWORD rc;
    if (!Svc_IsInstalled()) return;
    if (MessageBoxW(owner, L"Windows 서비스로 실행될 때도 이 인증서를 쓰려면 관리자 권한으로 복사해야 합니다.\n지금 복사하시겠습니까?",
                    APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    if (!RunElevated(owner, L"/svc-cert", &rc)) return;
    if (rc == RC_OK) { LogMsg(LOG_SYS, 0, L"서비스용으로 FTPS 인증서를 복사했습니다."); Eng_Reload(TRUE); }
    else MessageBoxW(owner, L"인증서를 복사하지 못했습니다. (개인 키를 내보낼 수 없는 인증서일 수 있습니다)", APP_TITLE, MB_ICONWARNING);
}

BOOL Svc_IsRunning(void)
{
    return QueryState() == SERVICE_RUNNING;
}

/* 서비스가 멈춰 있으면 시작하고 RUNNING 이 될 때까지 기다린다 (ms). 이미 돌고 있으면 바로 TRUE */
BOOL Svc_StartAndWait(DWORD ms)
{
    SC_HANDLE scm, svc;
    SERVICE_STATUS ss;
    DWORD t0 = GetTickCount();
    BOOL  ok = FALSE;

    scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return FALSE;
    svc = OpenServiceW(scm, SVC_NAME, SERVICE_START | SERVICE_QUERY_STATUS);
    if (svc) {
        if (QueryServiceStatus(svc, &ss) && ss.dwCurrentState == SERVICE_STOPPED) {
            if (!StartServiceW(svc, 0, NULL))
                LogMsg(LOG_ERR, 0, L"서비스를 시작하지 못했습니다 (오류 %u).", GetLastError());
        }
        while (QueryServiceStatus(svc, &ss)) {
            if (ss.dwCurrentState == SERVICE_RUNNING) { ok = TRUE; break; }
            if (ss.dwCurrentState == SERVICE_STOPPED && GetTickCount() - t0 > 3000) break;   /* 시작 실패 */
            if (GetTickCount() - t0 > ms) break;
            Sleep(250);
        }
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return ok;
}
