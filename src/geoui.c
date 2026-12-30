/*
 * geoui.c - 국가 선택 창, 접속 기록(국가별) 창
 */
#include "common.h"
#include "resource.h"

typedef struct { const WCHAR *cc; const WCHAR *name; } CNAME;
static const CNAME s_names[] = {
    { L"AD", L"안도라" },
    { L"AE", L"아랍에미리트" },
    { L"AF", L"아프가니스탄" },
    { L"AG", L"앤티가 바부다" },
    { L"AI", L"앵귈라" },
    { L"AL", L"알바니아" },
    { L"AM", L"아르메니아" },
    { L"AO", L"앙골라" },
    { L"AQ", L"남극" },
    { L"AR", L"아르헨티나" },
    { L"AS", L"아메리칸사모아" },
    { L"AT", L"오스트리아" },
    { L"AU", L"호주" },
    { L"AW", L"아루바" },
    { L"AX", L"올란드 제도" },
    { L"AZ", L"아제르바이잔" },
    { L"BA", L"보스니아 헤르체고비나" },
    { L"BB", L"바베이도스" },
    { L"BD", L"방글라데시" },
    { L"BE", L"벨기에" },
    { L"BF", L"부르키나파소" },
    { L"BG", L"불가리아" },
    { L"BH", L"바레인" },
    { L"BI", L"부룬디" },
    { L"BJ", L"베냉" },
    { L"BL", L"생바르텔레미" },
    { L"BM", L"버뮤다" },
    { L"BN", L"브루나이" },
    { L"BO", L"볼리비아" },
    { L"BQ", L"보네르 신트외스타티위스 사바" },
    { L"BR", L"브라질" },
    { L"BS", L"바하마" },
    { L"BT", L"부탄" },
    { L"BV", L"부베섬" },
    { L"BW", L"보츠와나" },
    { L"BY", L"벨라루스" },
    { L"BZ", L"벨리즈" },
    { L"CA", L"캐나다" },
    { L"CC", L"코코스 제도" },
    { L"CD", L"콩고민주공화국" },
    { L"CF", L"중앙아프리카공화국" },
    { L"CG", L"콩고공화국" },
    { L"CH", L"스위스" },
    { L"CI", L"코트디부아르" },
    { L"CK", L"쿡 제도" },
    { L"CL", L"칠레" },
    { L"CM", L"카메룬" },
    { L"CN", L"중국" },
    { L"CO", L"콜롬비아" },
    { L"CR", L"코스타리카" },
    { L"CU", L"쿠바" },
    { L"CV", L"카보베르데" },
    { L"CW", L"퀴라소" },
    { L"CX", L"크리스마스섬" },
    { L"CY", L"키프로스" },
    { L"CZ", L"체코" },
    { L"DE", L"독일" },
    { L"DJ", L"지부티" },
    { L"DK", L"덴마크" },
    { L"DM", L"도미니카연방" },
    { L"DO", L"도미니카공화국" },
    { L"DZ", L"알제리" },
    { L"EC", L"에콰도르" },
    { L"EE", L"에스토니아" },
    { L"EG", L"이집트" },
    { L"EH", L"서사하라" },
    { L"ER", L"에리트레아" },
    { L"ES", L"스페인" },
    { L"ET", L"에티오피아" },
    { L"FI", L"핀란드" },
    { L"FJ", L"피지" },
    { L"FK", L"포클랜드 제도" },
    { L"FM", L"미크로네시아" },
    { L"FO", L"페로 제도" },
    { L"FR", L"프랑스" },
    { L"GA", L"가봉" },
    { L"GB", L"영국" },
    { L"GD", L"그레나다" },
    { L"GE", L"조지아" },
    { L"GF", L"프랑스령 기아나" },
    { L"GG", L"건지" },
    { L"GH", L"가나" },
    { L"GI", L"지브롤터" },
    { L"GL", L"그린란드" },
    { L"GM", L"감비아" },
    { L"GN", L"기니" },
    { L"GP", L"과들루프" },
    { L"GQ", L"적도 기니" },
    { L"GR", L"그리스" },
    { L"GS", L"사우스조지아 사우스샌드위치 제도" },
    { L"GT", L"과테말라" },
    { L"GU", L"괌" },
    { L"GW", L"기니비사우" },
    { L"GY", L"가이아나" },
    { L"HK", L"홍콩" },
    { L"HM", L"허드 맥도널드 제도" },
    { L"HN", L"온두라스" },
    { L"HR", L"크로아티아" },
    { L"HT", L"아이티" },
    { L"HU", L"헝가리" },
    { L"ID", L"인도네시아" },
    { L"IE", L"아일랜드" },
    { L"IL", L"이스라엘" },
    { L"IM", L"맨섬" },
    { L"IN", L"인도" },
    { L"IO", L"영국령 인도양 지역" },
    { L"IQ", L"이라크" },
    { L"IR", L"이란" },
    { L"IS", L"아이슬란드" },
    { L"IT", L"이탈리아" },
    { L"JE", L"저지" },
    { L"JM", L"자메이카" },
    { L"JO", L"요르단" },
    { L"JP", L"일본" },
    { L"KE", L"케냐" },
    { L"KG", L"키르기스스탄" },
    { L"KH", L"캄보디아" },
    { L"KI", L"키리바시" },
    { L"KM", L"코모로" },
    { L"KN", L"세인트키츠 네비스" },
    { L"KP", L"북한" },
    { L"KR", L"대한민국" },
    { L"KW", L"쿠웨이트" },
    { L"KY", L"케이맨 제도" },
    { L"KZ", L"카자흐스탄" },
    { L"LA", L"라오스" },
    { L"LB", L"레바논" },
    { L"LC", L"세인트루시아" },
    { L"LI", L"리히텐슈타인" },
    { L"LK", L"스리랑카" },
    { L"LR", L"라이베리아" },
    { L"LS", L"레소토" },
    { L"LT", L"리투아니아" },
    { L"LU", L"룩셈부르크" },
    { L"LV", L"라트비아" },
    { L"LY", L"리비아" },
    { L"MA", L"모로코" },
    { L"MC", L"모나코" },
    { L"MD", L"몰도바" },
    { L"ME", L"몬테네그로" },
    { L"MF", L"생마르탱" },
    { L"MG", L"마다가스카르" },
    { L"MH", L"마셜 제도" },
    { L"MK", L"북마케도니아" },
    { L"ML", L"말리" },
    { L"MM", L"미얀마" },
    { L"MN", L"몽골" },
    { L"MO", L"마카오" },
    { L"MP", L"북마리아나 제도" },
    { L"MQ", L"마르티니크" },
    { L"MR", L"모리타니" },
    { L"MS", L"몬트세랫" },
    { L"MT", L"몰타" },
    { L"MU", L"모리셔스" },
    { L"MV", L"몰디브" },
    { L"MW", L"말라위" },
    { L"MX", L"멕시코" },
    { L"MY", L"말레이시아" },
    { L"MZ", L"모잠비크" },
    { L"NA", L"나미비아" },
    { L"NC", L"뉴칼레도니아" },
    { L"NE", L"니제르" },
    { L"NF", L"노퍽섬" },
    { L"NG", L"나이지리아" },
    { L"NI", L"니카라과" },
    { L"NL", L"네덜란드" },
    { L"NO", L"노르웨이" },
    { L"NP", L"네팔" },
    { L"NR", L"나우루" },
    { L"NU", L"니우에" },
    { L"NZ", L"뉴질랜드" },
    { L"OM", L"오만" },
    { L"PA", L"파나마" },
    { L"PE", L"페루" },
    { L"PF", L"프랑스령 폴리네시아" },
    { L"PG", L"파푸아뉴기니" },
    { L"PH", L"필리핀" },
    { L"PK", L"파키스탄" },
    { L"PL", L"폴란드" },
    { L"PM", L"생피에르 미클롱" },
    { L"PN", L"핏케언 제도" },
    { L"PR", L"푸에르토리코" },
    { L"PS", L"팔레스타인" },
    { L"PT", L"포르투갈" },
    { L"PW", L"팔라우" },
    { L"PY", L"파라과이" },
    { L"QA", L"카타르" },
    { L"RE", L"레위니옹" },
    { L"RO", L"루마니아" },
    { L"RS", L"세르비아" },
    { L"RU", L"러시아" },
    { L"RW", L"르완다" },
    { L"SA", L"사우디아라비아" },
    { L"SB", L"솔로몬 제도" },
    { L"SC", L"세이셸" },
    { L"SD", L"수단" },
    { L"SE", L"스웨덴" },
    { L"SG", L"싱가포르" },
    { L"SH", L"세인트헬레나" },
    { L"SI", L"슬로베니아" },
    { L"SJ", L"스발바르 얀마옌" },
    { L"SK", L"슬로바키아" },
    { L"SL", L"시에라리온" },
    { L"SM", L"산마리노" },
    { L"SN", L"세네갈" },
    { L"SO", L"소말리아" },
    { L"SR", L"수리남" },
    { L"SS", L"남수단" },
    { L"ST", L"상투메 프린시페" },
    { L"SV", L"엘살바도르" },
    { L"SX", L"신트마르턴" },
    { L"SY", L"시리아" },
    { L"SZ", L"에스와티니" },
    { L"TC", L"터크스 케이커스 제도" },
    { L"TD", L"차드" },
    { L"TF", L"프랑스령 남방 지역" },
    { L"TG", L"토고" },
    { L"TH", L"태국" },
    { L"TJ", L"타지키스탄" },
    { L"TK", L"토켈라우" },
    { L"TL", L"동티모르" },
    { L"TM", L"투르크메니스탄" },
    { L"TN", L"튀니지" },
    { L"TO", L"통가" },
    { L"TR", L"튀르키예" },
    { L"TT", L"트리니다드 토바고" },
    { L"TV", L"투발루" },
    { L"TW", L"대만" },
    { L"TZ", L"탄자니아" },
    { L"UA", L"우크라이나" },
    { L"UG", L"우간다" },
    { L"UM", L"미국령 군소 제도" },
    { L"US", L"미국" },
    { L"UY", L"우루과이" },
    { L"UZ", L"우즈베키스탄" },
    { L"VA", L"바티칸" },
    { L"VC", L"세인트빈센트 그레나딘" },
    { L"VE", L"베네수엘라" },
    { L"VG", L"영국령 버진아일랜드" },
    { L"VI", L"미국령 버진아일랜드" },
    { L"VN", L"베트남" },
    { L"VU", L"바누아투" },
    { L"WF", L"왈리스 푸투나" },
    { L"WS", L"사모아" },
    { L"XK", L"코소보" },
    { L"YE", L"예멘" },
    { L"YT", L"마요트" },
    { L"ZA", L"남아프리카공화국" },
    { L"ZM", L"잠비아" },
    { L"ZW", L"짐바브웨" },
};
#define NNAMES ((int)(sizeof(s_names) / sizeof(s_names[0])))

