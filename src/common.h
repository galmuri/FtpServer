/*
 * common.h - 개인용 FTP 서버 (Win32 API / Winsock2, C)
 * VS2015, Unicode 빌드
 */
#pragma once

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601        /* Windows 7 이상 */
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef _WINSOCK_DEPRECATED_NO_WARNINGS
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#endif

#include <winsock2.h>              /* windows.h 보다 먼저 */
#include <ws2tcpip.h>
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>
#include <wincrypt.h>
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "resource.h"

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

/* ------------------------------------------------------------------ */
#define APP_TITLE        L"개인용 FTP 서버"
#define APP_VERSION      L"1.5"
#define APP_CLASS        L"PersonalFtpServerWnd"
#define APP_MUTEX        L"PersonalFtpServer_SingleInstance"
#define RUN_KEY_NAME     L"PersonalFtpServer"

#define MAX_USERS        64
#define MAX_GROUPS       16
#define MAX_VPATHS       16        /* 가상 경로 (Serv-U Virtual Path) */
#define HOME_VAR         L"%HOME%"
#define GROUP_FLAG       0x4000    /* 트리/페이지에서 그룹 인덱스 표시 (idx | GROUP_FLAG) */
#define IS_GROUP_IDX(i)  ((i) >= 0 && ((i) & GROUP_FLAG))
#define GIDX(i)          ((i) & ~GROUP_FLAG)
#define USER_VAR         L"%USER%" /* 홈·규칙 경로에서 사용자 이름으로 바뀜 */
#define MAX_DIRS         32
#define MAX_IPRULES      32
#define NAME_LEN         64
#define RULE_LEN         64
#define VPATH_LEN        1024      /* 가상/실제 경로 작업 버퍼 */

/* 디렉터리 접근 권한 (Serv-U 6.x 와 같은 구성) */
#define P_FREAD          0x0001    /* 파일 읽기(다운로드)        */
#define P_FWRITE         0x0002    /* 파일 쓰기(업로드)          */
#define P_FAPPEND        0x0004    /* 파일 추가(이어올리기)      */
#define P_FDELETE        0x0008    /* 파일 삭제/이름변경/덮어쓰기 */
#define P_DLIST          0x0010    /* 디렉터리 목록              */
#define P_DCREATE        0x0020    /* 디렉터리 생성              */
#define P_DREMOVE        0x0040    /* 디렉터리 제거              */
#define P_INHERIT        0x0080    /* 하위 디렉터리 상속         */
#define P_FULL           (P_FREAD|P_FWRITE|P_FAPPEND|P_FDELETE|P_DLIST|P_DCREATE|P_DREMOVE|P_INHERIT)
#define P_READONLY       (P_FREAD|P_DLIST|P_INHERIT)

/* 로그 종류 */
#define LOG_SYS          0
#define LOG_CMD          1
#define LOG_REPLY        2
#define LOG_SEC          3
#define LOG_ERR          4
#define LOG_XFER         5

/* 사용자 정의 메시지 */
#define WM_APP_LOG       (WM_APP + 1)   /* wParam=kind, lParam=WCHAR*(malloc) */
#define WM_APP_STATE     (WM_APP + 2)   /* 서버 시작/정지 상태 변경 */
#define WM_APP_TRAY      (WM_APP + 3)
#define WM_APP_SHOW      (WM_APP + 4)

typedef struct {
    WCHAR path[MAX_PATH];           /* Windows 실제 경로 (끝 '\' 없음, 드라이브 루트 제외) */
    DWORD perm;
} DIRACCESS;

typedef struct {
    WCHAR rule[RULE_LEN];           /* 예) 192.168.1.*  10.8.0.1-50  * */
    BOOL  allow;
} IPRULE;

/* 사용자 계정. 그룹도 같은 구조체를 씀 (비밀번호·비활성·group 필드는 사용 안 함) */
typedef struct {
    WCHAR name[NAME_LEN];
    WCHAR group[NAME_LEN];          /* 소속 그룹 이름 (비면 없음) */
    char  passSalt[33];             /* hex, 비어 있으면 비밀번호 없음(아무거나 허용) */
    char  passHash[65];             /* SHA-256 hex */
    WCHAR home[MAX_PATH];
    BOOL  disabled;
    int   maxSessions;              /* 0 = 무제한 */
    int   idleMin;                  /* 0 = 서버 설정 사용 */
    int   dlLimitKB;                /* 0 = 무제한 (KB/s) */
    int   ulLimitKB;
    int   nDir;
    DIRACCESS dir[MAX_DIRS];
    int   nIp;
    IPRULE ip[MAX_IPRULES];
} USERACCT;

