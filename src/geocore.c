/*
 * geocore.c - gzip(inflate) / DB-IP CSV / 이진 탐색  (표준 C 만 사용)
 * inflate 는 RFC 1951 의 표준 방식(canonical Huffman 개수 표)으로 직접 작성.
 */
#include "geocore.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* inflate                                                             */
#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define FIXLCODES 288

typedef struct {
    const uint8_t *in; size_t inLen, inPos;
    uint32_t bitbuf; int bitcnt;
    uint8_t *out; size_t outLen, outCap, maxOut;
    int err;
} IS;

typedef struct { short count[MAXBITS + 1]; short symbol[FIXLCODES]; } HUF;

static int GetBits(IS *s, int need)
{
    uint32_t v = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->inPos >= s->inLen) { s->err = 1; return 0; }
        v |= (uint32_t)s->in[s->inPos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> need;
    s->bitcnt -= need;
    return (int)(v & ((1u << need) - 1));
}

static int PutByte(IS *s, uint8_t b)
{
    if (s->outLen >= s->outCap) {
        size_t nc = s->outCap ? s->outCap * 2 : 1 << 20;
        uint8_t *p;
        if (nc > s->maxOut) nc = s->maxOut;
        if (s->outLen >= nc) { s->err = 2; return -1; }
        p = (uint8_t *)realloc(s->out, nc);
        if (!p) { s->err = 3; return -1; }
        s->out = p; s->outCap = nc;
    }
    s->out[s->outLen++] = b;
    return 0;
}