/* 국가 코드 → 한국어 이름 (없으면 NULL) */
const WCHAR *Geo_CountryName(const WCHAR *cc)
{
    int i;
    if (!cc || !cc[0] || !cc[1]) return NULL;
    for (i = 0; i < NNAMES; i++)
        if (towupper(cc[0]) == s_names[i].cc[0] && towupper(cc[1]) == s_names[i].cc[1]) return s_names[i].name;
    return NULL;
}

static int NameIndex(WCHAR a, WCHAR b)
{
    int i;
    for (i = 0; i < NNAMES; i++)
        if (s_names[i].cc[0] == a && s_names[i].cc[1] == b) return i;
    return -1;
}

static void LvCol(HWND lv, int i, const WCHAR *text, int w, int fmt)
{
    LVCOLUMNW c;
    ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
    c.pszText = (LPWSTR)text;
    c.cx = w;
    c.fmt = fmt;
    ListView_InsertColumn(lv, i, &c);
}

/* ================================================================== */
/*  국가 선택 창                                                       */
/* ================================================================== */
typedef struct {
    const WCHAR *title;
    WCHAR       *list;
    int          cch;
    BOOL         checked[NNAMES];
    WCHAR        extra[128];          /* 표에 없는 코드는 그대로 보존 */
    BOOL         loading;
    int          order[NNAMES];
} PICK;