/* 가상 경로: 실제 폴더 phys 를 map 폴더 아래 name 이라는 이름으로 보이게 함.
   map 에는 %HOME%(사용자 홈), %USER% 사용 가능. 예) H:\ → %HOME% 아래 "(1)" */
typedef struct {
    WCHAR phys[MAX_PATH];
    WCHAR map[MAX_PATH];
    WCHAR name[NAME_LEN];
} VPATHDEF;

typedef struct {
    int   port;
    WCHAR bindIp[64];               /* 비어 있으면 모든 IP */
    int   pasvMin, pasvMax;
    WCHAR pasvIp[128];              /* 외부(공인) IP 또는 DDNS 호스트, 비어 있으면 자동 */
    int   maxSessions;
    int   idleMin;
    BOOL  utf8;
    BOOL  showHidden;
    WCHAR welcome[256];
    WCHAR signonFile[MAX_PATH];     /* 로그인 메시지 파일 (Serv-U 변수), 비면 사용 안 함 */
    WCHAR rootDir[MAX_PATH];        /* 새 사용자 기본 홈 (D:\ftp) */
    BOOL  autoStart;
    BOOL  startMinimized;
    BOOL  runAtLogon;
    BOOL  logToFile;
    int   logMaxMB;                 /* 하루 로그 파일 최대 크기(MB), 0 = 제한 없음 */
    int   logKeepDays;              /* 이 날수보다 오래된 로그 파일 자동 삭제, 0 = 보관 */
    int   hammerFails;              /* 로그인 실패 n회 → 차단, 0 = 사용 안 함 */
    int   hammerBanMin;
    BOOL  logShowCmd, logShowReply; /* 로그 화면 표시 옵션 */
    BOOL  tlsEnable;                /* FTPS (AUTH TLS) 허용 */
    BOOL  tlsRequire;               /* 암호화 연결만 허용 */
    WCHAR tlsCert[48];              /* 인증서 SHA-1 지문 (hex 40자), 비면 자체 서명 자동 생성 */
    int   tlsYears;                 /* 자체 서명 인증서 유효기간(년) */
    int   tlsVersion;               /* 허용 TLS: 0 = 1.2 이상(1.2+1.3), 1 = 1.3만, 2 = 1.2만 */
    BOOL  geoEnable;                /* 국가별 접속 차단 사용 */
    BOOL  geoAuto;                  /* 국가 목록 자동 갱신 */
    WCHAR geoAllow[128];            /* 허용 국가 (두 글자 코드, 쉼표 구분). 비면 제한 없음 */
    WCHAR geoDeny[128];             /* 차단 국가 */
    int   nUsers;
    USERACCT users[MAX_USERS];
    int   nGroups;
    USERACCT groups[MAX_GROUPS];
    int   nVPaths;
    VPATHDEF vpaths[MAX_VPATHS];
} CONFIG;

/* 세션 정보 (UI 표시용 스냅샷) */
typedef struct {
    DWORD id;
    WCHAR user[NAME_LEN];
    WCHAR ip[32];
    SYSTEMTIME connected;
    DWORD idleSec;
    WCHAR lastCmd[128];
    WCHAR status[256];
} SESSINFO;

/* ------------------------------------------------------------------ */
/* 전역 (util.c) */
extern HINSTANCE        g_hInst;
extern HWND             g_hMain;
extern CONFIG           g_cfg;
extern CRITICAL_SECTION g_cfgLock;
extern WCHAR            g_exeDir[MAX_PATH];
extern WCHAR            g_iniPath[MAX_PATH];

