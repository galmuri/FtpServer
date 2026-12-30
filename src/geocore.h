/*
 * geocore.h - 국가별 접속 차단용 핵심 로직 (Windows 에 의존하지 않음)
 *   gzip 해제(자체 inflate), DB-IP Lite country CSV 파싱, IPv4 이진 탐색
 */
#ifndef GEOCORE_H
#define GEOCORE_H
#include <stddef.h>
#include <stdint.h>

typedef struct { uint32_t s, e; uint16_t cc; } GEORANGE;     /* IPv4 (호스트 바이트 순서) 범위와 국가(두 글자) */
typedef struct { GEORANGE *r; size_t n; } GEODB;

/* gzip 메모리 해제. 0 = 성공. *out 은 free() 로 해제. maxOut 초과 시 실패 */
int      GeoCore_Gunzip(const uint8_t *in, size_t inLen, uint8_t **out, size_t *outLen, size_t maxOut);
/* "시작IP,끝IP,국가" 줄들을 파싱 (IPv6 줄·ZZ 는 건너뜀). 0 = 성공(범위 1개 이상) */
int      GeoCore_ParseCsv(const char *txt, size_t n, GEODB *db);
/* 국가 코드(두 글자 packed) 또는 0 */
uint16_t GeoCore_Lookup(const GEODB *db, uint32_t ip);
void     GeoCore_Free(GEODB *db);
#define  GEO_CC(a, b)  ((uint16_t)((((unsigned)(a)) << 8) | ((unsigned)(b))))

#endif