static PICK *s_pk;

static int CmpOrder(const void *a, const void *b)
{
    return wcscmp(s_names[*(const int *)a].name, s_names[*(const int *)b].name);
}

static void PickCount(HWND h)
{
    int i, n = 0;
    WCHAR t[64];
    for (i = 0; i < NNAMES; i++) if (s_pk->checked[i]) n++;
    _snwprintf(t, 64, L"선택: %d개국", n);
    t[63] = 0;
    SetDlgItemTextW(h, IDC_GEOPICK_COUNT, t);
}

static BOOL PickMatch(int idx, const WCHAR *f)
{
    size_t n = wcslen(f);
    if (!n) return TRUE;
    if (wcsstr(s_names[idx].name, f)) return TRUE;
    if (n <= 2 && _wcsnicmp(s_names[idx].cc, f, n) == 0) return TRUE;
    return FALSE;
}

static void PickFill(HWND h)
{
    HWND lv = GetDlgItem(h, IDC_GEOPICK_LIST);
    WCHAR f[64];
    int i;
    s_pk->loading = TRUE;
    GetDlgItemTextW(h, IDC_GEOPICK_FILTER, f, 64);
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    for (i = 0; i < NNAMES; i++) {
        int idx = s_pk->order[i];
        LVITEMW it;
        int row;
        if (!PickMatch(idx, f)) continue;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = ListView_GetItemCount(lv);
        it.pszText = (LPWSTR)s_names[idx].name;
        it.lParam = idx;
        row = ListView_InsertItem(lv, &it);
        ListView_SetItemText(lv, row, 1, (LPWSTR)s_names[idx].cc);
        ListView_SetCheckState(lv, row, s_pk->checked[idx]);
    }
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    s_pk->loading = FALSE;
}