/* util.c */
void  Util_Init(void);
void  LogMsg(int kind, DWORD sid, const WCHAR *fmt, ...);
void  TrimW(WCHAR *s);
void  NormalizeDirPath(WCHAR *p);
void  ExpandUserVar(const WCHAR *in, const WCHAR *user, WCHAR *out, int cch);
BOOL  WCpy(WCHAR *d, size_t cch, const WCHAR *s);           /* 안전 복사 (항상 \0, 넘치면 잘림·FALSE) */
BOOL  WCat(WCHAR *d, size_t cch, const WCHAR *s);           /* 안전 붙이기 */
/* 배열 전용 (포인터에 쓰면 크기가 틀림 → 포인터는 WCpy 에 크기를 직접) */
#define WCPY(a, s)  WCpy((a), sizeof(a) / sizeof((a)[0]), (s))
#define WCAT(a, s)  WCat((a), sizeof(a) / sizeof((a)[0]), (s))
void  FixGroupBoxes(HWND parent);                           /* 그룹 상자가 안쪽 컨트롤을 덮어 그리지 않게 */
void  ExeRelToFull(const WCHAR *in, WCHAR *out, int cch);   /* 실행 폴더 기준 상대 경로 → 전체 */
void  FullToExeRel(const WCHAR *in, WCHAR *out, int cch);   /* 실행 폴더 안이면 상대 경로로 */
BOOL  DirExists(const WCHAR *p);
BOOL  EnsureDir(const WCHAR *p);
BOOL  IsPrivateIp(DWORD ipNet);
void  FormatIp(DWORD ipNet, WCHAR *out, int cch);
BOOL  IpRuleValid(const WCHAR *rule);
BOOL  IpRuleMatch(const WCHAR *rule, DWORD ipNet);
BOOL  IpRulesAllow(const IPRULE *r, int n, DWORD ipNet);
void  FormatBytes(ULONGLONG v, WCHAR *out, int cch);
void  PermToString(DWORD perm, WCHAR *out, int cch);
BOOL  BrowseFolder(HWND owner, const WCHAR *title, WCHAR *path);

/* config.c */
void  Config_Defaults(CONFIG *c);
void  Config_DefaultUser(USERACCT *u, const WCHAR *name, const WCHAR *home);
void  Config_Load(void);            /* 설정 파일이 없으면 g_firstRun = TRUE (저장은 안 함) */
extern BOOL g_firstRun;
BOOL  Setup_EnsureGreeting(void);   /* setup.c: Greeting.txt 없으면 예제 생성 */
BOOL  Setup_Run(HWND owner);         /* setup.c: 처음 설정 (예제 구성) */

/* service.c: Windows 서비스 모드 */
extern BOOL g_serviceMode;
int   Svc_RunAsService(void);
BOOL  Svc_HandleAdminArgs(const WCHAR *cmdLine, int *rc);
BOOL  Svc_IsInstalled(void);
void  Svc_Describe(WCHAR *out, int cch, BOOL *installed);   /* 등록·실행 상태 설명 */
BOOL  Svc_Apply(HWND owner, BOOL want);     /* 체크 상태에 맞게 등록/해제 (UAC) */
void  Svc_OfferCertSync(HWND owner);
BOOL  Svc_IsRunning(void);
BOOL  Svc_StartAndWait(DWORD ms);   /* 서비스가 멈춰 있으면 시작하고 RUNNING 까지 기다림 */
/* 서비스 안쪽 (ipc.c 의 요청 처리기가 호출) */
BOOL  Svc_EngStart(void);
void  Svc_EngStop(void);
void  Svc_EngReload(BOOL forceTls);

/* ipc.c: 서비스(엔진) ↔ 관리 창 통신 */
extern BOOL g_remote;               /* 관리 창이 서비스에 연결되어 있음 */
extern BOOL g_logNoFile;            /* 이 프로세스는 로그 파일을 쓰지 않음 (서비스가 기록) */
void  Ipc_InitLog(void);
void  Ipc_LogAdd(int kind, DWORD sid, const WCHAR *line);
BOOL  Ipc_ServerStart(HANDLE stopEvt);
void  Ipc_ServerStop(void);
BOOL  Eng_Sync(void);               /* 서비스 등록 상태에 맞춰 연결/직접 실행 전환 */
void  Eng_Shutdown(void);
BOOL  Eng_Connected(void);
BOOL  Eng_IsRunning(void);
int   Eng_SessionCount(void);
BOOL  Eng_TlsReady(void);
void  Eng_GetStats(LONG *conn, LONG *logins, LONGLONG *down, LONGLONG *up, DWORD *uptimeSec);
int   Eng_Snapshot(SESSINFO *out, int max);
void  Eng_Kick(DWORD sid);
BOOL  Eng_Start(void);
void  Eng_Stop(void);
BOOL  Eng_Reload(BOOL forceTls);
/* 국가별 접속 차단 (geo.c, geoui.c) */
typedef struct { DWORD ip; DWORD blocked; DWORD count; WCHAR cc[4]; FILETIME last; } GEOREC;   /* ip = 네트워크 바이트 순서 */
int   Geo_Snapshot(GEOREC *out, int max);
void  Geo_ClearRecords(void);
int   Eng_GeoRecords(GEOREC *out, int max, BOOL clear);   /* 서비스 연결 중이면 서비스에서 */
const WCHAR *Geo_CountryName(const WCHAR *cc);
BOOL  GeoPick_Run(HWND owner, const WCHAR *title, WCHAR *list, int cch);
void  GeoRec_Show(HWND owner);
void  SettingsPage_AddCountry(BOOL deny, const WCHAR *cc);
void  Geo_Start(void);
void  Geo_Stop(void);
BOOL  Geo_Reload(void);
void  Geo_UpdateNow(void);
BOOL  Geo_IsBlocked(DWORD ipNet, WCHAR cc[3]);
LONG  Geo_BlockedCount(void);
void  Geo_Status(WCHAR *out, int cch);
void  Eng_GeoStatus(BOOL update, WCHAR *out, int cch);   /* 서비스 연결 중이면 서비스에서 */

