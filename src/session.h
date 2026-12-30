/*
 * session.h - FTP 세션 구조체 (server.c / session.c 내부용)
 */
#pragma once
#include "common.h"
#include "tls.h"

typedef struct SESSION {
    struct SESSION *next;
    DWORD   id;
    SOCKET  ctrl;
    SOCKET  data;                   /* 열린 데이터 연결 */
    SOCKET  pasvSock;               /* PASV 대기 소켓 */
    struct sockaddr_in peer;        /* 클라이언트 주소 */
    struct sockaddr_in local;       /* 제어 연결의 서버측 주소 */
    struct sockaddr_in portAddr;    /* PORT/EPRT 주소 */
    BOOL    havePort;
    HANDLE  hThread;
    volatile LONG kick;

    /* 로그인 상태 */
    BOOL    loggedIn;
    WCHAR   userName[NAME_LEN];
    USERACCT user;                  /* 로그인 시점 사용자 설정 복사본 (%USER% 치환, 그룹 제한 반영) */
    WCHAR   groupName[NAME_LEN];    /* 소속 그룹 (없으면 빈 문자열) */
    DIRACCESS effDir[MAX_DIRS * 2]; /* 실제 적용 규칙: 사용자 규칙 → 그룹 규칙 순 */
    BOOL    effAuto[MAX_DIRS * 2];  /* 경로에 %USER% 가 있던 규칙 → 첫 접속 때 폴더 자동 생성 */
    int     nEffDir;
    int     nVp;                    /* 이 사용자에게 보이는 가상 경로 (로그인 시 계산) */
    WCHAR   vpLog[MAX_VPATHS][MAX_PATH];   /* 보이는 위치 (홈 안의 논리 경로, 예: D:\ftp\(1)) */
    WCHAR   vpPhys[MAX_VPATHS][MAX_PATH];  /* 실제 경로 (예: H:\) */
    WCHAR   cwd[VPATH_LEN];         /* 가상 경로 ("/" 기준) */
    BOOL    utf8;
    BOOL    utf8Neg;                /* 클라이언트가 OPTS UTF8 을 보냈음 (문자셋 합의됨) */
    LONGLONG restOffset;
    WCHAR   rnfr[VPATH_LEN];
    BOOL    haveRnfr;
    BOOL    rnfrIsDir;
    int     loginFails;

    /* 접속 시점에 복사한 서버 설정 */
    int     pasvMin, pasvMax;
    DWORD   pasvIpNet;              /* 0 = 제어 연결 로컬 IP 사용 */
    BOOL    showHidden;
    int     serverIdleMin;
    int     serverMaxPerUser;

    /* UI 표시용 상태 (g_sessLock 으로 보호) */
    SYSTEMTIME connectTime;
    volatile DWORD lastActTick;
    WCHAR   lastCmd[128];
    WCHAR   xferName[128];
    volatile BOOL xferring;
    BOOL    xferUpload;
    volatile LONGLONG xferBytes;
    DWORD   xferStartTick;

    /* FTPS (명시적 TLS) */
    BOOL    tlsEnabled;             /* 접속 시점: FTPS 사용 가능 */
    BOOL    tlsRequired;            /* 접속 시점: 암호화 필수 */
    BOOL    protP;                  /* PROT P: 데이터 연결도 암호화 */
    TLSCONN ctlTls;                 /* 제어 연결 TLS (AUTH TLS 후 active) */
    TLSCONN dataTls;                /* 현재 데이터 연결 TLS */

    /* 제어 연결 수신 버퍼 */
    char    rbuf[8192];
    int     rlen;
} SESSION;

extern CRITICAL_SECTION g_sessLock;
extern volatile LONG    g_stopping;
extern volatile LONGLONG g_statDown, g_statUp;
extern volatile LONG    g_statLogins;
extern volatile LONG    g_statFilesDown, g_statFilesUp;
void   Server_NoteLogin(void);

unsigned __stdcall Session_Thread(void *arg);
int  Server_CountUserSessions(const WCHAR *name, const SESSION *except);
BOOL Hammer_IsBanned(DWORD ipNet);
void Hammer_Fail(DWORD ipNet, DWORD sid);
void Hammer_Ok(DWORD ipNet);