static INT_PTR CALLBACK PickProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        HWND lv = GetDlgItem(h, IDC_GEOPICK_LIST);
        const WCHAR *p;
        int i, ex = 0;
        s_pk = (PICK *)lp;
        SetWindowTextW(h, s_pk->title);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LvCol(lv, 0, L"국가", 190, LVCFMT_LEFT);
        LvCol(lv, 1, L"코드", 50, LVCFMT_LEFT);
        for (i = 0; i < NNAMES; i++) s_pk->order[i] = i;
        qsort(s_pk->order, NNAMES, sizeof(int), CmpOrder);
        p = s_pk->list;
        while (*p) {
            int idx;
            while (*p == L',' || *p == L' ' || *p == L';') p++;
            if (!*p) break;
            idx = (p[1]) ? NameIndex((WCHAR)towupper(p[0]), (WCHAR)towupper(p[1])) : -1;
            if (idx >= 0) s_pk->checked[idx] = TRUE;
            else if (ex + 3 < 127) {                       /* 모르는 코드는 그대로 보존 */
                if (ex) s_pk->extra[ex++] = L',';
                s_pk->extra[ex++] = (WCHAR)towupper(p[0]);
                if (p[1]) s_pk->extra[ex++] = (WCHAR)towupper(p[1]);
                s_pk->extra[ex] = 0;
            }
            while (*p && *p != L',' && *p != L' ' && *p != L';') p++;
        }
        PickFill(h);
        PickCount(h);
        SetFocus(GetDlgItem(h, IDC_GEOPICK_FILTER));
        return FALSE;
    }
    case WM_NOTIFY: {
        NMLISTVIEW *nm = (NMLISTVIEW *)lp;
        if (nm->hdr.idFrom == IDC_GEOPICK_LIST && nm->hdr.code == LVN_ITEMCHANGED && !s_pk->loading &&
            (nm->uChanged & LVIF_STATE) && nm->iItem >= 0 &&
            ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK)) {
            LVITEMW it;
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_PARAM; it.iItem = nm->iItem;
            if (ListView_GetItem(nm->hdr.hwndFrom, &it) && it.lParam >= 0 && it.lParam < NNAMES) {
                s_pk->checked[it.lParam] = ListView_GetCheckState(nm->hdr.hwndFrom, nm->iItem) ? TRUE : FALSE;
                PickCount(h);
            }
        }
        break;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_GEOPICK_FILTER && HIWORD(wp) == EN_CHANGE) { PickFill(h); return TRUE; }
        if (LOWORD(wp) == IDC_GEOPICK_CLEAR) {
            ZeroMemory(s_pk->checked, sizeof(s_pk->checked));
            s_pk->extra[0] = 0;
            PickFill(h); PickCount(h);
            return TRUE;
        }
        if (LOWORD(wp) == IDOK) {
            WCHAR out[256];
            int i, n = 0;
            out[0] = 0;
            for (i = 0; i < NNAMES; i++) {
                if (!s_pk->checked[i]) continue;
                WCHAR two[3];
                two[0] = s_names[i].cc[0]; two[1] = s_names[i].cc[1]; two[2] = 0;
                if (n) WCAT(out, L",");
                WCAT(out, two);
                n++;
                if (wcslen(out) > 120) break;
            }
            if (s_pk->extra[0] && wcslen(out) + wcslen(s_pk->extra) + 2 < 250) {
                if (out[0]) WCAT(out, L",");
                WCAT(out, s_pk->extra);
            }
            if (wcslen(out) >= (size_t)s_pk->cch || n > 40) {
                MessageBoxW(h, L"한 번에 고를 수 있는 국가는 40개까지입니다.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            WCpy(s_pk->list, (size_t)s_pk->cch, out);
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

/* list(입력·출력, "KR,JP" 형태)를 국가 선택 창으로 고침. 확인하면 TRUE */
BOOL GeoPick_Run(HWND owner, const WCHAR *title, WCHAR *list, int cch)
{
    PICK *p = (PICK *)calloc(1, sizeof(PICK));
    BOOL ok;
    if (!p) return FALSE;
    p->title = title; p->list = list; p->cch = cch;
    ok = DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_GEOPICK), owner, PickProc, (LPARAM)p) == IDOK;
    free(p);
    return ok;
}

/* ================================================================== */
/*  접속 기록(국가별) 창                                               */
/* ================================================================== */
#define REC_MAX 200
static GEOREC *s_rec;
static int     s_nrec;

static void RecFill(HWND h, BOOL clear)
{
    HWND lv = GetDlgItem(h, IDC_GEOREC_LIST);
    int i, sel = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
    WCHAR selIp[32] = L"";
    if (sel >= 0) ListView_GetItemText(lv, sel, 1, selIp, 32);
    s_nrec = Eng_GeoRecords(s_rec, REC_MAX, clear);
    if (s_nrec < 0) s_nrec = 0;
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    for (i = 0; i < s_nrec; i++) {
        WCHAR t[96], ip[32];
        FILETIME lf;
        SYSTEMTIME st;
        const WCHAR *nm;
        LVITEMW it;
        int row;
        FileTimeToLocalFileTime(&s_rec[i].last, &lf);
        FileTimeToSystemTime(&lf, &st);
        _snwprintf(t, 96, L"%02d-%02d %02d:%02d:%02d", st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        t[95] = 0;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = i; it.pszText = t; it.lParam = i;
        row = ListView_InsertItem(lv, &it);
        FormatIp(s_rec[i].ip, ip, 32);
        ListView_SetItemText(lv, row, 1, ip);
        nm = Geo_CountryName(s_rec[i].cc);
        if (s_rec[i].cc[0]) _snwprintf(t, 96, L"%s  %s", s_rec[i].cc, nm ? nm : L"");
        else WCpy(t, 96, L"(알 수 없음)");
        t[95] = 0;
        ListView_SetItemText(lv, row, 2, t);
        ListView_SetItemText(lv, row, 3, s_rec[i].blocked ? L"차단" : L"허용");
        _snwprintf(t, 96, L"%lu", s_rec[i].count);
        ListView_SetItemText(lv, row, 4, t);
        if (selIp[0] && wcscmp(selIp, ip) == 0 && sel >= 0) {
            ListView_SetItemState(lv, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            sel = -1;
        }
    }
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(lv, NULL, TRUE);
}

static INT_PTR CALLBACK RecProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG: {
        HWND lv = GetDlgItem(h, IDC_GEOREC_LIST);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        LvCol(lv, 0, L"최근 시각", 100, LVCFMT_LEFT);
        LvCol(lv, 1, L"IP", 110, LVCFMT_LEFT);
        LvCol(lv, 2, L"국가", 170, LVCFMT_LEFT);
        LvCol(lv, 3, L"결과", 50, LVCFMT_LEFT);
        LvCol(lv, 4, L"횟수", 60, LVCFMT_RIGHT);
        CheckDlgButton(h, IDC_GEOREC_AUTO, BST_CHECKED);
        RecFill(h, FALSE);
        SetTimer(h, 1, 3000, NULL);
        return TRUE;
    }
    case WM_TIMER:
        if (IsDlgButtonChecked(h, IDC_GEOREC_AUTO) == BST_CHECKED) RecFill(h, FALSE);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_GEOREC_REFRESH: RecFill(h, FALSE); return TRUE;
        case IDC_GEOREC_CLEAR:
            if (MessageBoxW(h, L"접속 기록을 모두 비울까요?", APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES) RecFill(h, TRUE);
            return TRUE;
        case IDC_GEOREC_ADDDENY:
        case IDC_GEOREC_ADDALLOW: {
            HWND lv = GetDlgItem(h, IDC_GEOREC_LIST);
            int sel = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
            BOOL deny = LOWORD(wp) == IDC_GEOREC_ADDDENY;
            WCHAR cc[4];
            LVITEMW it;
            if (sel < 0) { MessageBoxW(h, L"목록에서 줄을 먼저 선택하세요.", APP_TITLE, MB_ICONINFORMATION); return TRUE; }
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_PARAM; it.iItem = sel;
            ListView_GetItem(lv, &it);
            if (it.lParam < 0 || it.lParam >= s_nrec || !s_rec[it.lParam].cc[0]) {
                MessageBoxW(h, L"국가를 알 수 없는 IP 는 국가 목록에 추가할 수 없습니다.", APP_TITLE, MB_ICONINFORMATION);
                return TRUE;
            }
            WCpy(cc, 4, s_rec[it.lParam].cc);
            SettingsPage_AddCountry(deny, cc);
            {
                WCHAR m[200];
                _snwprintf(m, 200, L"%s 을(를) %s 국가에 넣었습니다.\n[설정] 화면에서 [적용]을 눌러야 저장됩니다.", cc, deny ? L"차단" : L"허용");
                m[199] = 0;
                MessageBoxW(h, m, APP_TITLE, MB_ICONINFORMATION);
            }
            return TRUE;
        }
        case IDCANCEL:
        case IDOK:
            KillTimer(h, 1);
            EndDialog(h, IDOK);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

void GeoRec_Show(HWND owner)
{
    s_rec = (GEOREC *)calloc(REC_MAX, sizeof(GEOREC));
    if (!s_rec) return;
    DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_GEOREC), owner, RecProc, 0);
    free(s_rec);
    s_rec = NULL;
}