/* pages.c: 가상 경로 입력 창 (보일 이름 / 실제 경로 / 연결 위치). fixedMap 이면 연결 위치 숨김 */
BOOL  Vp_EditDialog(HWND owner, VPATHDEF *d, BOOL fixedMap);
BOOL  Config_Save(void);
void  Config_SetPassword(USERACCT *u, const WCHAR *pw);
BOOL  Config_CheckPassword(const USERACCT *u, const WCHAR *pw);
BOOL  Config_HasPassword(const USERACCT *u);
int   Config_FindUser(const WCHAR *name);   /* 잠금 상태에서 호출 */
int   Config_FindGroup(const WCHAR *name);  /* 잠금 상태에서 호출 */
void  Config_ApplyRunAtLogon(BOOL on);

/* server.c */
BOOL  Server_Start(void);
void  Server_Stop(void);
BOOL  Server_IsRunning(void);
int   Server_SessionCount(void);
int   Server_Snapshot(SESSINFO *out, int max);
void  Server_Kick(DWORD sid);
WCHAR *Server_BuildSignon(const WCHAR *file, const WCHAR *user, const WCHAR *ip);  /* free() */
void  Server_GetStats(LONG *conn, LONG *logins, LONGLONG *down, LONGLONG *up, DWORD *uptimeSec);

/* main.c (UI 공용) */
void  Main_RebuildUserTree(int selectIdx);   /* -2 = '사용자' 노드, -3 = '그룹' 노드 선택, 그룹은 idx|GROUP_FLAG */
void  Main_UpdateUserItem(int idx);
void  Main_SelectUser(int idx);
int   Main_SelectedUser(void);
HWND  Main_CurrentPageWnd(void);
HFONT Main_GetFont(void);
HFONT Main_GetMonoFont(void);
HFONT Main_GetTitleFont(void);
void  Main_OpenRoot(void);
void  Main_OpenLogDir(void);
void  Main_StartServer(void);
void  Main_StopServer(void);

/* pages.c */
enum { PAGE_SERVER, PAGE_SETTINGS, PAGE_USERS, PAGE_USER, PAGE_SESSIONS, PAGE_LOG, PAGE_COUNT };
HWND  Pages_Create(int page, HWND parent);
BOOL  Pages_IsDirty(int page);
BOOL  Pages_Apply(int page);
void  Pages_Revert(int page);
void  Pages_Layout(int page, HWND hPage);
void  UserPage_Load(int idx);
void  UsersPage_SetMode(BOOL groups);
void  UsersPage_Refresh(void);
int   UsersPage_Selected(void);
void  Users_New(HWND owner, BOOL group);
void  Users_Copy(HWND owner, int idx);
void  Users_Delete(HWND owner, int idx);
void  ServerPage_Update(void);
void  SessionsPage_Refresh(void);
void  SettingsPage_Load(void);
void  LogPage_Append(int kind, const WCHAR *line);
/* 로그 화면 반영 대기열: 로그를 쓰는 쪽은 넣기만 하고, 화면은 100ms 타이머로 묶어서 반영 (입력이 밀리지 않게) */
typedef struct { int kind; WCHAR *text; } LOGENT;
void  Log_UiPush(int kind, WCHAR *ownedText);               /* text 는 malloc 한 것, 소유권이 넘어감 */
int   Log_UiPop(LOGENT *out, int max, int *dropped);        /* 꺼낸 text 는 호출한 쪽이 free */
void  LogPage_AppendMany(const LOGENT *e, int n, int dropped);
void  Main_GetSpeed(ULONGLONG *downBps, ULONGLONG *upBps);  /* 최근 1초 전송 속도 (바이트/초) */
BOOL  InputBox(HWND owner, const WCHAR *title, const WCHAR *label, WCHAR *buf, int cch);