/* 길이 표로 허프만 표 작성. 0 = 완전, 양수 = 불완전(허용하지 않음), 음수 = 초과 */
static int Construct(HUF *h, const short *length, int n)
{
    int sym, len, left;
    short offs[MAXBITS + 1];
    for (len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (sym = 0; sym < n; sym++) h->count[length[sym]]++;
    if (h->count[0] == n) return 0;
    left = 1;
    for (len = 1; len <= MAXBITS; len++) {
        left <<= 1;
        left -= h->count[len];
        if (left < 0) return left;
    }
    offs[1] = 0;
    for (len = 1; len < MAXBITS; len++) offs[len + 1] = (short)(offs[len] + h->count[len]);
    for (sym = 0; sym < n; sym++)
        if (length[sym] != 0) h->symbol[offs[length[sym]]++] = (short)sym;
    return left;
}

static int Decode(IS *s, const HUF *h)
{
    int len, code = 0, first = 0, count, index = 0;
    for (len = 1; len <= MAXBITS; len++) {
        code |= GetBits(s, 1);
        if (s->err) return -1;
        count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

static const short LBASE[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const short LEXT[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const short DBASE[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const short DEXT[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int Codes(IS *s, const HUF *lc, const HUF *dc)
{
    int sym, len, dist;
    for (;;) {
        sym = Decode(s, lc);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) {
            if (PutByte(s, (uint8_t)sym)) return -1;
        } else if (sym == 256) {
            return 0;
        } else {
            sym -= 257;
            if (sym >= 29) return -1;
            len = LBASE[sym] + GetBits(s, LEXT[sym]);
            sym = Decode(s, dc);
            if (sym < 0 || sym >= 30 || s->err) return -1;
            dist = DBASE[sym] + GetBits(s, DEXT[sym]);
            if (s->err || (size_t)dist > s->outLen) return -1;
            while (len--) {
                if (PutByte(s, s->out[s->outLen - (size_t)dist])) return -1;
            }
        }
    }
}

static int Stored(IS *s)
{
    unsigned len, nlen;
    s->bitbuf = 0; s->bitcnt = 0;
    if (s->inPos + 4 > s->inLen) return -1;
    len  = s->in[s->inPos] | (s->in[s->inPos + 1] << 8);
    nlen = s->in[s->inPos + 2] | (s->in[s->inPos + 3] << 8);
    s->inPos += 4;
    if (len != (~nlen & 0xFFFF)) return -1;
    if (s->inPos + len > s->inLen) return -1;
    while (len--) if (PutByte(s, s->in[s->inPos++])) return -1;
    return 0;
}

static int Fixed(IS *s)
{
    static HUF lc, dc;
    static int built;
    if (!built) {
        short lengths[FIXLCODES];
        int sym;
        for (sym = 0; sym < 144; sym++) lengths[sym] = 8;
        for (; sym < 256; sym++) lengths[sym] = 9;
        for (; sym < 280; sym++) lengths[sym] = 7;
        for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
        Construct(&lc, lengths, FIXLCODES);
        for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
        Construct(&dc, lengths, MAXDCODES);
        built = 1;
    }
    return Codes(s, &lc, &dc);
}

static int Dynamic(IS *s)
{
    static const short ORDER[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int nlen, ndist, ncode, index, err, symbol, len;
    short lengths[MAXLCODES + MAXDCODES];
    HUF lc, dc;

    nlen = GetBits(s, 5) + 257;
    ndist = GetBits(s, 5) + 1;
    ncode = GetBits(s, 4) + 4;
    if (s->err || nlen > MAXLCODES || ndist > MAXDCODES) return -1;
    for (index = 0; index < ncode; index++) lengths[ORDER[index]] = (short)GetBits(s, 3);
    for (; index < 19; index++) lengths[ORDER[index]] = 0;
    if (s->err) return -1;
    err = Construct(&lc, lengths, 19);
    if (err != 0) return -1;
    index = 0;
    while (index < nlen + ndist) {
        symbol = Decode(s, &lc);
        if (symbol < 0 || s->err) return -1;
        if (symbol < 16) {
            lengths[index++] = (short)symbol;
        } else {
            len = 0;
            if (symbol == 16) {
                if (index == 0) return -1;
                len = lengths[index - 1];
                symbol = 3 + GetBits(s, 2);
            } else if (symbol == 17) {
                symbol = 3 + GetBits(s, 3);
            } else {
                symbol = 11 + GetBits(s, 7);
            }
            if (s->err || index + symbol > nlen + ndist) return -1;
            while (symbol--) lengths[index++] = (short)len;
        }
    }
    if (lengths[256] == 0) return -1;
    err = Construct(&lc, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) return -1;
    err = Construct(&dc, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) return -1;
    return Codes(s, &lc, &dc);
}

int GeoCore_Gunzip(const uint8_t *in, size_t inLen, uint8_t **out, size_t *outLen, size_t maxOut)
{
    IS s;
    size_t p = 10;
    int last, type, r = 0;
    uint8_t flg;

    *out = NULL; *outLen = 0;
    if (inLen < 18 || in[0] != 0x1f || in[1] != 0x8b || in[2] != 8) return 1;
    flg = in[3];
    if (flg & 4) { if (p + 2 > inLen) return 1; p += 2 + (size_t)(in[p] | (in[p + 1] << 8)); }
    if (flg & 8) { while (p < inLen && in[p]) p++; p++; }
    if (flg & 16) { while (p < inLen && in[p]) p++; p++; }
    if (flg & 2) p += 2;
    if (p >= inLen) return 1;

    memset(&s, 0, sizeof(s));
    s.in = in; s.inLen = inLen; s.inPos = p; s.maxOut = maxOut;
    do {
        last = GetBits(&s, 1);
        type = GetBits(&s, 2);
        if (s.err) { r = 2; break; }
        if (type == 0) r = Stored(&s);
        else if (type == 1) r = Fixed(&s);
        else if (type == 2) r = Dynamic(&s);
        else r = -1;
        if (r) { r = 3; break; }
    } while (!last);
    if (r) { free(s.out); return r; }
    *out = s.out; *outLen = s.outLen;
    if (!s.out) return 4;
    return 0;
}

/* ------------------------------------------------------------------ */
/* CSV                                                                 */
static int ParseIp(const char **pp, const char *end, uint32_t *ip)
{
    const char *p = *pp;
    uint32_t v = 0;
    int part;
    for (part = 0; part < 4; part++) {
        unsigned n = 0, digits = 0;
        while (p < end && *p >= '0' && *p <= '9') { n = n * 10 + (unsigned)(*p - '0'); p++; digits++; if (digits > 3) return 0; }
        if (!digits || n > 255) return 0;
        v = (v << 8) | n;
        if (part < 3) { if (p >= end || *p != '.') return 0; p++; }
    }
    *ip = v; *pp = p;
    return 1;
}

static int CmpR(const void *a, const void *b)
{
    const GEORANGE *x = (const GEORANGE *)a, *y = (const GEORANGE *)b;
    return x->s < y->s ? -1 : (x->s > y->s ? 1 : 0);
}

int GeoCore_ParseCsv(const char *txt, size_t n, GEODB *db)
{
    const char *p = txt, *end = txt + n;
    size_t cap = 1 << 18, cnt = 0, i;
    GEORANGE *r = (GEORANGE *)malloc(cap * sizeof(GEORANGE));
    int sorted = 1;

    db->r = NULL; db->n = 0;
    if (!r) return 1;
    while (p < end) {
        const char *ls = p, *le = p;
        uint32_t a, b;
        char c0, c1;
        while (le < end && *le != '\n') le++;
        p = le < end ? le + 1 : le;
        while (le > ls && (le[-1] == '\r' || le[-1] == ' ')) le--;
        if (le - ls < 12) continue;
        {
            const char *q = ls;
            if (*q == '"') q++;
            if (!ParseIp(&q, le, &a)) continue;               /* IPv6, 머리글 등은 건너뜀 */
            if (q >= le) continue;
            if (*q == '"') q++;
            if (q >= le || *q != ',') continue;
            q++;
            if (q < le && *q == '"') q++;
            if (!ParseIp(&q, le, &b)) continue;
            if (q < le && *q == '"') q++;
            if (q >= le || *q != ',') continue;
            q++;
            if (q < le && *q == '"') q++;
            if (le - q < 2) continue;
            c0 = q[0]; c1 = q[1];
            if (c0 >= 'a' && c0 <= 'z') c0 = (char)(c0 - 32);
            if (c1 >= 'a' && c1 <= 'z') c1 = (char)(c1 - 32);
            if (c0 < 'A' || c0 > 'Z' || c1 < 'A' || c1 > 'Z') continue;
            if (c0 == 'Z' && c1 == 'Z') continue;             /* 국가 모름 */
            if (b < a) continue;
        }
        if (cnt == cap) {
            GEORANGE *nr;
            cap *= 2;
            nr = (GEORANGE *)realloc(r, cap * sizeof(GEORANGE));
            if (!nr) { free(r); return 1; }
            r = nr;
        }
        if (cnt && a < r[cnt - 1].s) sorted = 0;
        r[cnt].s = a; r[cnt].e = b; r[cnt].cc = GEO_CC(c0, c1);
        cnt++;
    }
    if (!cnt) { free(r); return 2; }
    if (!sorted) qsort(r, cnt, sizeof(GEORANGE), CmpR);
    (void)i;
    db->r = r; db->n = cnt;
    return 0;
}

uint16_t GeoCore_Lookup(const GEODB *db, uint32_t ip)
{
    size_t lo = 0, hi = db->n;
    if (!db->n) return 0;
    while (lo < hi) {                                           /* ip 이하인 마지막 시작 위치 */
        size_t mid = lo + (hi - lo) / 2;
        if (db->r[mid].s <= ip) lo = mid + 1; else hi = mid;
    }
    if (lo == 0) return 0;
    lo--;
    return (ip <= db->r[lo].e) ? db->r[lo].cc : 0;
}

void GeoCore_Free(GEODB *db)
{
    free(db->r);
    db->r = NULL; db->n = 0;
}
