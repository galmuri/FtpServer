/*
 * tls.h - Schannel(SSPI) 기반 TLS 서버 측 래퍼 (FTPS 용)
 */
#pragma once
#include "common.h"

#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#include <security.h>
#include <schannel.h>

#define TLS_SUBJECT     L"CN=PersonalFtpServer"
#define TLS_KEY_CONTAINER L"PersonalFtpServer-TLS"

typedef struct {
    CredHandle cred; CtxtHandle ctx;
    BOOL    ctxValid;       /* 컨텍스트 생성됨 */
    BOOL    active;         /* 핸드셰이크 완료 */
    BOOL    closed;         /* close_notify 수신 */
    SecPkgContext_StreamSizes sizes;
    char   *in;             /* 수신한 암호문 */
    int     inLen, inCap;
    char   *plain;          /* 복호화된 평문 (아직 안 읽은 것) */
    int     plainLen, plainOff;
    char   *out;            /* 암호화 출력 버퍼 */
    BOOL    tls13;          /* TLS 1.3 으로 연결됨 */
} TLSCONN;

/* 서버 전역 (인증서 + 자격 증명) */
BOOL Tls_InitServer(void);                 /* 설정의 인증서로 자격 증명 준비 (없으면 자체 서명 생성) */
void Tls_CleanupServer(BOOL force);
BOOL Tls_IsReady(void);
BOOL Tls_Os13(void);                       /* 이 Windows 가 서버 TLS 1.3 을 지원하는지 */
BOOL Tls_CreateSelfSigned(int years);           /* 새 자체 서명 인증서 생성 → 설정에 저장 → 재로드 */
BOOL Tls_SelectCertificate(HWND owner);    /* Windows 인증서 저장소에서 선택 → 설정에 저장 → 재로드 */
void Tls_DescribeCert(WCHAR *out, int cch);
BOOL Tls_CopyCertToMachine(void);            /* 서비스용: 인증서+키를 로컬 컴퓨터 저장소로 (관리자) */

/* 연결 단위 */
BOOL Tls_Accept(SOCKET s, TLSCONN *t, const char *pre, int preLen, DWORD timeoutMs, volatile LONG *cancel);
BOOL Tls_Send(SOCKET s, TLSCONN *t, const char *p, int n);
int  Tls_Recv(SOCKET s, TLSCONN *t, char *buf, int max);   /* >0 바이트, 0 종료, <0 오류 */
BOOL Tls_Pending(const TLSCONN *t);        /* select 없이 읽을 수 있는 데이터가 있음 */
void Tls_Close(SOCKET s, TLSCONN *t, BOOL notify);
void Tls_ConnInfo(TLSCONN *t, WCHAR *out, int cch);
