/*
 * pages.c - 오른쪽 페이지(모델리스 자식 다이얼로그)들
 *   로컬 서버 / 설정 / 사용자 목록 / 사용자(탭 4개) / 세션 / 로그
 */
#include "common.h"
#include "tls.h"

#define PASS_MARK  L"<<< 암호화됨 >>>"

static HWND     s_hPage[PAGE_COUNT];
static BOOL     s_dirty[PAGE_COUNT];
static BOOL     s_loading;

/* 사용자 페이지 편집 상태 */
enum { UT_ACCOUNT, UT_DIRS, UT_IP, UT_LIMITS, UT_COUNT };
static HWND     s_hTab[UT_COUNT];
static USERACCT s_edit;
static int      s_editIdx = -1;
static BOOL     s_passTouched;
static WCHAR    s_origHome[MAX_PATH];

static void UserPage_ShowTab(int t);
static void Acc_UpdateHomeNote(void);
static USERACCT s_grpView;          /* 사용자 편집 중: 소속 그룹의 규칙 (보기 전용) */
static BOOL     s_grpViewOn;
static int      s_vpRowBase, s_vpRowCnt;      /* 디렉터리 목록 안 가상 경로 안내 줄 */
static int      s_vpRowIdx[MAX_VPATHS];
static DWORD    s_vpRowPerm[MAX_VPATHS];     /* 그 줄에 지금 적용되는 권한 */
static void Dirs_LoadGroupView(void);

/* ================================================================== */
/*  공용 도우미                                                        */
/* ================================================================== */
static int DluX(HWND dlg, int dlu)
{
    RECT r = { 0, 0, dlu, 0 };
    MapDialogRect(dlg, &r);
    return r.right;
}

static void LvInit(HWND lv)
{
    ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    SetWindowTheme(lv, L"Explorer", NULL);
}

static void LvAddCol(HWND lv, int i, const WCHAR *text, int dlu)
{
    LVCOLUMNW c;
    ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH;
    c.pszText = (LPWSTR)text;
    c.cx = DluX(GetParent(lv), dlu);
    ListView_InsertColumn(lv, i, &c);
}

static int LvAddRow(HWND lv, int row, const WCHAR *text, LPARAM lp)
{
    LVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = row;
    it.pszText = (LPWSTR)text;
    it.lParam = lp;
    return ListView_InsertItem(lv, &it);
}

static void LvSet(HWND lv, int row, int col, const WCHAR *text)
{
    ListView_SetItemText(lv, row, col, (LPWSTR)text);
}

static int LvSel(HWND lv)
{
    return ListView_GetNextItem(lv, -1, LVNI_SELECTED);
}

static void LvSelect(HWND lv, int i)
{
    if (i < 0) return;
    ListView_SetItemState(lv, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(lv, i, FALSE);
}

static void SetDirty(int page, BOOL d)
{
    HWND h = s_hPage[page];
    s_dirty[page] = d;
    if (h) {
        EnableWindow(GetDlgItem(h, IDC_APPLY), d);
        EnableWindow(GetDlgItem(h, IDC_REVERT), d);
    }
}

static void MarkDirty(int page)
{
    if (!s_loading && !s_dirty[page]) SetDirty(page, TRUE);
}

/* ------------------------------------------------------------------ */
/* 페이지 공통 모양: 흰 바탕 + 제목 아래 가는 구분선 + 제목 색          */
#define UI_TITLE_COLOR  RGB(38, 66, 102)        /* 차분한 남색 */
#define UI_LINE_COLOR   RGB(214, 220, 228)      /* 옅은 회청색 구분선 */

static int PxScale(int v)
{
    static int dpi;
    if (!dpi) { HDC dc = GetDC(NULL); dpi = GetDeviceCaps(dc, LOGPIXELSY); ReleaseDC(NULL, dc); }
    return MulDiv(v, dpi, 96);
}

static LRESULT CALLBACK PageSubclassProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref)
{
    (void)id; (void)ref;
    switch (msg) {
    case WM_ERASEBKGND: {
        HDC   dc = (HDC)wp;
        RECT  rc, rt;
        HWND  t = GetDlgItem(h, IDC_PAGE_TITLE);
        GetClientRect(h, &rc);
        FillRect(dc, &rc, GetSysColorBrush(COLOR_WINDOW));
        if (t && IsWindowVisible(t)) {
            HBRUSH br = CreateSolidBrush(UI_LINE_COLOR);
            RECT   ln;
            GetWindowRect(t, &rt);
            MapWindowPoints(NULL, h, (POINT *)&rt, 2);
            {   /* 적용 버튼이 제목보다 아래로 내려오면 그 아래에 선 */
                HWND ap = GetDlgItem(h, IDC_APPLY);
                RECT ra;
                if (ap && IsWindowVisible(ap)) {
                    GetWindowRect(ap, &ra);
                    MapWindowPoints(NULL, h, (POINT *)&ra, 2);
                    if (ra.bottom > rt.bottom) rt.bottom = ra.bottom;
                }
            }
            SetRect(&ln, rt.left, rt.bottom + PxScale(2), rc.right - rt.left, rt.bottom + PxScale(2) + max(1, PxScale(1)));
            FillRect(dc, &ln, br);
            DeleteObject(br);
        }
        return TRUE;
    }
    case WM_CTLCOLORDLG:
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        LRESULT r = DefSubclassProc(h, msg, wp, lp);      /* 페이지가 직접 칠하는 것(상태 색 등)은 그대로 */
        if (r) return r;
        SetBkMode((HDC)wp, TRANSPARENT);
        if ((HWND)lp == GetDlgItem(h, IDC_PAGE_TITLE)) SetTextColor((HDC)wp, UI_TITLE_COLOR);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    }
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, PageSubclassProc, 1);
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

static void InitPageCommon(HWND h)
{
    SendDlgItemMessageW(h, IDC_PAGE_TITLE, WM_SETFONT, (WPARAM)Main_GetTitleFont(), FALSE);
    SetWindowSubclass(h, PageSubclassProc, 1, 0);
}

/* 표시 폭(한글=2칸) 기준으로 오른쪽을 공백으로 채움 */
static void PadLabel(WCHAR *out, size_t cch, const WCHAR *label, int cols)
{
    int w = 0;
    const WCHAR *p;
    WCpy(out, cch, label);
    for (p = label; *p; p++) w += (*p < 0x80) ? 1 : 2;
    while (w < cols) { if (!WCat(out, cch, L" ")) break; w++; }
}

/* ------------------------------------------------------------------ */
/* 세로 스크롤 (페이지가 창보다 클 때: 큰 글꼴/고DPI 대비) */
static int s_contentH[PAGE_COUNT], s_scrollY[PAGE_COUNT];

static void Scroll_Init(HWND h, int page)
{
    RECT rc;
    /* WS_CLIPCHILDREN 이면 그룹 상자(속이 투명) 영역을 부모가 지우지 않아
       스크롤 후 옛 컨트롤 그림이 그룹 상자 안에 남음 → 스크롤 페이지는 끔 */
    SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) & ~(LONG_PTR)WS_CLIPCHILDREN);
    GetClientRect(h, &rc);
    s_contentH[page] = rc.bottom;
    s_scrollY[page] = 0;
}

/* 직계 자식 컨트롤을 dy 만큼 이동 (ScrollWindowEx 의 화면 복사는 그룹 상자·
   테마 배경 static 에서 잔상이 남으므로 쓰지 않고, 옮긴 뒤 전체를 다시 그림) */
typedef struct { HWND parent; int dy; HDWP dwp; int band; } SCROLLMOVE;

/* 페이지 머리(제목·적용·되돌리기)는 스크롤하지 않고 위에 고정 */
static BOOL Scroll_IsPinned(HWND c)
{
    int id = GetDlgCtrlID(c);
    return id == IDC_PAGE_TITLE || id == IDC_APPLY || id == IDC_REVERT;
}

/* 고정된 머리 영역의 아래쪽 y (클라이언트 좌표) */
static int Scroll_Band(HWND h)
{
    RECT r;
    HWND b = GetDlgItem(h, IDC_APPLY);
    if (!b) return 0;
    GetWindowRect(b, &r);
    MapWindowPoints(NULL, h, (POINT *)&r, 2);
    return r.bottom + 4;
}

/* 머리 영역으로 올라간 컨트롤은 숨김 (겹쳐 그려지지 않게), 내려오면 다시 보임 */
static BOOL CALLBACK Scroll_ClipChild(HWND c, LPARAM lp)
{
    SCROLLMOVE *m = (SCROLLMOVE *)lp;
    RECT r;
    BOOL under;
    if (GetParent(c) != m->parent || Scroll_IsPinned(c)) return TRUE;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, m->parent, (POINT *)&r, 2);
    under = r.top < m->band;
    /* WM_SETREDRAW(FALSE) 동안 부모의 WS_VISIBLE 이 꺼져 IsWindowVisible 이 항상 FALSE → 자기 스타일로 판단 */
    if (under && (GetWindowLongPtrW(c, GWL_STYLE) & WS_VISIBLE)) {
        SetPropW(c, L"FtpScrHide", (HANDLE)1);
        ShowWindow(c, SW_HIDE);
    } else if (!under && GetPropW(c, L"FtpScrHide")) {
        RemovePropW(c, L"FtpScrHide");
        ShowWindow(c, SW_SHOWNA);
    }
    return TRUE;
}

static BOOL CALLBACK Scroll_MoveChild(HWND c, LPARAM lp)
{
    SCROLLMOVE *m = (SCROLLMOVE *)lp;
    RECT r;
    if (GetParent(c) != m->parent) return TRUE;          /* 손자(탭 페이지 안 컨트롤 등)는 부모와 함께 이동 */
    if (Scroll_IsPinned(c)) return TRUE;                 /* 머리는 고정 */
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, m->parent, (POINT *)&r, 2);
    if (m->dwp)
        m->dwp = DeferWindowPos(m->dwp, c, NULL, r.left, r.top + m->dy, 0, 0,
                                SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    return TRUE;
}

static void Scroll_To(HWND h, int page, int y)
{
    RECT rc;
    int  maxY, dy;
    GetClientRect(h, &rc);
    maxY = s_contentH[page] - rc.bottom;
    if (maxY < 0) maxY = 0;
    if (y > maxY) y = maxY;
    if (y < 0) y = 0;
    dy = s_scrollY[page] - y;
    if (dy) {
        SCROLLMOVE m;
        m.parent = h;
        m.dy     = dy;
        m.dwp    = BeginDeferWindowPos(64);
        m.band   = Scroll_Band(h);
        /* WM_SETREDRAW(TRUE) 는 WS_VISIBLE 도 켜 버리므로, 숨겨진 페이지에서는 쓰지 않는다
           (숨은 페이지가 저절로 보이게 되어 다른 페이지 위에 잔상이 남던 문제) */
        BOOL vis = (GetWindowLongPtrW(h, GWL_STYLE) & WS_VISIBLE) != 0;
        if (vis) SendMessageW(h, WM_SETREDRAW, FALSE, 0);
        EnumChildWindows(h, Scroll_MoveChild, (LPARAM)&m);
        if (m.dwp) EndDeferWindowPos(m.dwp);
        if (vis) SendMessageW(h, WM_SETREDRAW, TRUE, 0);
        EnumChildWindows(h, Scroll_ClipChild, (LPARAM)&m);
        if (vis) RedrawWindow(h, NULL, NULL, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        s_scrollY[page] = y;
    }
    SetScrollPos(h, SB_VERT, y, TRUE);
}

static void Scroll_Update(HWND h, int page)
{
    SCROLLINFO si;
    RECT rc;
    GetClientRect(h, &rc);
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask  = SIF_RANGE | SIF_PAGE;
    si.nMin   = 0;
    si.nMax   = s_contentH[page] - 1;
    si.nPage  = (UINT)rc.bottom;
    SetScrollInfo(h, SB_VERT, &si, TRUE);
    Scroll_To(h, page, s_scrollY[page]);
}

static BOOL Scroll_Handle(HWND h, int page, UINT msg, WPARAM wp)
{
    SCROLLINFO si;
    int y = s_scrollY[page], line = DluX(h, 12);
    if (msg == WM_SIZE) { Scroll_Update(h, page); return FALSE; }
    if (msg == WM_MOUSEWHEEL) {
        Scroll_To(h, page, y - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA * line * 3);
        return TRUE;
    }
    if (msg != WM_VSCROLL) return FALSE;
    ZeroMemory(&si, sizeof(si));
    si.cbSize = sizeof(si);
    si.fMask = SIF_ALL;
    GetScrollInfo(h, SB_VERT, &si);
    switch (LOWORD(wp)) {
    case SB_LINEUP:     y -= line; break;
    case SB_LINEDOWN:   y += line; break;
    case SB_PAGEUP:     y -= (int)si.nPage; break;
    case SB_PAGEDOWN:   y += (int)si.nPage; break;
    case SB_THUMBTRACK:
    case SB_THUMBPOSITION: y = si.nTrackPos; break;
    case SB_TOP:        y = 0; break;
    case SB_BOTTOM:     y = s_contentH[page]; break;
    }
    Scroll_To(h, page, y);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 하단 고정 컨트롤 + 채우기 컨트롤 (목록 페이지용) */
typedef struct { HWND h; int x, dyFromBottom; } ANCHOR;
static ANCHOR s_anch[PAGE_COUNT][8];
static int    s_nAnch[PAGE_COUNT];
static HWND   s_fill[PAGE_COUNT];
static RECT   s_fillMargin[PAGE_COUNT];

static void Anchor_Init(HWND h, int page, int fillId, const int *ids, int n)
{
    RECT rc, r;
    int  i;
    GetClientRect(h, &rc);
    for (i = 0; i < n && i < 8; i++) {
        HWND c = GetDlgItem(h, ids[i]);
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, h, (POINT *)&r, 2);
        s_anch[page][i].h = c;
        s_anch[page][i].x = r.left;
        s_anch[page][i].dyFromBottom = rc.bottom - r.top;
    }
    s_nAnch[page] = i;
    s_fill[page] = GetDlgItem(h, fillId);
    GetWindowRect(s_fill[page], &r);
    MapWindowPoints(NULL, h, (POINT *)&r, 2);
    s_fillMargin[page].left   = r.left;
    s_fillMargin[page].top    = r.top;
    s_fillMargin[page].right  = rc.right - r.right;
    s_fillMargin[page].bottom = rc.bottom - r.bottom;
}

static void Anchor_Layout(HWND h, int page)
{
    RECT rc, *m = &s_fillMargin[page];
    int  i;
    if (!s_fill[page]) return;
    GetClientRect(h, &rc);
    MoveWindow(s_fill[page], m->left, m->top, max(50, rc.right - m->left - m->right),
               max(50, rc.bottom - m->top - m->bottom), TRUE);
    for (i = 0; i < s_nAnch[page]; i++)
        SetWindowPos(s_anch[page][i].h, NULL, s_anch[page][i].x, rc.bottom - s_anch[page][i].dyFromBottom,
                     0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

/* ================================================================== */
/*  입력 대화상자                                                      */
/* ================================================================== */
typedef struct { const WCHAR *title, *label; WCHAR *buf; int cch; } INPUTDATA;

static INT_PTR CALLBACK InputProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    INPUTDATA *d = (INPUTDATA *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        d = (INPUTDATA *)lp;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)d);
        SetWindowTextW(h, d->title);
        SetDlgItemTextW(h, IDC_INPUT_LABEL, d->label);
        SetDlgItemTextW(h, IDC_INPUT_EDIT, d->buf);
        SendDlgItemMessageW(h, IDC_INPUT_EDIT, EM_LIMITTEXT, d->cch - 1, 0);
        SendDlgItemMessageW(h, IDC_INPUT_EDIT, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(h, IDC_INPUT_EDIT));
        return FALSE;
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            GetDlgItemTextW(h, IDC_INPUT_EDIT, d->buf, d->cch);
            EndDialog(h, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(h, IDCANCEL); return TRUE; }
        break;
    }
    return FALSE;
}

BOOL InputBox(HWND owner, const WCHAR *title, const WCHAR *label, WCHAR *buf, int cch)
{
    INPUTDATA d;
    d.title = title; d.label = label; d.buf = buf; d.cch = cch;
    return DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_INPUT), owner, InputProc, (LPARAM)&d) == IDOK;
}

/* ================================================================== */
/*  페이지: 로컬 서버                                                  */
/* ================================================================== */
static WCHAR s_localIps[256];
static DWORD s_localIpsTick;

static void RefreshLocalIps(void)
{
    char   host[256];
    WCHAR  whost[256], ip[32];
    ADDRINFOW hints, *res = NULL, *p;
    WSADATA wsa;

    if (s_localIps[0] && GetTickCount() - s_localIpsTick < 15000) return;
    s_localIpsTick = GetTickCount();
    s_localIps[0] = 0;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (gethostname(host, sizeof(host)) == 0) {
        MultiByteToWideChar(CP_ACP, 0, host, -1, whost, 256);
        ZeroMemory(&hints, sizeof(hints));
        hints.ai_family = AF_INET;
        if (GetAddrInfoW(whost, NULL, &hints, &res) == 0) {
            for (p = res; p; p = p->ai_next) {
                FormatIp(((struct sockaddr_in *)p->ai_addr)->sin_addr.s_addr, ip, 32);
                if (wcslen(s_localIps) + wcslen(ip) + 3 >= 256) break;
                if (s_localIps[0]) WCAT(s_localIps, L", ");
                WCAT(s_localIps, ip);
            }
            FreeAddrInfoW(res);
        }
    }
    WSACleanup();
    if (!s_localIps[0]) WCPY(s_localIps, L"(알 수 없음)");
}

void ServerPage_Update(void)
{
    HWND  h = s_hPage[PAGE_SERVER];
    BOOL  run = Eng_IsRunning();
    WCHAR info[2048], line[512], lab[64], dn[32], up[32];
    LONG  conn, logins;
    LONGLONG d, u;
    DWORD sec;
    int   port, pmin, pmax, nUsers;
    BOOL  tlsOn, tlsReq;
    WCHAR bind[64], pasvIp[128], root[MAX_PATH];

    if (!h) return;
    SetDlgItemTextW(h, IDC_SRV_STATE, run ? L"● 실행 중" : L"○ 정지됨");
    EnableWindow(GetDlgItem(h, IDC_SRV_START), !run);
    EnableWindow(GetDlgItem(h, IDC_SRV_STOP), run);
    if (!IsWindowVisible(h)) return;

    Eng_GetStats(&conn, &logins, &d, &u, &sec);
    EnterCriticalSection(&g_cfgLock);
    port = g_cfg.port; pmin = g_cfg.pasvMin; pmax = g_cfg.pasvMax; nUsers = g_cfg.nUsers;
    WCPY(bind, g_cfg.bindIp); WCPY(pasvIp, g_cfg.pasvIp); WCPY(root, g_cfg.rootDir);
    tlsOn = g_cfg.tlsEnable; tlsReq = g_cfg.tlsRequire;
    LeaveCriticalSection(&g_cfgLock);
    RefreshLocalIps();
    FormatBytes((ULONGLONG)d, dn, 32);
    FormatBytes((ULONGLONG)u, up, 32);

    info[0] = 0;
#define ADDLINE(label, ...) do { PadLabel(lab, 64, label, 18); _snwprintf(line, 511, __VA_ARGS__); line[511] = 0; \
        WCAT(info, lab); WCAT(info, L": "); WCAT(info, line); WCAT(info, L"\r\n"); } while (0)
    ADDLINE(L"FTP 포트", L"%d  (%s)", port, bind[0] ? bind : L"모든 IP");
    ADDLINE(L"PASV 포트 범위", L"%d - %d", pmin, pmax);
    ADDLINE(L"PASV 외부 주소", L"%s", pasvIp[0] ? pasvIp : L"(자동)");
    ADDLINE(L"FTPS (AUTH TLS)", L"%s", !tlsOn ? L"사용 안 함" :
            (run && !Eng_TlsReady()) ? L"오류 - 인증서 준비 실패 (로그 확인)" :
            tlsReq ? L"사용 - 암호화 필수" : L"사용 - 선택 (평문도 허용)");
    {   /* 서비스 상태는 5초에 한 번만 조회 */
        static WCHAR s_svcText[256];
        static DWORD s_svcTick;
        if (!s_svcTick || GetTickCount() - s_svcTick > 5000) {
            BOOL inst;
            Svc_Describe(s_svcText, 256, &inst);
            s_svcTick = GetTickCount() | 1;
        }
        ADDLINE(L"Windows 서비스", L"%s", s_svcText);
    }
    ADDLINE(L"이 PC의 IP", L"%s", s_localIps);
    if (run) ADDLINE(L"가동 시간", L"%u일 %02u:%02u:%02u", sec / 86400, (sec / 3600) % 24, (sec / 60) % 60, sec % 60);
    else     ADDLINE(L"가동 시간", L"-");
    ADDLINE(L"현재 세션", L"%d", Eng_SessionCount());
    ADDLINE(L"총 접속 / 로그인", L"%ld / %ld", conn, logins);
    ADDLINE(L"다운로드 / 업로드", L"%s / %s", dn, up);
    {   /* 현재 전송 속도 (최근 1초) */
        ULONGLONG bd, bu;
        WCHAR sd[32], su[32];
        Main_GetSpeed(&bd, &bu);
        FormatBytes(bd, sd, 32);
        FormatBytes(bu, su, 32);
        ADDLINE(L"현재 속도", L"↓ %s/s   ↑ %s/s", sd, su);
    }
    ADDLINE(L"사용자 수", L"%d", nUsers);
    ADDLINE(L"기본 홈 폴더", L"%s", root);
#undef ADDLINE
    SetDlgItemTextW(h, IDC_SRV_INFO, info);
}

static INT_PTR CALLBACK ServerPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG:
        InitPageCommon(h);
        SendDlgItemMessageW(h, IDC_SRV_STATE, WM_SETFONT, (WPARAM)Main_GetTitleFont(), FALSE);
        SendDlgItemMessageW(h, IDC_SRV_INFO, WM_SETFONT, (WPARAM)Main_GetMonoFont(), FALSE);
        return TRUE;
    case WM_SHOWWINDOW:
        if (wp) PostMessageW(h, WM_APP + 50, 0, 0);
        break;
    case WM_APP + 50:
        ServerPage_Update();
        return TRUE;
    case WM_CTLCOLORSTATIC:
        if ((HWND)lp == GetDlgItem(h, IDC_SRV_STATE)) {
            HDC dc = (HDC)wp;
            /* 눈에 덜 자극적인 색: 실행=차분한 녹색, 정지=회갈색 */
            SetTextColor(dc, Eng_IsRunning() ? RGB(46, 125, 80) : RGB(140, 110, 90));
            SetBkMode(dc, TRANSPARENT);
            return (INT_PTR)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SRV_START:    Main_StartServer(); return TRUE;
        case IDC_SRV_STOP:     Main_StopServer(); return TRUE;
        case IDC_SRV_OPENROOT: Main_OpenRoot(); return TRUE;
        case IDC_SRV_OPENLOG:  Main_OpenLogDir(); return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ================================================================== */
/*  페이지: 설정                                                       */
/* ================================================================== */
/* FTPS 그룹: 인증서 정보 + 체크 상태에 따른 활성화 */
static void SettingsPage_TlsUi(HWND h)
{
    WCHAR info[256];
    BOOL  on = IsDlgButtonChecked(h, IDC_SET_TLS) == BST_CHECKED;
    Tls_DescribeCert(info, 256);
    SetDlgItemTextW(h, IDC_SET_TLSINFO, info);
    EnableWindow(GetDlgItem(h, IDC_SET_TLSREQ), on);
    EnableWindow(GetDlgItem(h, IDC_SET_TLSVER), on);
}

/* Windows 서비스 체크 상자 + 상태 글 (실제 등록 상태 기준) */
static void SettingsPage_SvcUi(HWND h)
{
    WCHAR t[256];
    BOOL  inst = FALSE;
    Svc_Describe(t, 256, &inst);
    CheckDlgButton(h, IDC_SET_SVC, inst ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(h, IDC_SET_SVCINFO, t);
}

/* 국가 코드 목록 입력 → "KR,JP" 형태로 정리. 두 글자 영문이 아닌 항목이 있으면 FALSE */
static BOOL NormCountryList(const WCHAR *in, WCHAR *out, int cch)
{
    const WCHAR *p = in;
    int n = 0;
    out[0] = 0;
    while (*p) {
        WCHAR a, b;
        while (*p == L',' || *p == L' ' || *p == L';') p++;
        if (!*p) break;
        if (!iswalpha(p[0]) || !iswalpha(p[1]) || p[0] > 127 || p[1] > 127 ||
            (p[2] && p[2] != L',' && p[2] != L' ' && p[2] != L';'))
            return FALSE;
        a = (WCHAR)towupper(p[0]); b = (WCHAR)towupper(p[1]);
        if (n * 3 + 3 >= cch) return FALSE;
        if (n) out[n * 3 - 1] = L',';
        out[n * 3] = a; out[n * 3 + 1] = b; out[n * 3 + 2] = 0;
        n++;
        p += 2;
    }
    return TRUE;
}

/* 접속 기록 창에서 국가를 차단/허용 칸에 추가 (저장은 [적용]) */
void SettingsPage_AddCountry(BOOL deny, const WCHAR *cc)
{
    HWND  h = s_hPage[PAGE_SETTINGS];
    int   id = deny ? IDC_SET_GEO_DENY : IDC_SET_GEO_ALLOW;
    WCHAR cur[128], norm[128], add[4];
    if (!h || !cc || !cc[0] || !cc[1]) return;
    GetDlgItemTextW(h, id, cur, 128);
    if (!NormCountryList(cur, norm, 128)) WCpy(norm, 128, cur);
    add[0] = (WCHAR)towupper(cc[0]); add[1] = (WCHAR)towupper(cc[1]); add[2] = 0;
    if (!wcsstr(norm, add)) {
        if (norm[0]) WCAT(norm, L",");
        WCAT(norm, add);
        SetDlgItemTextW(h, id, norm);                       /* EN_CHANGE 로 '변경됨' 표시 */
    }
}

static void SettingsPage_GeoUi(HWND h, BOOL update)
{
    WCHAR t[200];
    Eng_GeoStatus(update, t, 200);
    SetDlgItemTextW(h, IDC_SET_GEO_INFO, t);
}

static BOOL ExeFileExists(const WCHAR *f)
{
    WCHAR full[MAX_PATH];
    ExeRelToFull(f, full, MAX_PATH);
    return GetFileAttributesW(full) != INVALID_FILE_ATTRIBUTES;
}

void SettingsPage_Load(void)
{
    HWND h = s_hPage[PAGE_SETTINGS];
    if (!h) return;
    s_loading = TRUE;
    EnterCriticalSection(&g_cfgLock);
    SetDlgItemInt(h, IDC_SET_PORT, g_cfg.port, FALSE);
    SetDlgItemTextW(h, IDC_SET_BINDIP, g_cfg.bindIp);
    SetDlgItemInt(h, IDC_SET_MAXSESS, g_cfg.maxSessions, FALSE);
    SetDlgItemInt(h, IDC_SET_IDLE, g_cfg.idleMin, FALSE);
    SetDlgItemInt(h, IDC_SET_PASVMIN, g_cfg.pasvMin, FALSE);
    SetDlgItemInt(h, IDC_SET_PASVMAX, g_cfg.pasvMax, FALSE);
    SetDlgItemTextW(h, IDC_SET_PASVIP, g_cfg.pasvIp);
    SetDlgItemInt(h, IDC_SET_HAMMER_N, g_cfg.hammerFails, FALSE);
    SetDlgItemInt(h, IDC_SET_HAMMER_MIN, g_cfg.hammerBanMin, FALSE);
    CheckDlgButton(h, IDC_SET_AUTOSTART, g_cfg.autoStart ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_STARTMIN, g_cfg.startMinimized ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_RUNLOGON, g_cfg.runAtLogon ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_LOGFILE, g_cfg.logToFile ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_UTF8, g_cfg.utf8 ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_HIDDEN, g_cfg.showHidden ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(h, IDC_SET_WELCOME, g_cfg.welcome);
    SetDlgItemTextW(h, IDC_SET_SIGNON, g_cfg.signonFile);
    SetDlgItemTextW(h, IDC_SET_ROOT, g_cfg.rootDir);
    CheckDlgButton(h, IDC_SET_TLS, g_cfg.tlsEnable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_TLSREQ, g_cfg.tlsRequire ? BST_CHECKED : BST_UNCHECKED);
    {   /* 허용 TLS 버전: 항목 순서 = tlsVersion 값 */
        HWND cb = GetDlgItem(h, IDC_SET_TLSVER);
        BOOL os13 = Tls_Os13();
        SendMessageW(cb, CB_RESETCONTENT, 0, 0);
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)(os13 ? L"TLS 1.2 이상 (1.2, 1.3) - 권장" : L"TLS 1.2 이상 (1.2, 1.3) - 권장 / 이 PC는 1.2만"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)(os13 ? L"TLS 1.3만" : L"TLS 1.3만 (이 PC 미지원 → 1.2로 동작)"));
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"TLS 1.2만");
        SendMessageW(cb, CB_SETCURSEL, (WPARAM)g_cfg.tlsVersion, 0);
    }
    CheckDlgButton(h, IDC_SET_GEO, g_cfg.geoEnable ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(h, IDC_SET_GEO_AUTO, g_cfg.geoAuto ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(h, IDC_SET_GEO_DENY, g_cfg.geoDeny);
    SetDlgItemTextW(h, IDC_SET_GEO_ALLOW, g_cfg.geoAllow);
    LeaveCriticalSection(&g_cfgLock);
    SettingsPage_GeoUi(h, FALSE);
    SettingsPage_TlsUi(h);
    SettingsPage_SvcUi(h);
    s_loading = FALSE;
    SetDirty(PAGE_SETTINGS, FALSE);
}

static BOOL SettingsPage_Apply(void)
{
    HWND  h = s_hPage[PAGE_SETTINGS];
    BOOL  ok, restart = FALSE, oldRun, tlsVerChanged = FALSE;
    int   port, pmin, pmax;
    WCHAR bind[64], pasvIp[128], welcome[256], root[MAX_PATH], signon[MAX_PATH];
    WCHAR geoAllow[128], geoDeny[128], geoRaw[128];
    struct in_addr ia;

    port = (int)GetDlgItemInt(h, IDC_SET_PORT, &ok, FALSE);
    if (!ok || port < 1 || port > 65535) {
        MessageBoxW(h, L"FTP 포트는 1 ~ 65535 사이여야 합니다.", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_PORT));
        return FALSE;
    }
    pmin = (int)GetDlgItemInt(h, IDC_SET_PASVMIN, NULL, FALSE);
    pmax = (int)GetDlgItemInt(h, IDC_SET_PASVMAX, NULL, FALSE);
    if (!(pmin == 0 && pmax == 0) && (pmin < 1024 || pmax > 65535 || pmin > pmax)) {
        MessageBoxW(h, L"PASV 포트 범위가 올바르지 않습니다.\n(1024 ~ 65535, 시작 ≤ 끝.  둘 다 0 이면 자동)", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_PASVMIN));
        return FALSE;
    }
    GetDlgItemTextW(h, IDC_SET_BINDIP, bind, 64);
    TrimW(bind);
    if (bind[0] && InetPtonW(AF_INET, bind, &ia) != 1) {
        MessageBoxW(h, L"바인드 IP 형식이 올바르지 않습니다. (예: 192.168.0.10, 빈칸 = 모든 IP)", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_BINDIP));
        return FALSE;
    }
    if (g_cfg.tlsRequire &&
        !(IsDlgButtonChecked(h, IDC_SET_TLS) == BST_CHECKED && IsDlgButtonChecked(h, IDC_SET_TLSREQ) == BST_CHECKED) &&
        MessageBoxW(h, L"암호화 필수를 끄면 클라이언트가 암호화 없이 접속할 수 있고,\n"
                       L"이때 아이디·비밀번호·파일 내용이 네트워크에 그대로 보입니다.\n\n"
                       L"외부(인터넷)에서 접속하는 경우 권하지 않습니다. 그래도 끌까요?",
                    APP_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        CheckDlgButton(h, IDC_SET_TLS, BST_CHECKED);
        CheckDlgButton(h, IDC_SET_TLSREQ, BST_CHECKED);
        SettingsPage_TlsUi(h);
        return FALSE;
    }
    GetDlgItemTextW(h, IDC_SET_PASVIP, pasvIp, 128);
    TrimW(pasvIp);
    GetDlgItemTextW(h, IDC_SET_WELCOME, welcome, 256);
    TrimW(welcome);
    GetDlgItemTextW(h, IDC_SET_SIGNON, signon, MAX_PATH);
    TrimW(signon);
    if (signon[0]) {                                        /* 실행 폴더 안이면 상대 경로로 저장 */
        WCHAR full[MAX_PATH];
        ExeRelToFull(signon, full, MAX_PATH);
        FullToExeRel(full, signon, MAX_PATH);
        SetDlgItemTextW(h, IDC_SET_SIGNON, signon);
    }
    if (signon[0] && !ExeFileExists(signon)) {
        MessageBoxW(h, L"로그인 메시지 파일이 없습니다.", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_SIGNON));
        return FALSE;
    }
    GetDlgItemTextW(h, IDC_SET_ROOT, root, MAX_PATH);
    NormalizeDirPath(root);
    if (!root[0]) {
        MessageBoxW(h, L"기본 홈 폴더를 입력하세요.", APP_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    if (!DirExists(root)) {
        if (MessageBoxW(h, L"기본 홈 폴더가 없습니다. 만들까요?", APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return FALSE;
        if (!EnsureDir(root)) { MessageBoxW(h, L"폴더를 만들 수 없습니다.", APP_TITLE, MB_ICONERROR); return FALSE; }
    }

    GetDlgItemTextW(h, IDC_SET_GEO_DENY, geoRaw, 128);
    if (!NormCountryList(geoRaw, geoDeny, 128)) {
        MessageBoxW(h, L"차단 국가는 두 글자 국가 코드를 쉼표로 구분해 입력하세요. (예: CN,RU)", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_GEO_DENY));
        return FALSE;
    }
    GetDlgItemTextW(h, IDC_SET_GEO_ALLOW, geoRaw, 128);
    if (!NormCountryList(geoRaw, geoAllow, 128)) {
        MessageBoxW(h, L"허용 국가는 두 글자 국가 코드를 쉼표로 구분해 입력하세요. (예: KR,JP)", APP_TITLE, MB_ICONWARNING);
        SetFocus(GetDlgItem(h, IDC_SET_GEO_ALLOW));
        return FALSE;
    }
    SetDlgItemTextW(h, IDC_SET_GEO_DENY, geoDeny);
    SetDlgItemTextW(h, IDC_SET_GEO_ALLOW, geoAllow);
    if (IsDlgButtonChecked(h, IDC_SET_GEO) == BST_CHECKED && !geoDeny[0] && !geoAllow[0]) {
        MessageBoxW(h, L"국가 차단을 켰지만 차단 국가와 허용 국가가 모두 비어 있어 아무것도 막지 않습니다.", APP_TITLE, MB_ICONINFORMATION);
    }

    oldRun = Eng_IsRunning();
    EnterCriticalSection(&g_cfgLock);
    if (oldRun && (g_cfg.port != port || wcscmp(g_cfg.bindIp, bind) != 0)) restart = TRUE;
    g_cfg.port        = port;
    WCPY(g_cfg.bindIp, bind);
    g_cfg.maxSessions = (int)GetDlgItemInt(h, IDC_SET_MAXSESS, NULL, FALSE);
    g_cfg.idleMin     = (int)GetDlgItemInt(h, IDC_SET_IDLE, NULL, FALSE);
    g_cfg.pasvMin     = pmin;
    g_cfg.pasvMax     = pmax;
    WCPY(g_cfg.pasvIp, pasvIp);
    g_cfg.hammerFails  = (int)GetDlgItemInt(h, IDC_SET_HAMMER_N, NULL, FALSE);
    g_cfg.hammerBanMin = (int)GetDlgItemInt(h, IDC_SET_HAMMER_MIN, NULL, FALSE);
    g_cfg.autoStart      = IsDlgButtonChecked(h, IDC_SET_AUTOSTART) == BST_CHECKED;
    g_cfg.startMinimized = IsDlgButtonChecked(h, IDC_SET_STARTMIN) == BST_CHECKED;
    g_cfg.runAtLogon     = IsDlgButtonChecked(h, IDC_SET_RUNLOGON) == BST_CHECKED;
    g_cfg.logToFile      = IsDlgButtonChecked(h, IDC_SET_LOGFILE) == BST_CHECKED;
    g_cfg.utf8           = IsDlgButtonChecked(h, IDC_SET_UTF8) == BST_CHECKED;
    g_cfg.showHidden     = IsDlgButtonChecked(h, IDC_SET_HIDDEN) == BST_CHECKED;
    g_cfg.tlsEnable      = IsDlgButtonChecked(h, IDC_SET_TLS) == BST_CHECKED;
    g_cfg.tlsRequire     = g_cfg.tlsEnable && IsDlgButtonChecked(h, IDC_SET_TLSREQ) == BST_CHECKED;
    {
        int v = (int)SendDlgItemMessageW(h, IDC_SET_TLSVER, CB_GETCURSEL, 0, 0);
        if (v < 0 || v > 2) v = 0;
        tlsVerChanged = (v != g_cfg.tlsVersion);
        g_cfg.tlsVersion = v;
    }
    WCPY(g_cfg.welcome, welcome);
    WCPY(g_cfg.signonFile, signon);
    WCPY(g_cfg.rootDir, root);
    g_cfg.geoEnable = IsDlgButtonChecked(h, IDC_SET_GEO) == BST_CHECKED;
    g_cfg.geoAuto   = IsDlgButtonChecked(h, IDC_SET_GEO_AUTO) == BST_CHECKED;
    WCPY(g_cfg.geoAllow, geoAllow);
    WCPY(g_cfg.geoDeny, geoDeny);
    LeaveCriticalSection(&g_cfgLock);

    Config_ApplyRunAtLogon(g_cfg.runAtLogon);
    Config_Save();
    SetDirty(PAGE_SETTINGS, FALSE);
    LogMsg(LOG_SYS, 0, L"서버 설정을 저장했습니다.");

    /* FTPS 를 켰는데 아직 인증서가 준비되지 않았으면 지금 준비 (새 접속부터 적용) */
    if (g_remote) {
        /* 서비스에 연결된 경우: 서비스가 Config_Save 직후 설정을 다시 읽고 TLS 도 스스로 준비한다 */
    } else if (g_cfg.tlsEnable && Tls_IsReady() && tlsVerChanged) {   /* 허용 버전 바뀜: 자격 증명 다시 만들기 */
        if (!Tls_InitServer())
            MessageBoxW(h, L"TLS 설정을 다시 적용하지 못했습니다. 로그를 확인하세요.", APP_TITLE, MB_ICONWARNING);
    } else if (g_cfg.tlsEnable && !Tls_IsReady()) {
        if (!Tls_InitServer())
            MessageBoxW(h, L"FTPS 인증서를 준비하지 못했습니다. 로그를 확인하세요.\n(일반 FTP 로는 계속 동작합니다)", APP_TITLE, MB_ICONWARNING);
    }
    SettingsPage_TlsUi(h);

    /* Windows 서비스 등록/해제 (체크 상태가 실제와 다를 때만, 관리자 확인 창이 뜸) */
    {
        BOOL wasRemote = g_remote;
        Svc_Apply(h, IsDlgButtonChecked(h, IDC_SET_SVC) == BST_CHECKED);
        Eng_Sync();                                /* 등록 상태에 맞춰 서비스에 연결하거나 이 창이 직접 실행 */
        if (g_remote != wasRemote) restart = FALSE; /* 방금 새로 시작했으므로 이미 새 설정으로 실행 중 */
    }
    SettingsPage_SvcUi(h);
    SettingsPage_GeoUi(h, FALSE);

    if (restart && MessageBoxW(h, L"포트/바인드 IP 가 바뀌었습니다.\n지금 서버를 다시 시작할까요?\n(접속 중인 세션은 끊어집니다)",
                               APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES) {
        Eng_Stop();
        Main_StartServer();
    }
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 가상 경로 (설정 페이지) */
static void Vp_Fill(HWND h, int sel)
{
    HWND lv = GetDlgItem(h, IDC_SET_VP_LIST);
    int  i;
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    EnterCriticalSection(&g_cfgLock);
    for (i = 0; i < g_cfg.nVPaths; i++) {
        int r = LvAddRow(lv, i, g_cfg.vpaths[i].name, i);
        LvSet(lv, r, 1, g_cfg.vpaths[i].phys);
        LvSet(lv, r, 2, g_cfg.vpaths[i].map);
    }
    LeaveCriticalSection(&g_cfgLock);
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    if (sel >= g_cfg.nVPaths) sel = g_cfg.nVPaths - 1;
    LvSelect(lv, sel);
}

typedef struct { VPATHDEF *d; BOOL fixedMap; } VPEDIT;

static INT_PTR CALLBACK VpEditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    VPEDIT   *e = (VPEDIT *)GetWindowLongPtrW(h, DWLP_USER);
    VPATHDEF *d = e ? e->d : NULL;
    switch (msg) {
    case WM_INITDIALOG:
        e = (VPEDIT *)lp;
        d = e->d;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)e);
        if (e->fixedMap) {                       /* 처음 설정 창: 연결 위치는 루트로 고정 */
            RECT rc;
            int  dy;
            ShowWindow(GetDlgItem(h, IDC_VP_MAPLBL), SW_HIDE);
            ShowWindow(GetDlgItem(h, IDC_VP_MAP), SW_HIDE);
            ShowWindow(GetDlgItem(h, IDC_VP_MAP_BROWSE), SW_HIDE);
            SetRect(&rc, 0, 0, 0, 32);
            MapDialogRect(h, &rc);
            dy = rc.bottom;
            GetWindowRect(GetDlgItem(h, IDOK), &rc);
            MapWindowPoints(NULL, h, (POINT *)&rc, 2);
            SetWindowPos(GetDlgItem(h, IDOK), NULL, rc.left, rc.top - dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            GetWindowRect(GetDlgItem(h, IDCANCEL), &rc);
            MapWindowPoints(NULL, h, (POINT *)&rc, 2);
            SetWindowPos(GetDlgItem(h, IDCANCEL), NULL, rc.left, rc.top - dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            GetWindowRect(h, &rc);
            SetWindowPos(h, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top - dy, SWP_NOMOVE | SWP_NOZORDER);
        }
        SendDlgItemMessageW(h, IDC_VP_PHYS, EM_LIMITTEXT, MAX_PATH - 1, 0);
        SendDlgItemMessageW(h, IDC_VP_MAP, EM_LIMITTEXT, MAX_PATH - 1, 0);
        SendDlgItemMessageW(h, IDC_VP_NAME, EM_LIMITTEXT, NAME_LEN - 1, 0);
        SetDlgItemTextW(h, IDC_VP_PHYS, d->phys);
        SetDlgItemTextW(h, IDC_VP_MAP, d->map[0] ? d->map : HOME_VAR);
        SetDlgItemTextW(h, IDC_VP_NAME, d->name);
        return TRUE;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_VP_PHYS_BROWSE: {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_VP_PHYS, p, MAX_PATH);
            if (wcschr(p, L'%')) p[0] = 0;
            if (BrowseFolder(h, L"FTP 에서 보이게 할 실제 디스크·폴더를 선택하세요.", p)) {
                WCHAR n[NAME_LEN];
                SetDlgItemTextW(h, IDC_VP_PHYS, p);
                GetDlgItemTextW(h, IDC_VP_NAME, n, NAME_LEN);
                TrimW(n);
                if (!n[0]) {                     /* 보일 이름이 비었으면 폴더 이름(또는 "H드라이브")으로 */
                    const WCHAR *bn = wcsrchr(p, L'\\');
                    if (bn && bn[1]) wcsncpy(n, bn + 1, NAME_LEN - 1);
                    else _snwprintf(n, NAME_LEN, L"%c드라이브", towupper(p[0]));
                    n[NAME_LEN - 1] = 0;
                    SetDlgItemTextW(h, IDC_VP_NAME, n);
                }
            }
            return TRUE;
        }
        case IDC_VP_MAP_BROWSE: {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_VP_MAP, p, MAX_PATH);
            if (wcschr(p, L'%')) WCPY(p, g_cfg.rootDir);
            if (BrowseFolder(h, L"가상 폴더가 보일 위치(사용자 홈 또는 그 안의 폴더)를 선택하세요.", p)) SetDlgItemTextW(h, IDC_VP_MAP, p);
            return TRUE;
        }
        case IDOK: {
            VPATHDEF t;
            GetDlgItemTextW(h, IDC_VP_PHYS, t.phys, MAX_PATH);
            GetDlgItemTextW(h, IDC_VP_MAP, t.map, MAX_PATH);
            GetDlgItemTextW(h, IDC_VP_NAME, t.name, NAME_LEN);
            TrimW(t.phys); TrimW(t.map); TrimW(t.name);
            if (e->fixedMap) WCPY(t.map, L"-");
            if (!t.phys[0] || !t.map[0] || !t.name[0]) {
                MessageBoxW(h, L"보일 이름과 실제 경로를 입력하세요.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            if (wcspbrk(t.name, L"\\/:*?\"<>|") || wcscmp(t.name, L".") == 0 || wcscmp(t.name, L"..") == 0) {
                MessageBoxW(h, L"표시 이름에는 \\ / : * ? \" < > | 를 쓸 수 없습니다.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            if (!wcschr(t.phys, L'%')) {
                NormalizeDirPath(t.phys);
                if (!DirExists(t.phys)) {
                    int a = MessageBoxW(h, L"실제 경로 폴더가 없습니다. 지금 만들까요?\n\n"
                                           L"[예] 폴더를 만들고 저장\n[아니요] 그냥 저장 (없는 동안에는 FTP 목록에 안 보임)",
                                        APP_TITLE, MB_YESNOCANCEL | MB_ICONQUESTION);
                    if (a == IDCANCEL) return TRUE;
                    if (a == IDYES && !EnsureDir(t.phys)) {
                        MessageBoxW(h, L"폴더를 만들 수 없습니다. 드라이브를 확인하세요.", APP_TITLE, MB_ICONERROR);
                        return TRUE;
                    }
                }
            }
            if (e->fixedMap) WCPY(t.map, d->map);
            else if (!wcschr(t.map, L'%')) NormalizeDirPath(t.map);
            *d = t;
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

BOOL Vp_EditDialog(HWND owner, VPATHDEF *d, BOOL fixedMap)
{
    VPEDIT e;
    e.d = d;
    e.fixedMap = fixedMap;
    return DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_VPATH), owner, VpEditProc, (LPARAM)&e) == IDOK;
}

static void Vp_Command(HWND h, int id)
{
    HWND lv = GetDlgItem(h, IDC_SET_VP_LIST);
    int  sel = LvSel(lv), i;
    VPATHDEF d;

    if (id == IDC_SET_VP_ADD) {
        if (g_cfg.nVPaths >= MAX_VPATHS) {
            MessageBoxW(h, L"가상 경로는 최대 16개까지 만들 수 있습니다.", APP_TITLE, MB_ICONWARNING);
            return;
        }
        ZeroMemory(&d, sizeof(d));
        if (!Vp_EditDialog(h, &d, FALSE)) return;
        EnterCriticalSection(&g_cfgLock);
        g_cfg.vpaths[g_cfg.nVPaths] = d;
        sel = g_cfg.nVPaths++;
        LeaveCriticalSection(&g_cfgLock);
    } else if (id == IDC_SET_VP_EDIT) {
        if (sel < 0 || sel >= g_cfg.nVPaths) return;
        d = g_cfg.vpaths[sel];
        if (!Vp_EditDialog(h, &d, FALSE)) return;
        EnterCriticalSection(&g_cfgLock);
        g_cfg.vpaths[sel] = d;
        LeaveCriticalSection(&g_cfgLock);
    } else if (id == IDC_SET_VP_DEL) {
        WCHAR m[MAX_PATH + 96];
        if (sel < 0 || sel >= g_cfg.nVPaths) return;
        _snwprintf(m, MAX_PATH + 96, L"가상 경로 '%s' (%s) 를 삭제할까요?\n실제 폴더와 파일은 지워지지 않습니다.",
                   g_cfg.vpaths[sel].name, g_cfg.vpaths[sel].phys);
        m[MAX_PATH + 95] = 0;
        if (MessageBoxW(h, m, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
        EnterCriticalSection(&g_cfgLock);
        for (i = sel; i < g_cfg.nVPaths - 1; i++) g_cfg.vpaths[i] = g_cfg.vpaths[i + 1];
        g_cfg.nVPaths--;
        LeaveCriticalSection(&g_cfgLock);
    } else return;

    Config_Save();
    Vp_Fill(h, sel);
    LogMsg(LOG_SYS, 0, L"가상 경로를 바꿨습니다. 다음 로그인부터 적용됩니다.");
}

static INT_PTR CALLBACK SettingsPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    if (Scroll_Handle(h, PAGE_SETTINGS, msg, wp)) return TRUE;
    switch (msg) {
    case WM_TIMER:
        if (wp == 77) {
            WCHAR t[200];
            Eng_GeoStatus(FALSE, t, 200);
            SetDlgItemTextW(h, IDC_SET_GEO_INFO, t);
            if (!wcsstr(t, L"갱신 중")) KillTimer(h, 77);
            return TRUE;
        }
        break;
    case WM_INITDIALOG:
        InitPageCommon(h);
        Scroll_Init(h, PAGE_SETTINGS);
        SendDlgItemMessageW(h, IDC_SET_GEO_DENY, EM_LIMITTEXT, 120, 0);
        SendDlgItemMessageW(h, IDC_SET_GEO_ALLOW, EM_LIMITTEXT, 120, 0);
        SendDlgItemMessageW(h, IDC_SET_WELCOME, EM_LIMITTEXT, 250, 0);
        SendDlgItemMessageW(h, IDC_SET_PASVIP, EM_LIMITTEXT, 120, 0);
        SendDlgItemMessageW(h, IDC_SET_BINDIP, EM_LIMITTEXT, 60, 0);
        SendDlgItemMessageW(h, IDC_SET_ROOT, EM_LIMITTEXT, MAX_PATH - 1, 0);
        SendDlgItemMessageW(h, IDC_SET_SIGNON, EM_LIMITTEXT, MAX_PATH - 1, 0);
        {
            HWND lv = GetDlgItem(h, IDC_SET_VP_LIST);
            LvInit(lv);
            LvAddCol(lv, 0, L"표시 이름", 56);
            LvAddCol(lv, 1, L"실제 경로", 110);
            LvAddCol(lv, 2, L"연결 위치", 98);
            Vp_Fill(h, 0);
        }
        return TRUE;
    case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)lp;
        if (nm->idFrom == IDC_SET_VP_LIST && nm->code == NM_DBLCLK) { Vp_Command(h, IDC_SET_VP_EDIT); return TRUE; }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_APPLY)  { SettingsPage_Apply(); return TRUE; }
        if (id == IDC_REVERT) { SettingsPage_Load(); return TRUE; }
        if ((id == IDC_SET_VP_ADD || id == IDC_SET_VP_EDIT || id == IDC_SET_VP_DEL) && code == BN_CLICKED) {
            Vp_Command(h, id);
            return TRUE;
        }
        if (id == IDC_SET_ROOT_BROWSE) {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_SET_ROOT, p, MAX_PATH);
            if (BrowseFolder(h, L"새 사용자의 기본 홈 폴더를 선택하세요.", p)) SetDlgItemTextW(h, IDC_SET_ROOT, p);
            return TRUE;
        }
        if (id == IDC_SET_SIGNON_BROWSE && code == BN_CLICKED) {
            WCHAR p[MAX_PATH];
            OPENFILENAMEW of;
            {
                WCHAR cur[MAX_PATH];
                GetDlgItemTextW(h, IDC_SET_SIGNON, cur, MAX_PATH);
                TrimW(cur);
                ExeRelToFull(cur, p, MAX_PATH);
            }
            ZeroMemory(&of, sizeof(of));
            of.lStructSize = sizeof(of);
            of.hwndOwner   = h;
            of.lpstrFilter = L"텍스트 파일 (*.txt)\0*.txt\0모든 파일 (*.*)\0*.*\0";
            of.lpstrFile   = p;
            of.nMaxFile    = MAX_PATH;
            of.lpstrTitle  = L"로그인 메시지 파일 선택";
            of.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
            if (GetOpenFileNameW(&of)) {
                WCHAR rel[MAX_PATH];
                FullToExeRel(p, rel, MAX_PATH);                 /* 실행 폴더 안이면 상대 경로 */
                SetDlgItemTextW(h, IDC_SET_SIGNON, rel);
            }
            return TRUE;
        }
        if (id == IDC_SET_SIGNON_TEST && code == BN_CLICKED) {
            WCHAR p[MAX_PATH], *t;
            GetDlgItemTextW(h, IDC_SET_SIGNON, p, MAX_PATH);
            TrimW(p);
            if (!p[0]) { MessageBoxW(h, L"파일을 먼저 지정하세요.", APP_TITLE, MB_ICONINFORMATION); return TRUE; }
            t = Server_BuildSignon(p, L"사용자", L"192.168.0.10");
            if (!t) { MessageBoxW(h, L"파일을 읽을 수 없습니다. (64KB 이하 텍스트 파일)", APP_TITLE, MB_ICONWARNING); return TRUE; }
            MessageBoxW(h, t, L"로그인 메시지 미리보기 (이름·IP 는 예시 값)", MB_OK);
            free(t);
            return TRUE;
        }
        if ((id == IDC_SET_GEO_DENYPICK || id == IDC_SET_GEO_ALLOWPICK) && code == BN_CLICKED) {
            BOOL  deny = (id == IDC_SET_GEO_DENYPICK);
            int   eid  = deny ? IDC_SET_GEO_DENY : IDC_SET_GEO_ALLOW;
            WCHAR cur[128];
            GetDlgItemTextW(h, eid, cur, 128);
            if (GeoPick_Run(h, deny ? L"차단할 국가 선택" : L"허용할 국가 선택", cur, 128))
                SetDlgItemTextW(h, eid, cur);
            return TRUE;
        }
        if (id == IDC_SET_GEO_REC && code == BN_CLICKED) {
            GeoRec_Show(h);
            return TRUE;
        }
        if (id == IDC_SET_GEO_UPD && code == BN_CLICKED) {
            SettingsPage_GeoUi(h, TRUE);
            SetTimer(h, 77, 2000, NULL);                 /* 갱신이 끝날 때까지 상태 글 새로고침 */
            return TRUE;
        }
        if (id == IDC_SET_TLSSELECT && code == BN_CLICKED) {
            if (Tls_SelectCertificate(h)) {
                SettingsPage_TlsUi(h);
                MessageBoxW(h, L"인증서를 바꿨습니다. 새 접속부터 적용됩니다.", APP_TITLE, MB_ICONINFORMATION);
                Svc_OfferCertSync(h);
            }
            return TRUE;
        }
        if (id == IDC_SET_TLSNEW && code == BN_CLICKED) {
            WCHAR yb[16], msg[256];
            int   years;
            EnterCriticalSection(&g_cfgLock);
            years = g_cfg.tlsYears;
            LeaveCriticalSection(&g_cfgLock);
            _snwprintf(yb, 16, L"%d", years);
            yb[15] = 0;
            if (!InputBox(h, L"새 인증서 만들기", L"인증서 유효기간 (년, 1 ~ 99):", yb, 16)) return TRUE;
            years = _wtoi(yb);
            if (years < 1 || years > 99) {
                MessageBoxW(h, L"유효기간은 1 ~ 99 년 사이로 입력하세요.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            _snwprintf(msg, 256, L"유효기간 %d년짜리 새 자체 서명 인증서를 만들까요?\n\n"
                                 L"이전에 이 프로그램이 만든 자체 서명 인증서는 지워집니다.\n"
                                 L"클라이언트(FileZilla 등)에서 새 인증서를 한 번 더 신뢰해야 합니다.", years);
            msg[255] = 0;
            if (MessageBoxW(h, msg, APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                HCURSOR old = SetCursor(LoadCursor(NULL, IDC_WAIT));
                BOOL ok = Tls_CreateSelfSigned(years);
                SetCursor(old);
                SettingsPage_TlsUi(h);
                if (!ok) MessageBoxW(h, L"인증서를 만들지 못했습니다. 로그를 확인하세요.", APP_TITLE, MB_ICONERROR);
                else Svc_OfferCertSync(h);
            }
            return TRUE;
        }
        if (id == IDC_SET_TLS && code == BN_CLICKED)
            EnableWindow(GetDlgItem(h, IDC_SET_TLSREQ), IsDlgButtonChecked(h, IDC_SET_TLS) == BST_CHECKED);
        if ((code == EN_CHANGE) || (code == BN_CLICKED && ((id >= IDC_SET_AUTOSTART && id <= IDC_SET_HIDDEN) ||
                                                            id == IDC_SET_TLS || id == IDC_SET_TLSREQ || id == IDC_SET_SVC ||
                                                            id == IDC_SET_GEO || id == IDC_SET_GEO_AUTO)))
            MarkDirty(PAGE_SETTINGS);
        if (id == IDC_SET_TLSVER && code == CBN_SELCHANGE && !s_loading)
            MarkDirty(PAGE_SETTINGS);
        break;
    }
    }
    return FALSE;
}

/* ================================================================== */
/*  사용자 / 그룹 추가·복사·삭제                                       */
/*  (그룹은 USERACCT 를 그대로 쓰고, 인덱스에 GROUP_FLAG 를 붙여 구분)  */
/* ================================================================== */
static BOOL s_editGroup;            /* 사용자 페이지가 그룹을 편집 중 */
static int  s_listMode = -1;        /* 목록 페이지: 0 = 사용자, 1 = 그룹 */

static BOOL ValidateName(HWND owner, WCHAR *name, int exceptIdx, BOOL group)
{
    int idx;
    TrimW(name);
    if (!name[0]) {
        MessageBoxW(owner, group ? L"그룹 이름을 입력하세요." : L"사용자 이름을 입력하세요.", APP_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    if (wcspbrk(name, L" \t/\\:*?\"<>|%")) {
        MessageBoxW(owner, L"이름에 공백이나 / \\ : * ? \" < > | % 문자는 쓸 수 없습니다.", APP_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    EnterCriticalSection(&g_cfgLock);
    idx = group ? Config_FindGroup(name) : Config_FindUser(name);
    LeaveCriticalSection(&g_cfgLock);
    if (idx >= 0 && idx != exceptIdx) {
        MessageBoxW(owner, group ? L"같은 이름의 그룹이 이미 있습니다." : L"같은 이름의 사용자가 이미 있습니다.",
                    APP_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    return TRUE;
}

static BOOL PathUnder(const WCHAR *path, const WCHAR *base);

/* 가상 경로로 연결된 실제 폴더(또는 그 안)인가 → 홈 밖이어도 규칙이 유효 */
static BOOL VpCovers(const WCHAR *path)
{
    int  i;
    BOOL r = FALSE;
    EnterCriticalSection(&g_cfgLock);
    for (i = 0; i < g_cfg.nVPaths && !r; i++) {
        WCHAR p[MAX_PATH];
        WCPY(p, g_cfg.vpaths[i].phys);
        NormalizeDirPath(p);
        if (PathUnder(path, p)) r = TRUE;
    }
    LeaveCriticalSection(&g_cfgLock);
    return r;
}

/* 규칙 목록 r 이 path 를 덮는가 (%USER% 는 user 로 치환해서 비교) */
static BOOL RulesCover(const USERACCT *r, const WCHAR *user, const WCHAR *path)
{
    WCHAR p[MAX_PATH];
    int   i;
    for (i = 0; i < r->nDir; i++) {
        ExpandUserVar(r->dir[i].path, user, p, MAX_PATH);
        NormalizeDirPath(p);
        if (_wcsicmp(p, path) == 0) return TRUE;
        if ((r->dir[i].perm & P_INHERIT) && PathUnder(path, p)) return TRUE;
    }
    return FALSE;
}

/* 사용자 u (+그룹 g) 의 실제 홈이 규칙으로 덮이는가 */
static BOOL HomeCovered(const USERACCT *u, const USERACCT *g)
{
    WCHAR home[MAX_PATH];
    ExpandUserVar(u->home[0] ? u->home : (g ? g->home : L""), u->name, home, MAX_PATH);
    NormalizeDirPath(home);
    if (!home[0]) return FALSE;
    return RulesCover(u, u->name, home) || (g && RulesCover(g, u->name, home));
}

/* --- 새 사용자 대화상자 (이름 + 그룹 + 홈) --- */
typedef struct { WCHAR name[NAME_LEN], group[NAME_LEN], home[MAX_PATH]; } NEWUSERDATA;

static void NewUser_DefaultHome(HWND h)
{
    WCHAR grp[NAME_LEN], home[MAX_PATH];
    int   gi = -1, sel = (int)SendDlgItemMessageW(h, IDC_NU_GROUP, CB_GETCURSEL, 0, 0);
    home[0] = 0;
    if (sel > 0) SendDlgItemMessageW(h, IDC_NU_GROUP, CB_GETLBTEXT, sel, (LPARAM)grp); else grp[0] = 0;
    EnterCriticalSection(&g_cfgLock);
    if (grp[0]) gi = Config_FindGroup(grp);
    if (gi >= 0 && g_cfg.groups[gi].home[0]) WCPY(home, g_cfg.groups[gi].home);
    else _snwprintf(home, MAX_PATH, L"%s\\%s", g_cfg.rootDir, USER_VAR);
    LeaveCriticalSection(&g_cfgLock);
    home[MAX_PATH - 1] = 0;
    SetDlgItemTextW(h, IDC_NU_HOME, home);
}

static INT_PTR CALLBACK NewUserProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    NEWUSERDATA *d = (NEWUSERDATA *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG: {
        int i;
        d = (NEWUSERDATA *)lp;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)d);
        SendDlgItemMessageW(h, IDC_NU_NAME, EM_LIMITTEXT, NAME_LEN - 1, 0);
        SendDlgItemMessageW(h, IDC_NU_HOME, EM_LIMITTEXT, MAX_PATH - 1, 0);
        SendDlgItemMessageW(h, IDC_NU_GROUP, CB_ADDSTRING, 0, (LPARAM)L"(없음)");
        EnterCriticalSection(&g_cfgLock);
        for (i = 0; i < g_cfg.nGroups; i++)
            SendDlgItemMessageW(h, IDC_NU_GROUP, CB_ADDSTRING, 0, (LPARAM)g_cfg.groups[i].name);
        LeaveCriticalSection(&g_cfgLock);
        SendDlgItemMessageW(h, IDC_NU_GROUP, CB_SETCURSEL, 0, 0);
        NewUser_DefaultHome(h);
        SetFocus(GetDlgItem(h, IDC_NU_NAME));
        return FALSE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_NU_GROUP:
            if (HIWORD(wp) == CBN_SELCHANGE) NewUser_DefaultHome(h);
            return TRUE;
        case IDC_NU_BROWSE: {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_NU_HOME, p, MAX_PATH);
            if (wcschr(p, L'%')) p[0] = 0;
            if (BrowseFolder(h, L"홈 디렉터리를 선택하세요.", p)) SetDlgItemTextW(h, IDC_NU_HOME, p);
            return TRUE;
        }
        case IDOK: {
            int sel;
            GetDlgItemTextW(h, IDC_NU_NAME, d->name, NAME_LEN);
            if (!ValidateName(h, d->name, -1, FALSE)) { SetFocus(GetDlgItem(h, IDC_NU_NAME)); return TRUE; }
            GetDlgItemTextW(h, IDC_NU_HOME, d->home, MAX_PATH);
            NormalizeDirPath(d->home);
            if (!d->home[0]) {
                MessageBoxW(h, L"홈 디렉터리를 입력하세요.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            sel = (int)SendDlgItemMessageW(h, IDC_NU_GROUP, CB_GETCURSEL, 0, 0);
            if (sel > 0) SendDlgItemMessageW(h, IDC_NU_GROUP, CB_GETLBTEXT, sel, (LPARAM)d->group);
            else d->group[0] = 0;
            EndDialog(h, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(h, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

static void NewGroup(HWND owner)
{
    WCHAR    name[NAME_LEN] = L"";
    USERACCT *g;
    int      idx = -1;

    if (g_cfg.nGroups >= MAX_GROUPS) { MessageBoxW(owner, L"그룹을 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return; }
    for (;;) {
        if (!InputBox(owner, L"새 그룹", L"새 그룹 이름 (예: ADMIN, USER):", name, NAME_LEN)) return;
        if (ValidateName(owner, name, -1, TRUE)) break;
    }
    g = (USERACCT *)calloc(1, sizeof(USERACCT));
    if (!g) return;
    WCPY(g->name, name);
    EnterCriticalSection(&g_cfgLock);
    /* 기본값: 구성원마다 개인 홈 D:\ftp\<사용자>, 그 안에서 전체 권한 */
    _snwprintf(g->home, MAX_PATH, L"%s\\%s", g_cfg.rootDir, USER_VAR);
    g->home[MAX_PATH - 1] = 0;
    WCPY(g->dir[0].path, g->home);
    g->dir[0].perm = P_FULL;
    g->nDir = 1;
    if (g_cfg.nGroups < MAX_GROUPS) {
        idx = g_cfg.nGroups++;
        g_cfg.groups[idx] = *g;
    }
    LeaveCriticalSection(&g_cfgLock);
    free(g);
    if (idx < 0) return;
    Config_Save();
    LogMsg(LOG_SYS, 0, L"그룹 '%s' 추가", name);
    Main_RebuildUserTree(idx | GROUP_FLAG);
    MessageBoxW(owner, L"그룹을 추가했습니다.\n\n"
                       L"기본 홈: <기본 홈 폴더>\\%USER%  (구성원마다 개인 폴더, 첫 접속 때 자동 생성)\n"
                       L"기본 규칙: 그 폴더에 전체 권한\n\n"
                       L"[디렉터리 접근] 탭에서 공용 폴더 등을 추가하고 [적용]을 누르세요.\n"
                       L"경로에 %USER% 를 쓰면 로그인한 사용자 이름으로 바뀝니다.",
                APP_TITLE, MB_ICONINFORMATION);
}

void Users_New(HWND owner, BOOL group)
{
    NEWUSERDATA d;
    USERACCT   *u, *g = NULL;
    WCHAR       msg[600];
    int         idx = -1, gi;
    BOOL        covered;

    if (group) { NewGroup(owner); return; }
    if (g_cfg.nUsers >= MAX_USERS) { MessageBoxW(owner, L"사용자를 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return; }
    ZeroMemory(&d, sizeof(d));
    if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_NEWUSER), owner, NewUserProc, (LPARAM)&d) != IDOK) return;

    u = (USERACCT *)calloc(2, sizeof(USERACCT));
    if (!u) return;
    WCPY(u->name, d.name);
    WCPY(u->group, d.group);
    {
        WCHAR gh[MAX_PATH];
        gh[0] = 0;
        EnterCriticalSection(&g_cfgLock);
        gi = d.group[0] ? Config_FindGroup(d.group) : -1;
        if (gi >= 0) WCPY(gh, g_cfg.groups[gi].home);
        LeaveCriticalSection(&g_cfgLock);
        NormalizeDirPath(gh);
        if (gh[0] && _wcsicmp(gh, d.home) == 0) {
            u->home[0] = 0;                             /* 그룹 기본 홈을 따라감 (그룹 홈을 바꾸면 같이 바뀜) */
        } else {
            ExpandUserVar(d.home, d.name, u->home, MAX_PATH);   /* 따로 지정한 홈은 실제 경로로 저장 */
            NormalizeDirPath(u->home);
        }
    }
    if (!d.group[0]) {                                  /* 그룹 없음: 홈에 전체 권한 */
        WCPY(u->dir[0].path, u->home);
        u->dir[0].perm = P_FULL;
        u->nDir = 1;
    }
    EnterCriticalSection(&g_cfgLock);
    gi = Config_FindGroup(d.group);
    if (gi >= 0) { g = u + 1; *g = g_cfg.groups[gi]; }
    if (g_cfg.nUsers < MAX_USERS) {
        idx = g_cfg.nUsers++;
        g_cfg.users[idx] = *u;
    }
    LeaveCriticalSection(&g_cfgLock);
    covered = HomeCovered(u, g);
    if (idx >= 0) {
        Config_Save();
        LogMsg(LOG_SYS, 0, L"사용자 '%s' 추가 (홈: %s%s%s)", u->name, u->home[0] ? u->home : L"그룹 기본",
               d.group[0] ? L", 그룹: " : L"", d.group);
    }
    _snwprintf(msg, 600, L"사용자 '%s' 을(를) 추가했습니다.\n\n홈: %s\n(없으면 첫 접속 때 자동으로 만들어집니다)\n%s%s%s\n"
                         L"[계정] 탭에서 비밀번호를 입력하고 [적용]을 누르세요.\n(비밀번호가 없으면 아무 비밀번호로나 로그인됩니다)%s",
               u->name, u->home[0] ? u->home : L"그룹 기본 홈 사용", d.group[0] ? L"그룹: " : L"", d.group, d.group[0] ? L" (그룹의 디렉터리·IP 규칙과 제한 상속)\n" : L"",
               covered ? L"" : L"\n\n※ 홈 디렉터리에 대한 접근 규칙이 없습니다. [디렉터리 접근] 탭에서 추가하세요.");
    msg[599] = 0;
    free(u);
    if (idx < 0) return;
    Main_RebuildUserTree(idx);
    UserPage_ShowTab(UT_ACCOUNT);
    SetFocus(GetDlgItem(s_hTab[UT_ACCOUNT], IDC_ACC_PASS));
    MessageBoxW(owner, msg, APP_TITLE, covered ? MB_ICONINFORMATION : MB_ICONWARNING);
}

void Users_Copy(HWND owner, int src)
{
    WCHAR    name[NAME_LEN];
    USERACCT *u;
    BOOL     group = IS_GROUP_IDX(src);
    int      si = GIDX(src), idx = -1;

    if (group ? g_cfg.nGroups >= MAX_GROUPS : g_cfg.nUsers >= MAX_USERS) {
        MessageBoxW(owner, L"더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    u = (USERACCT *)calloc(1, sizeof(USERACCT));
    if (!u) return;
    EnterCriticalSection(&g_cfgLock);
    if (si < 0 || si >= (group ? g_cfg.nGroups : g_cfg.nUsers)) { LeaveCriticalSection(&g_cfgLock); free(u); return; }
    *u = group ? g_cfg.groups[si] : g_cfg.users[si];
    LeaveCriticalSection(&g_cfgLock);
    _snwprintf(name, NAME_LEN, L"%s_2", u->name);
    name[NAME_LEN - 1] = 0;
    for (;;) {
        if (!InputBox(owner, group ? L"그룹 복사" : L"사용자 복사", group ? L"복사본 그룹 이름:" : L"복사본 사용자 이름:", name, NAME_LEN)) { free(u); return; }
        if (ValidateName(owner, name, -1, group)) break;
    }
    WCPY(u->name, name);
    EnterCriticalSection(&g_cfgLock);
    if (group && g_cfg.nGroups < MAX_GROUPS)      { idx = g_cfg.nGroups++; g_cfg.groups[idx] = *u; }
    else if (!group && g_cfg.nUsers < MAX_USERS)  { idx = g_cfg.nUsers++;  g_cfg.users[idx]  = *u; }
    LeaveCriticalSection(&g_cfgLock);
    free(u);
    if (idx < 0) return;
    Config_Save();
    LogMsg(LOG_SYS, 0, L"%s 복사 → '%s'", group ? L"그룹" : L"사용자", name);
    Main_RebuildUserTree(group ? (idx | GROUP_FLAG) : idx);
}

void Users_Delete(HWND owner, int idx)
{
    WCHAR name[NAME_LEN], m[300];
    BOOL  group = IS_GROUP_IDX(idx);
    int   i = GIDX(idx), k, members = 0;

    EnterCriticalSection(&g_cfgLock);
    if (i < 0 || i >= (group ? g_cfg.nGroups : g_cfg.nUsers)) { LeaveCriticalSection(&g_cfgLock); return; }
    WCPY(name, group ? g_cfg.groups[i].name : g_cfg.users[i].name);
    if (group)
        for (k = 0; k < g_cfg.nUsers; k++)
            if (_wcsicmp(g_cfg.users[k].group, name) == 0) members++;
    LeaveCriticalSection(&g_cfgLock);

    if (group)
        _snwprintf(m, 300, L"그룹 '%s' 을(를) 삭제하시겠습니까?\n\n소속 사용자 %d명은 그룹 없음으로 바뀌고,\n그룹에서 받던 디렉터리·IP 규칙과 제한이 사라집니다.", name, members);
    else
        _snwprintf(m, 300, L"사용자 '%s' 을(를) 삭제하시겠습니까?\n(홈 폴더의 파일은 지우지 않습니다)", name);
    m[299] = 0;
    if (MessageBoxW(owner, m, APP_TITLE, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;

    EnterCriticalSection(&g_cfgLock);
    if (group) {
        if (i < g_cfg.nGroups) {
            memmove(&g_cfg.groups[i], &g_cfg.groups[i + 1], (g_cfg.nGroups - i - 1) * sizeof(USERACCT));
            g_cfg.nGroups--;
        }
        for (k = 0; k < g_cfg.nUsers; k++)
            if (_wcsicmp(g_cfg.users[k].group, name) == 0) g_cfg.users[k].group[0] = 0;
    } else if (i < g_cfg.nUsers) {
        memmove(&g_cfg.users[i], &g_cfg.users[i + 1], (g_cfg.nUsers - i - 1) * sizeof(USERACCT));
        g_cfg.nUsers--;
    }
    LeaveCriticalSection(&g_cfgLock);
    Config_Save();
    LogMsg(LOG_SYS, 0, L"%s '%s' 삭제", group ? L"그룹" : L"사용자", name);

    s_editIdx = -1;
    SetDirty(PAGE_USER, FALSE);
    Main_RebuildUserTree(group ? -3 : -2);
    UsersPage_Refresh();
}

/* ================================================================== */
/*  페이지: 사용자 목록 / 그룹 목록 (같은 페이지, 모드로 구분)          */
/* ================================================================== */
void UsersPage_SetMode(BOOL groups)
{
    HWND h = s_hPage[PAGE_USERS], lv;
    int  mode = groups ? 1 : 0;
    if (!h || mode == s_listMode) return;
    s_listMode = mode;
    lv = GetDlgItem(h, IDC_USERS_LIST);
    while (ListView_DeleteColumn(lv, 0)) ;
    ListView_DeleteAllItems(lv);
    if (groups) {
        LvAddCol(lv, 0, L"그룹", 70);
        LvAddCol(lv, 1, L"구성원", 40);
        LvAddCol(lv, 2, L"기본 홈 디렉터리", 150);
        LvAddCol(lv, 3, L"디렉터리 규칙", 54);
        LvAddCol(lv, 4, L"IP 규칙", 40);
    } else {
        LvAddCol(lv, 0, L"사용자", 64);
        LvAddCol(lv, 1, L"그룹", 50);
        LvAddCol(lv, 2, L"상태", 40);
        LvAddCol(lv, 3, L"비밀번호", 54);
        LvAddCol(lv, 4, L"홈 디렉터리", 120);
        LvAddCol(lv, 5, L"동시 접속", 38);
    }
    SetDlgItemTextW(h, IDC_PAGE_TITLE, groups ? L"그룹" : L"사용자");
    SetDlgItemTextW(h, IDC_USERS_ADD, groups ? L"새 그룹..." : L"새 사용자...");
}

void UsersPage_Refresh(void)
{
    HWND lv;
    int  i, k, sel;
    WCHAR t[32];
    if (!s_hPage[PAGE_USERS]) return;
    if (s_listMode < 0) UsersPage_SetMode(FALSE);
    lv = GetDlgItem(s_hPage[PAGE_USERS], IDC_USERS_LIST);
    sel = LvSel(lv);
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    EnterCriticalSection(&g_cfgLock);
    if (s_listMode == 1) {
        for (i = 0; i < g_cfg.nGroups; i++) {
            USERACCT *g = &g_cfg.groups[i];
            int r = LvAddRow(lv, i, g->name, i), cnt = 0;
            for (k = 0; k < g_cfg.nUsers; k++) if (_wcsicmp(g_cfg.users[k].group, g->name) == 0) cnt++;
            _snwprintf(t, 32, L"%d", cnt);          LvSet(lv, r, 1, t);
            LvSet(lv, r, 2, g->home[0] ? g->home : L"(사용자별 지정)");
            _snwprintf(t, 32, L"%d", g->nDir);      LvSet(lv, r, 3, t);
            _snwprintf(t, 32, L"%d", g->nIp);       LvSet(lv, r, 4, t);
        }
    } else {
        for (i = 0; i < g_cfg.nUsers; i++) {
            USERACCT *u = &g_cfg.users[i];
            int r = LvAddRow(lv, i, u->name, i);
            LvSet(lv, r, 1, u->group[0] ? u->group : L"-");
            LvSet(lv, r, 2, u->disabled ? L"사용 안 함" : L"사용");
            LvSet(lv, r, 3, Config_HasPassword(u) ? L"설정됨" : L"없음(아무거나)");
            LvSet(lv, r, 4, u->home[0] ? u->home : L"(그룹 기본 홈)");
            if (u->maxSessions) _snwprintf(t, 32, L"%d", u->maxSessions); else WCPY(t, u->group[0] ? L"그룹 값" : L"무제한");
            LvSet(lv, r, 5, t);
        }
    }
    LeaveCriticalSection(&g_cfgLock);
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    if (sel >= ListView_GetItemCount(lv)) sel = ListView_GetItemCount(lv) - 1;
    LvSelect(lv, sel);
}

/* 선택 항목 (그룹 모드면 idx | GROUP_FLAG), 없으면 -1 */
int UsersPage_Selected(void)
{
    int i;
    if (!s_hPage[PAGE_USERS]) return -1;
    i = LvSel(GetDlgItem(s_hPage[PAGE_USERS], IDC_USERS_LIST));
    if (i < 0) return -1;
    return s_listMode == 1 ? (i | GROUP_FLAG) : i;
}

static INT_PTR CALLBACK UsersPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    static const int anchors[] = { IDC_USERS_ADD, IDC_USERS_COPY, IDC_USERS_DEL };
    switch (msg) {
    case WM_INITDIALOG: {
        s_hPage[PAGE_USERS] = h;
        InitPageCommon(h);
        LvInit(GetDlgItem(h, IDC_USERS_LIST));
        UsersPage_SetMode(FALSE);
        Anchor_Init(h, PAGE_USERS, IDC_USERS_LIST, anchors, 3);
        return TRUE;
    }
    case WM_SIZE:
        Anchor_Layout(h, PAGE_USERS);
        return TRUE;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->idFrom == IDC_USERS_LIST && nh->code == NM_DBLCLK) {
            int i = UsersPage_Selected();
            if (i >= 0) Main_SelectUser(i);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_USERS_ADD:  Users_New(h, s_listMode == 1); return TRUE;
        case IDC_USERS_COPY: {
            int i = UsersPage_Selected();
            if (i < 0) MessageBoxW(h, L"복사할 항목을 선택하세요.", APP_TITLE, MB_ICONINFORMATION);
            else Users_Copy(h, i);
            return TRUE;
        }
        case IDC_USERS_DEL: {
            int i = UsersPage_Selected();
            if (i < 0) MessageBoxW(h, L"삭제할 항목을 선택하세요.", APP_TITLE, MB_ICONINFORMATION);
            else Users_Delete(h, i);
            return TRUE;
        }
        }
        break;
    }
    return FALSE;
}

/* ================================================================== */
/*  페이지: 사용자 (탭)                                                */
/* ================================================================== */
static void Acc_UpdatePassNote(void)
{
    HWND t = s_hTab[UT_ACCOUNT];
    SetDlgItemTextW(t, IDC_ACC_PASSNOTE, Config_HasPassword(&s_edit)
        ? L"비밀번호는 암호화(SHA-256)되어 저장됩니다. 바꾸려면 새 비밀번호를 입력하세요. 모두 지우면 비밀번호 없이 로그인됩니다."
        : L"※ 비밀번호 없음 - 아무 비밀번호로나 로그인됩니다 (익명 계정용). 새 비밀번호를 입력하세요.");
}

/* 사용자 편집 중이면 계정 탭의 그룹 콤보에서 고른 그룹 규칙을 읽어 둠 */
static void Dirs_LoadGroupView(void)
{
    WCHAR grp[NAME_LEN];
    int   sel, gi = -1;
    s_grpViewOn = FALSE;
    if (s_editGroup) return;
    grp[0] = 0;
    sel = (int)SendDlgItemMessageW(s_hTab[UT_ACCOUNT], IDC_ACC_GROUP, CB_GETCURSEL, 0, 0);
    if (sel > 0) SendDlgItemMessageW(s_hTab[UT_ACCOUNT], IDC_ACC_GROUP, CB_GETLBTEXT, sel, (LPARAM)grp);
    if (!grp[0]) return;
    EnterCriticalSection(&g_cfgLock);
    gi = Config_FindGroup(grp);
    if (gi >= 0) { s_grpView = g_cfg.groups[gi]; s_grpViewOn = TRUE; }
    LeaveCriticalSection(&g_cfgLock);
}

/* 지금 편집 중인 계정의 실제 홈 (사용자: 비면 그룹 홈, %USER% 펼침 / 그룹: 원문 그대로) */
static void Dirs_EffHome(WCHAR *home)
{
    WCHAR raw[MAX_PATH], name[NAME_LEN];
    GetDlgItemTextW(s_hTab[UT_ACCOUNT], IDC_ACC_HOME, raw, MAX_PATH);
    NormalizeDirPath(raw);
    if (s_editGroup) { WCpy(home, MAX_PATH, raw); return; }   /* home: MAX_PATH */
    if (!raw[0] && s_grpViewOn) WCPY(raw, s_grpView.home);
    GetDlgItemTextW(s_hTab[UT_ACCOUNT], IDC_ACC_NAME, name, NAME_LEN);
    TrimW(name);
    ExpandUserVar(raw, name, home, MAX_PATH);
    NormalizeDirPath(home);
}

/* 규칙 경로가 홈 밖이면 접속해도 보이지 않음 */
static BOOL Dirs_Outside(const WCHAR *rulePath, const WCHAR *home)
{
    WCHAR p[MAX_PATH], name[NAME_LEN];
    if (!home[0]) return FALSE;
    if (s_editGroup) WCPY(p, rulePath);                   /* 그룹은 %USER% 원문끼리 비교 */
    else {
        GetDlgItemTextW(s_hTab[UT_ACCOUNT], IDC_ACC_NAME, name, NAME_LEN);
        TrimW(name);
        ExpandUserVar(rulePath, name, p, MAX_PATH);
    }
    NormalizeDirPath(p);
    /* 규칙이 홈 안쪽이거나, 홈을 포함하는 상위 폴더(상속으로 홈에 적용)거나, 가상 경로 대상이면 유효 */
    return !PathUnder(p, home) && !PathUnder(home, p) && !VpCovers(p);
}

/* 규칙 목록에서 path 에 적용되는 규칙 (가장 긴 경로, 하위는 상속 필요) */
static const DIRACCESS *Dirs_FindRule(const DIRACCESS *d, int n, const WCHAR *path, const WCHAR *uname)
{
    const DIRACCESS *best = NULL;
    size_t bestLen = 0;
    int i;
    for (i = 0; i < n; i++) {
        WCHAR rp[MAX_PATH];
        ExpandUserVar(d[i].path, uname, rp, MAX_PATH);
        NormalizeDirPath(rp);
        if (!PathUnder(path, rp)) continue;
        if (_wcsicmp(path, rp) != 0 && !(d[i].perm & P_INHERIT)) continue;
        if (!best || wcslen(rp) > bestLen) { best = &d[i]; bestLen = wcslen(rp); }
    }
    return best;
}

/* 가상 경로 안내 줄: 이 계정에 어떤 권한으로 보이는지 */
static void Dirs_AddVpRows(HWND lv, const WCHAR *home)
{
    WCHAR uname[NAME_LEN], t[MAX_PATH * 2 + 96], ps[64];
    int   i, base = ListView_GetItemCount(lv);
    s_vpRowBase = base; s_vpRowCnt = 0;
    uname[0] = 0;
    if (!s_editGroup) { GetDlgItemTextW(s_hTab[UT_ACCOUNT], IDC_ACC_NAME, uname, NAME_LEN); TrimW(uname); }
    EnterCriticalSection(&g_cfgLock);
    for (i = 0; i < g_cfg.nVPaths; i++) {
        const VPATHDEF *v = &g_cfg.vpaths[i];
        const DIRACCESS *r;
        WCHAR map[MAX_PATH], logical[MAX_PATH], phys[MAX_PATH];
        const WCHAR *how;
        int row;
        if (_wcsnicmp(v->map, HOME_VAR, wcslen(HOME_VAR)) == 0)
            _snwprintf(map, MAX_PATH, L"%s%s", home, v->map + wcslen(HOME_VAR));
        else WCPY(map, v->map);
        map[MAX_PATH - 1] = 0;
        NormalizeDirPath(map);
        if (home[0] && !PathUnder(map, home)) continue;    /* 이 계정의 홈과 상관없는 가상 경로 */
        _snwprintf(logical, MAX_PATH, L"%s\\%s", map, v->name); logical[MAX_PATH - 1] = 0;
        WCPY(phys, v->phys); NormalizeDirPath(phys);
        /* 1) 실제 경로 규칙 → 2) 연결 위치(논리 경로) 규칙 */
        r = Dirs_FindRule(s_edit.dir, s_edit.nDir, phys, uname);
        if (!r && s_grpViewOn) r = Dirs_FindRule(s_grpView.dir, s_grpView.nDir, phys, uname);
        how = L"실제 경로 규칙";
        if (!r) {
            r = Dirs_FindRule(s_edit.dir, s_edit.nDir, logical, uname);
            if (!r && s_grpViewOn) r = Dirs_FindRule(s_grpView.dir, s_grpView.nDir, logical, uname);
            how = L"상위 폴더 규칙";
        }
        if (r && (r->perm & (P_DLIST | P_FREAD)))
            _snwprintf(t, sizeof(t) / sizeof(t[0]), L"[가상] %s → %s   (%s 적용)", logical, v->phys, how);
        else
            _snwprintf(t, sizeof(t) / sizeof(t[0]), L"[가상] %s → %s   (권한 없음 - 안 보임, 아래 체크로 권한 지정)", logical, v->phys);
        t[sizeof(t) / sizeof(t[0]) - 1] = 0;
        row = LvAddRow(lv, base + s_vpRowCnt, t, base + s_vpRowCnt);
        if (r) PermToString(r->perm, ps, 64); else WCPY(ps, L"없음");
        LvSet(lv, row, 1, ps);
        if (GetFileAttributesW(phys) == INVALID_FILE_ATTRIBUTES) LvSet(lv, row, 1, L"폴더 없음");
        s_vpRowPerm[s_vpRowCnt] = r ? r->perm : 0;
        s_vpRowIdx[s_vpRowCnt++] = i;
    }
    LeaveCriticalSection(&g_cfgLock);
}

static void Dirs_Fill(int sel)
{
    HWND  lv = GetDlgItem(s_hTab[UT_DIRS], IDC_DIR_LIST);
    WCHAR ps[64], t[MAX_PATH + 64], home[MAX_PATH];
    int   i, total = s_edit.nDir;
    Dirs_LoadGroupView();
    Dirs_EffHome(home);
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    for (i = 0; i < s_edit.nDir; i++) {
        int r;
        if (Dirs_Outside(s_edit.dir[i].path, home)) {
            _snwprintf(t, MAX_PATH + 64, s_editGroup ? L"%s   (기본 홈 밖)" : L"%s   (홈 밖 - 안 보임)", s_edit.dir[i].path);
            t[MAX_PATH + 63] = 0;
            r = LvAddRow(lv, i, t, i);
        } else r = LvAddRow(lv, i, s_edit.dir[i].path, i);
        PermToString(s_edit.dir[i].perm, ps, 64);
        LvSet(lv, r, 1, ps);
    }
    if (s_grpViewOn) {                                      /* 그룹에서 물려받는 규칙 (보기 전용) */
        for (i = 0; i < s_grpView.nDir; i++) {
            int r;
            _snwprintf(t, MAX_PATH + 64, L"[그룹 %s] %s%s", s_grpView.name, s_grpView.dir[i].path,
                       Dirs_Outside(s_grpView.dir[i].path, home) ? L"   (홈 밖 - 안 보임)" : L"");
            t[MAX_PATH + 63] = 0;
            r = LvAddRow(lv, total + i, t, total + i);
            PermToString(s_grpView.dir[i].perm, ps, 64);
            LvSet(lv, r, 1, ps);
        }
    }
    Dirs_AddVpRows(lv, home);
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    if (sel >= ListView_GetItemCount(lv)) sel = s_edit.nDir - 1;
    LvSelect(lv, sel);
}

static const struct { int id; DWORD bit; } s_permMap[] = {
    { IDC_DIR_FREAD, P_FREAD }, { IDC_DIR_FWRITE, P_FWRITE }, { IDC_DIR_FAPPEND, P_FAPPEND },
    { IDC_DIR_FDELETE, P_FDELETE }, { IDC_DIR_DLIST, P_DLIST }, { IDC_DIR_DCREATE, P_DCREATE },
    { IDC_DIR_DREMOVE, P_DREMOVE }, { IDC_DIR_INHERIT, P_INHERIT }
};
#define NPERM (sizeof(s_permMap) / sizeof(s_permMap[0]))

static void Dirs_LoadChecks(void)
{
    HWND t = s_hTab[UT_DIRS];
    int  sel = LvSel(GetDlgItem(t, IDC_DIR_LIST));
    size_t k;
    BOOL old = s_loading;
    s_loading = TRUE;
    BOOL vp  = sel >= s_vpRowBase && sel < s_vpRowBase + s_vpRowCnt;   /* 가상 경로 줄 */
    BOOL own = (sel >= 0 && sel < s_edit.nDir) || vp;       /* 그룹 줄은 보기 전용 */
    DWORD perm = 0;
    if (vp) perm = s_vpRowPerm[sel - s_vpRowBase];
    else if (own) perm = s_edit.dir[sel].perm;
    else if (sel >= s_edit.nDir && s_grpViewOn && sel - s_edit.nDir < s_grpView.nDir) perm = s_grpView.dir[sel - s_edit.nDir].perm;
    for (k = 0; k < NPERM; k++) {
        HWND c = GetDlgItem(t, s_permMap[k].id);
        EnableWindow(c, own);
        CheckDlgButton(t, s_permMap[k].id, (perm & s_permMap[k].bit) ? BST_CHECKED : BST_UNCHECKED);
    }
    EnableWindow(GetDlgItem(t, IDC_DIR_FULL), own);
    EnableWindow(GetDlgItem(t, IDC_DIR_READONLY), own);
    EnableWindow(GetDlgItem(t, IDC_DIR_EDIT), own);
    EnableWindow(GetDlgItem(t, IDC_DIR_DEL), own);
    EnableWindow(GetDlgItem(t, IDC_DIR_UP), own && !vp && sel > 0);
    EnableWindow(GetDlgItem(t, IDC_DIR_DOWN), own && !vp && sel < s_edit.nDir - 1);
    s_loading = old;
}

static void Dirs_SetPerm(int sel, DWORD perm)
{
    HWND  lv = GetDlgItem(s_hTab[UT_DIRS], IDC_DIR_LIST);
    WCHAR ps[32];
    if (sel < 0 || sel >= s_edit.nDir) return;
    s_edit.dir[sel].perm = perm;
    PermToString(perm, ps, 32);
    LvSet(lv, sel, 1, ps);
    MarkDirty(PAGE_USER);
}

static BOOL PathUnder(const WCHAR *path, const WCHAR *base)
{
    size_t n = wcslen(base);
    if (_wcsnicmp(path, base, n) != 0) return FALSE;
    return path[n] == 0 || path[n] == L'\\' || (n && base[n - 1] == L'\\');
}

static BOOL Dirs_PickPath(WCHAR *path)
{
    HWND t = s_hTab[UT_DIRS];
    WCHAR home[MAX_PATH];
    GetDlgItemTextW(s_hTab[UT_ACCOUNT], IDC_ACC_HOME, home, MAX_PATH);
    NormalizeDirPath(home);
    if (wcschr(home, L'%')) home[0] = 0;        /* %USER% 가 든 홈은 비교 생략 */
    if (!path[0]) WCpy(path, MAX_PATH, home[0] ? home : g_cfg.rootDir);   /* path: MAX_PATH */
    if (!BrowseFolder(t, L"접근 규칙을 적용할 폴더를 선택하세요.", path)) return FALSE;
    if (home[0] && !PathUnder(path, home) && !VpCovers(path)) {
        MessageBoxW(t, L"홈 디렉터리 밖의 폴더입니다.\n사용자는 홈 디렉터리 안에서만 이동할 수 있으므로 이 규칙은 적용되지 않습니다.\n\n"
                       L"다른 디스크의 폴더를 보이게 하려면 [설정] → [가상 경로]에서 먼저 연결하세요.",
                    APP_TITLE, MB_ICONWARNING);
        return FALSE;
    }
    return TRUE;
}

static void Dirs_Command(int id)
{
    HWND  t = s_hTab[UT_DIRS];
    int   sel = LvSel(GetDlgItem(t, IDC_DIR_LIST));
    WCHAR p[MAX_PATH];
    DIRACCESS tmp;
    size_t k;

    if (sel >= s_vpRowBase && sel < s_vpRowBase + s_vpRowCnt && id != IDC_DIR_ADD) {   /* 가상 경로 줄 */
        int vi = s_vpRowIdx[sel - s_vpRowBase], j, ri = -1;
        VPATHDEF d;
        DWORD perm;
        if (id == IDC_DIR_EDIT || id == IDC_DIR_DEL) {          /* 가상 경로 자체 편집·삭제 (설정 페이지와 같음) */
            EnterCriticalSection(&g_cfgLock);
            d = g_cfg.vpaths[vi];
            LeaveCriticalSection(&g_cfgLock);
            if (id == IDC_DIR_EDIT) {
                if (!Vp_EditDialog(t, &d, FALSE)) return;
                EnterCriticalSection(&g_cfgLock);
                g_cfg.vpaths[vi] = d;
                LeaveCriticalSection(&g_cfgLock);
            } else {
                WCHAR m[MAX_PATH + 160];
                _snwprintf(m, MAX_PATH + 160, L"가상 경로 '%s' (%s) 를 삭제할까요?\n모든 사용자·그룹에서 없어집니다. 실제 폴더와 파일은 지워지지 않습니다.",
                           d.name, d.phys);
                m[MAX_PATH + 159] = 0;
                if (MessageBoxW(t, m, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
                EnterCriticalSection(&g_cfgLock);
                for (j = vi; j < g_cfg.nVPaths - 1; j++) g_cfg.vpaths[j] = g_cfg.vpaths[j + 1];
                g_cfg.nVPaths--;
                LeaveCriticalSection(&g_cfgLock);
            }
            Config_Save();
            if (s_hPage[PAGE_SETTINGS]) Vp_Fill(s_hPage[PAGE_SETTINGS], 0);
            LogMsg(LOG_SYS, 0, L"가상 경로를 바꿨습니다. 다음 로그인부터 적용됩니다.");
            Dirs_Fill(sel);
            Dirs_LoadChecks();
            return;
        }
        /* 권한 바꿈 → 실제 경로 규칙을 만들거나 고침 */
        if (id == IDC_DIR_FULL) perm = P_FULL;
        else if (id == IDC_DIR_READONLY) perm = P_READONLY;
        else {
            if (s_loading) return;
            for (k = 0; k < NPERM && s_permMap[k].id != id; k++) ;
            if (k == NPERM) return;
            perm = 0;
            for (k = 0; k < NPERM; k++)
                if (IsDlgButtonChecked(t, s_permMap[k].id) == BST_CHECKED) perm |= s_permMap[k].bit;
        }
        EnterCriticalSection(&g_cfgLock);
        WCPY(p, g_cfg.vpaths[vi].phys);
        LeaveCriticalSection(&g_cfgLock);
        NormalizeDirPath(p);
        for (j = 0; j < s_edit.nDir; j++) if (_wcsicmp(s_edit.dir[j].path, p) == 0) { ri = j; break; }
        if (ri < 0) {
            if (s_edit.nDir >= MAX_DIRS) { MessageBoxW(t, L"규칙을 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); Dirs_LoadChecks(); return; }
            ri = s_edit.nDir++;
            WCPY(s_edit.dir[ri].path, p);
        }
        s_edit.dir[ri].perm = perm;
        MarkDirty(PAGE_USER);
        Dirs_Fill(ri);                                      /* 새 규칙 줄을 선택 → 이어서 체크 가능 */
        Dirs_LoadChecks();
        return;
    }
    if (sel >= s_edit.nDir) {                               /* 그룹에서 물려받은 줄 */
        if (id == IDC_DIR_EDIT || id == IDC_DIR_DEL)
            MessageBoxW(t, L"그룹에서 물려받은 규칙입니다.\n트리의 [그룹]에서 해당 그룹을 선택해 고치세요.\n"
                           L"이 사용자만 다르게 하려면 [추가...]로 같은 경로를 사용자 규칙으로 넣으세요 (사용자 규칙 우선).",
                        APP_TITLE, MB_ICONINFORMATION);
        if (id != IDC_DIR_ADD) return;
    }
    switch (id) {
    case IDC_DIR_ADD:
        if (s_edit.nDir >= MAX_DIRS) { MessageBoxW(t, L"규칙을 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return; }
        p[0] = 0;
        if (!Dirs_PickPath(p)) return;
        WCPY(s_edit.dir[s_edit.nDir].path, p);
        s_edit.dir[s_edit.nDir].perm = P_READONLY;
        s_edit.nDir++;
        Dirs_Fill(s_edit.nDir - 1);
        Dirs_LoadChecks();
        MarkDirty(PAGE_USER);
        break;
    case IDC_DIR_EDIT:
        /* 경로를 글자로 고침 (%USER% 사용 가능) */
        if (sel < 0) return;
        WCPY(p, s_edit.dir[sel].path);
        if (!InputBox(t, L"경로 변경", L"경로 (%USER% = 로그인한 사용자 이름):", p, MAX_PATH)) return;
        NormalizeDirPath(p);
        if (!p[0]) return;
        WCPY(s_edit.dir[sel].path, p);
        Dirs_Fill(sel);
        MarkDirty(PAGE_USER);
        break;
    case IDC_DIR_DEL:
        if (sel < 0) return;
        memmove(&s_edit.dir[sel], &s_edit.dir[sel + 1], (s_edit.nDir - sel - 1) * sizeof(DIRACCESS));
        s_edit.nDir--;
        Dirs_Fill(sel);
        Dirs_LoadChecks();
        MarkDirty(PAGE_USER);
        break;
    case IDC_DIR_UP:
    case IDC_DIR_DOWN: {
        int o = (id == IDC_DIR_UP) ? sel - 1 : sel + 1;
        if (sel < 0 || o < 0 || o >= s_edit.nDir) return;
        tmp = s_edit.dir[sel]; s_edit.dir[sel] = s_edit.dir[o]; s_edit.dir[o] = tmp;
        Dirs_Fill(o);
        Dirs_LoadChecks();
        MarkDirty(PAGE_USER);
        break;
    }
    case IDC_DIR_FULL:     Dirs_SetPerm(sel, P_FULL); Dirs_LoadChecks(); break;
    case IDC_DIR_READONLY: Dirs_SetPerm(sel, P_READONLY); Dirs_LoadChecks(); break;
    default:
        for (k = 0; k < NPERM; k++) {
            if (s_permMap[k].id == id && sel >= 0 && !s_loading) {
                DWORD perm = 0;
                size_t j;
                for (j = 0; j < NPERM; j++)
                    if (IsDlgButtonChecked(t, s_permMap[j].id) == BST_CHECKED) perm |= s_permMap[j].bit;
                Dirs_SetPerm(sel, perm);
                break;
            }
        }
        break;
    }
}

static void Ip_Fill(int sel)
{
    HWND lv = GetDlgItem(s_hTab[UT_IP], IDC_IP_LIST);
    int  i;
    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    for (i = 0; i < s_edit.nIp; i++) {
        int r = LvAddRow(lv, i, s_edit.ip[i].allow ? L"허용" : L"거부", i);
        LvSet(lv, r, 1, s_edit.ip[i].rule);
    }
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    if (sel >= s_edit.nIp) sel = s_edit.nIp - 1;
    LvSelect(lv, sel);
}

static void Ip_Command(int id)
{
    HWND   t = s_hTab[UT_IP];
    int    sel = LvSel(GetDlgItem(t, IDC_IP_LIST));
    WCHAR  rule[RULE_LEN];
    IPRULE tmp;

    switch (id) {
    case IDC_IP_ALLOW:
    case IDC_IP_DENY:
        GetDlgItemTextW(t, IDC_IP_RULE, rule, RULE_LEN);
        TrimW(rule);
        if (!IpRuleValid(rule)) {
            MessageBoxW(t, L"규칙 형식이 올바르지 않습니다.\n예) 192.168.1.*   10.8.0.1-50   192.168.0.10   *", APP_TITLE, MB_ICONWARNING);
            return;
        }
        if (s_edit.nIp >= MAX_IPRULES) { MessageBoxW(t, L"규칙을 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return; }
        WCPY(s_edit.ip[s_edit.nIp].rule, rule);
        s_edit.ip[s_edit.nIp].allow = (id == IDC_IP_ALLOW);
        s_edit.nIp++;
        Ip_Fill(s_edit.nIp - 1);
        SetDlgItemTextW(t, IDC_IP_RULE, L"");
        MarkDirty(PAGE_USER);
        break;
    case IDC_IP_DEL:
        if (sel < 0) return;
        memmove(&s_edit.ip[sel], &s_edit.ip[sel + 1], (s_edit.nIp - sel - 1) * sizeof(IPRULE));
        s_edit.nIp--;
        Ip_Fill(sel);
        MarkDirty(PAGE_USER);
        break;
    case IDC_IP_UP:
    case IDC_IP_DOWN: {
        int o = (id == IDC_IP_UP) ? sel - 1 : sel + 1;
        if (sel < 0 || o < 0 || o >= s_edit.nIp) return;
        tmp = s_edit.ip[sel]; s_edit.ip[sel] = s_edit.ip[o]; s_edit.ip[o] = tmp;
        Ip_Fill(o);
        MarkDirty(PAGE_USER);
        break;
    }
    }
}

/* 탭 자식 다이얼로그 공용 프로시저 */
static INT_PTR CALLBACK UserTabProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG:
        EnableThemeDialogTexture(h, ETDT_ENABLETAB);
        if (GetDlgItem(h, IDC_DIR_LIST)) {
            HWND lv = GetDlgItem(h, IDC_DIR_LIST);
            LvInit(lv);
            LvAddCol(lv, 0, L"경로", 170);
            LvAddCol(lv, 1, L"권한", 66);
        }
        if (GetDlgItem(h, IDC_IP_LIST)) {
            HWND lv = GetDlgItem(h, IDC_IP_LIST);
            LvInit(lv);
            LvAddCol(lv, 0, L"동작", 40);
            LvAddCol(lv, 1, L"IP 규칙", 196);
            SendDlgItemMessageW(h, IDC_IP_RULE, EM_LIMITTEXT, RULE_LEN - 1, 0);
        }
        if (GetDlgItem(h, IDC_ACC_NAME)) {
            SendDlgItemMessageW(h, IDC_ACC_NAME, EM_LIMITTEXT, NAME_LEN - 1, 0);
            SendDlgItemMessageW(h, IDC_ACC_PASS, EM_LIMITTEXT, 120, 0);
            SendDlgItemMessageW(h, IDC_ACC_HOME, EM_LIMITTEXT, MAX_PATH - 1, 0);
        }
        return TRUE;

    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->idFrom == IDC_DIR_LIST && nh->code == LVN_ITEMCHANGED) {
            NMLISTVIEW *nl = (NMLISTVIEW *)lp;
            if ((nl->uChanged & LVIF_STATE) && ((nl->uNewState ^ nl->uOldState) & LVIS_SELECTED))
                Dirs_LoadChecks();
            return TRUE;
        }
        if (nh->idFrom == IDC_DIR_LIST && nh->code == NM_DBLCLK) {
            Dirs_Command(IDC_DIR_EDIT);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == IDC_ACC_GROUP && code == CBN_SELCHANGE) {
            Acc_UpdateHomeNote();
            Dirs_Fill(LvSel(GetDlgItem(s_hTab[UT_DIRS], IDC_DIR_LIST)));
            Dirs_LoadChecks();
            MarkDirty(PAGE_USER);
            return TRUE;
        }
        if (id == IDC_ACC_BROWSE) {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_ACC_HOME, p, MAX_PATH);
            if (wcschr(p, L'%')) p[0] = 0;
            if (BrowseFolder(h, L"홈 디렉터리를 선택하세요.", p)) SetDlgItemTextW(h, IDC_ACC_HOME, p);
            return TRUE;
        }
        if (id == IDC_ACC_PASS && code == EN_SETFOCUS) {
            WCHAR t[64];
            GetDlgItemTextW(h, IDC_ACC_PASS, t, 64);
            if (wcscmp(t, PASS_MARK) == 0) PostMessageW(GetDlgItem(h, IDC_ACC_PASS), EM_SETSEL, 0, -1);
            return TRUE;
        }
        if (id == IDC_ACC_PASS && code == EN_CHANGE && !s_loading) s_passTouched = TRUE;
        if (id >= IDC_DIR_ADD && id <= IDC_DIR_INHERIT && code == BN_CLICKED) { Dirs_Command(id); return TRUE; }
        if (id >= IDC_IP_ALLOW && id <= IDC_IP_DOWN && code == BN_CLICKED)    { Ip_Command(id); return TRUE; }
        if (id == IDC_IP_RULE) break;                       /* 입력 중인 규칙은 '변경'이 아님 */
        if (code == EN_CHANGE || (code == BN_CLICKED && id == IDC_ACC_DISABLED)) MarkDirty(PAGE_USER);
        break;
    }
    }
    return FALSE;
}

static void UserPage_ShowTab(int t)
{
    int i;
    HWND tab = GetDlgItem(s_hPage[PAGE_USER], IDC_USER_TAB);
    TabCtrl_SetCurSel(tab, t);
    if (t == UT_DIRS && s_editIdx >= 0) {                   /* 계정 탭에서 바꾼 홈·그룹을 반영해 다시 표시 */
        Dirs_Fill(LvSel(GetDlgItem(s_hTab[UT_DIRS], IDC_DIR_LIST)));
        Dirs_LoadChecks();
    }
    for (i = 0; i < UT_COUNT; i++) ShowWindow(s_hTab[i], i == t ? SW_SHOW : SW_HIDE);
}

/* 계정 탭: 그룹 콤보 채우기 */
static void Acc_FillGroups(const WCHAR *cur)
{
    HWND cb = GetDlgItem(s_hTab[UT_ACCOUNT], IDC_ACC_GROUP);
    int  i, sel = 0;
    SendMessageW(cb, CB_RESETCONTENT, 0, 0);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"(없음)");
    EnterCriticalSection(&g_cfgLock);
    for (i = 0; i < g_cfg.nGroups; i++) {
        SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)g_cfg.groups[i].name);
        if (cur[0] && _wcsicmp(cur, g_cfg.groups[i].name) == 0) sel = i + 1;
    }
    LeaveCriticalSection(&g_cfgLock);
    SendMessageW(cb, CB_SETCURSEL, sel, 0);
}

/* 계정 탭: 홈 설명 (그룹 선택에 따라 바뀜) */
static void Acc_UpdateHomeNote(void)
{
    HWND  ta = s_hTab[UT_ACCOUNT];
    WCHAR grp[NAME_LEN], ghome[MAX_PATH], t[600];
    int   sel, gi;

    if (s_editGroup) {
        SetDlgItemTextW(ta, IDC_ACC_HOMENOTE,
            L"구성원의 홈이 비어 있으면 이 값을 씁니다. %USER% 는 로그인한 사용자 이름으로 바뀝니다 "
            L"(예: D:\\ftp\\%USER%). 홈 폴더는 첫 접속 때 자동으로 만들어집니다.");
        return;
    }
    grp[0] = ghome[0] = 0;
    sel = (int)SendDlgItemMessageW(ta, IDC_ACC_GROUP, CB_GETCURSEL, 0, 0);
    if (sel > 0) SendDlgItemMessageW(ta, IDC_ACC_GROUP, CB_GETLBTEXT, sel, (LPARAM)grp);
    if (grp[0]) {
        EnterCriticalSection(&g_cfgLock);
        gi = Config_FindGroup(grp);
        if (gi >= 0) WCPY(ghome, g_cfg.groups[gi].home);
        LeaveCriticalSection(&g_cfgLock);
    }
    if (ghome[0])
        _snwprintf(t, 600, L"홈 잠금: 홈 안에서만 이동할 수 있습니다. 비워 두면 그룹 기본 홈(%s)을 씁니다. 홈 폴더는 첫 접속 때 자동으로 만들어집니다.", ghome);
    else
        WCPY(t, L"홈 잠금: 홈 안에서만 이동할 수 있습니다. 홈 폴더가 없으면 첫 접속 때 자동으로 만들어집니다. "
                  L"홈을 바꾸면 기존 홈에 대한 규칙 경로도 함께 바뀝니다.");
    t[599] = 0;
    SetDlgItemTextW(ta, IDC_ACC_HOMENOTE, t);
}

void UserPage_Load(int idx)
{
    static const int userOnly[] = { IDC_ACC_DISABLED, IDC_ACC_PASSLBL, IDC_ACC_PASS, IDC_ACC_PASSNOTE,
                                    IDC_ACC_GROUPLBL, IDC_ACC_GROUP, IDC_ACC_GROUPNOTE };
    HWND  h = s_hPage[PAGE_USER];
    HWND  ta = s_hTab[UT_ACCOUNT], tl = s_hTab[UT_LIMITS];
    WCHAR title[NAME_LEN + 16];
    BOOL  ok = FALSE, group = IS_GROUP_IDX(idx);
    int   i = GIDX(idx), k;

    EnterCriticalSection(&g_cfgLock);
    if (idx >= 0) {
        if (group && i < g_cfg.nGroups)      { s_edit = g_cfg.groups[i]; ok = TRUE; }
        else if (!group && i < g_cfg.nUsers) { s_edit = g_cfg.users[i];  ok = TRUE; }
    }
    LeaveCriticalSection(&g_cfgLock);
    if (!ok) return;

    s_loading = TRUE;
    s_editIdx = idx;
    s_editGroup = group;
    s_passTouched = FALSE;
    WCPY(s_origHome, s_edit.home);

    _snwprintf(title, NAME_LEN + 16, group ? L"그룹 - %s" : L"사용자 - %s", s_edit.name);
    SetDlgItemTextW(h, IDC_PAGE_TITLE, title);

    for (k = 0; k < (int)(sizeof(userOnly) / sizeof(userOnly[0])); k++)
        ShowWindow(GetDlgItem(ta, userOnly[k]), group ? SW_HIDE : SW_SHOW);
    {   /* 그룹은 비밀번호·그룹 칸이 없으므로 홈 칸을 위로 올림 (단위: 대화상자 단위) */
        static const struct { int id, x, y, w, h; } hp[] = {
            { IDC_ACC_HOMELBL, 10, 2, 70, 10 }, { IDC_ACC_HOME, 84, 0, 222, 13 },
            { IDC_ACC_BROWSE, 310, 0, 22, 13 }, { IDC_ACC_HOMENOTE, 84, 18, 250, 36 } };
        int base = group ? 50 : 144;
        for (k = 0; k < (int)(sizeof(hp) / sizeof(hp[0])); k++) {
            RECT r;
            SetRect(&r, hp[k].x, base + hp[k].y, hp[k].x + hp[k].w, base + hp[k].y + hp[k].h);
            MapDialogRect(ta, &r);
            SetWindowPos(GetDlgItem(ta, hp[k].id), NULL, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    SetDlgItemTextW(ta, IDC_ACC_NAMELBL, group ? L"그룹 이름:" : L"사용자 이름:");
    SetDlgItemTextW(ta, IDC_ACC_HOMELBL, group ? L"기본 홈:" : L"홈 디렉터리:");

    CheckDlgButton(ta, IDC_ACC_DISABLED, s_edit.disabled ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemTextW(ta, IDC_ACC_NAME, s_edit.name);
    SetDlgItemTextW(ta, IDC_ACC_PASS, Config_HasPassword(&s_edit) ? PASS_MARK : L"");
    SetDlgItemTextW(ta, IDC_ACC_HOME, s_edit.home);
    if (!group) { Acc_FillGroups(s_edit.group); Acc_UpdatePassNote(); }
    Acc_UpdateHomeNote();

    Dirs_Fill(0);
    Dirs_LoadChecks();
    Ip_Fill(0);
    SetDlgItemTextW(s_hTab[UT_IP], IDC_IP_RULE, L"");

    SetDlgItemInt(tl, IDC_LIM_MAXSESS, s_edit.maxSessions, FALSE);
    SetDlgItemInt(tl, IDC_LIM_IDLE, s_edit.idleMin, FALSE);
    SetDlgItemInt(tl, IDC_LIM_DL, s_edit.dlLimitKB, FALSE);
    SetDlgItemInt(tl, IDC_LIM_UL, s_edit.ulLimitKB, FALSE);
    SetDlgItemTextW(tl, IDC_LIM_NOTE, group
        ? L"이 그룹에 속한 사용자 중 해당 항목이 0인 사용자는 여기 값을 씁니다.\n속도 제한은 세션(연결) 단위입니다. 변경 내용은 다음 로그인부터 적용됩니다."
        : L"그룹에 속해 있으면 0인 항목은 그룹 값을 씁니다.\n속도 제한은 세션(연결) 단위입니다. 변경 내용은 다음 로그인부터 적용됩니다.");

    s_loading = FALSE;
    SetDirty(PAGE_USER, FALSE);
}

/* 홈 아래 깊은 폴더에 규칙이 있는데 그 상위 폴더(홈까지)에 규칙이 없으면 상위 폴더가 FTP 목록에서 숨겨져
   그 폴더로 들어갈 수 없다 → 상위 폴더에 "목록 전용·상속 없음" 규칙을 자동 추가 (이미 규칙이 있거나
   상속 규칙이 덮고 있으면 건드리지 않음). 홈 밖 규칙(가상 경로 대상 등)은 대상이 아니다.
   a = 규칙을 추가할 계정, g = 참고할 그룹(없으면 NULL), home = 이 계정의 홈(%USER% 형태 그대로) */
static BOOL PathIsUnder(const WCHAR *p, const WCHAR *base)
{
    size_t n = wcslen(base);
    return wcslen(p) > n && _wcsnicmp(p, base, n) == 0 && p[n] == L'\\';
}

static BOOL RuleHasFor(const USERACCT *u, const WCHAR *p)
{
    int i;
    for (i = 0; i < u->nDir; i++) {
        if (_wcsicmp(u->dir[i].path, p) == 0) return TRUE;
        if ((u->dir[i].perm & P_INHERIT) && (u->dir[i].perm & P_DLIST) && PathIsUnder(p, u->dir[i].path)) return TRUE;
    }
    return FALSE;
}

static int Acct_EnsureParentRules(USERACCT *a, const USERACCT *g, const WCHAR *home)
{
    WCHAR base[MAX_PATH], par[MAX_PATH];
    int   i, cnt = a->nDir, added = 0;
    size_t n;

    if (!home || !home[0]) return 0;
    WCPY(base, home);
    for (n = wcslen(base); n > 3 && base[n - 1] == L'\\'; ) base[--n] = 0;
    for (i = 0; i < cnt; i++) {
        WCPY(par, a->dir[i].path);
        if (!PathIsUnder(par, base)) continue;             /* 홈 밖 / 홈 자신의 규칙은 대상 아님 */
        for (;;) {
            WCHAR *sl = wcsrchr(par, L'\\');
            if (!sl) break;
            *sl = 0;                                       /* 한 단계 위로 */
            if (_wcsicmp(par, base) != 0 && !PathIsUnder(par, base)) break;   /* 홈 위로는 안 감 */
            if (!RuleHasFor(a, par) && !(g && RuleHasFor(g, par))) {
                if (a->nDir >= MAX_DIRS) return added;
                WCPY(a->dir[a->nDir].path, par);
                a->dir[a->nDir].perm = P_DLIST;
                a->nDir++;
                added++;
                LogMsg(LOG_SYS, 0, L"'%s': 상위 폴더 %s 에 목록 전용 규칙을 자동 추가했습니다 (하위 폴더가 보이도록).", a->name, par);
            }
            if (_wcsicmp(par, base) == 0) break;
        }
    }
    return added;
}

static BOOL UserPage_Apply(void)
{
    HWND     h = s_hPage[PAGE_USER];
    HWND     ta = s_hTab[UT_ACCOUNT], tl = s_hTab[UT_LIMITS];
    WCHAR    name[NAME_LEN], oldName[NAME_LEN], home[MAX_PATH], pass[128], grp[NAME_LEN];
    USERACCT *g = NULL;
    int      i, gi = -1, sel, idx = GIDX(s_editIdx);
    BOOL     group = s_editGroup, ok;

    if (s_editIdx < 0) return TRUE;

    GetDlgItemTextW(ta, IDC_ACC_NAME, name, NAME_LEN);
    if (!ValidateName(h, name, idx, group)) {
        UserPage_ShowTab(UT_ACCOUNT);
        SetFocus(GetDlgItem(ta, IDC_ACC_NAME));
        return FALSE;
    }
    GetDlgItemTextW(ta, IDC_ACC_HOME, home, MAX_PATH);
    NormalizeDirPath(home);

    grp[0] = 0;
    if (!group) {
        sel = (int)SendDlgItemMessageW(ta, IDC_ACC_GROUP, CB_GETCURSEL, 0, 0);
        if (sel > 0) SendDlgItemMessageW(ta, IDC_ACC_GROUP, CB_GETLBTEXT, sel, (LPARAM)grp);
        g = (USERACCT *)calloc(1, sizeof(USERACCT));
        if (!g) return FALSE;
        if (grp[0]) {
            EnterCriticalSection(&g_cfgLock);
            gi = Config_FindGroup(grp);
            if (gi >= 0) *g = g_cfg.groups[gi];
            LeaveCriticalSection(&g_cfgLock);
        }
        if (!home[0] && (gi < 0 || !g->home[0])) {
            free(g);
            UserPage_ShowTab(UT_ACCOUNT);
            MessageBoxW(h, grp[0] ? L"홈 디렉터리를 입력하세요.\n(이 그룹에는 기본 홈이 없습니다)" : L"홈 디렉터리를 입력하세요.",
                        APP_TITLE, MB_ICONWARNING);
            return FALSE;
        }
    }

    /* 홈이 바뀌면 기존 홈 규칙 경로도 따라 변경 */
    if (home[0] && s_origHome[0] && _wcsicmp(home, s_origHome) != 0) {
        for (i = 0; i < s_edit.nDir; i++)
            if (_wcsicmp(s_edit.dir[i].path, s_origHome) == 0) WCPY(s_edit.dir[i].path, home);
    }

    if (!group) {
        WCHAR ehome[MAX_PATH];
        WCPY(s_edit.name, name);
        WCPY(s_edit.home, home);
        ExpandUserVar(home[0] ? home : g->home, name, ehome, MAX_PATH);
        NormalizeDirPath(ehome);
        ok = RulesCover(&s_edit, name, ehome) || (gi >= 0 && RulesCover(g, name, ehome));
        if (!ok) {
            if (MessageBoxW(h, L"홈 디렉터리에 대한 디렉터리 접근 규칙이 (사용자·그룹 어디에도) 없어 사용자가 아무것도 할 수 없습니다.\n"
                               L"홈 디렉터리에 전체 권한 규칙을 사용자 규칙으로 추가할까요?",
                            APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES && s_edit.nDir < MAX_DIRS) {
                memmove(&s_edit.dir[1], &s_edit.dir[0], s_edit.nDir * sizeof(DIRACCESS));
                WCPY(s_edit.dir[0].path, home[0] ? home : ehome);
                s_edit.dir[0].perm = P_FULL;
                s_edit.nDir++;
            }
        }
        Acct_EnsureParentRules(&s_edit, gi >= 0 ? g : NULL, home[0] ? home : g->home);
        free(g);

        if (s_passTouched) {
            GetDlgItemTextW(ta, IDC_ACC_PASS, pass, 128);
            if (wcscmp(pass, PASS_MARK) != 0) {
                if (!pass[0] && MessageBoxW(h, L"비밀번호를 비웠습니다.\n비밀번호 없이(아무 값이나) 로그인되게 저장할까요?",
                                            APP_TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return FALSE;
                Config_SetPassword(&s_edit, pass);
            }
            SecureZeroMemory(pass, sizeof(pass));
        }
        WCPY(s_edit.group, grp);
        s_edit.disabled = IsDlgButtonChecked(ta, IDC_ACC_DISABLED) == BST_CHECKED;
    } else {
        WCPY(s_edit.name, name);                            /* (로그에 이름이 나오도록) */
        Acct_EnsureParentRules(&s_edit, NULL, home);
    }

    WCPY(oldName, s_edit.name);
    EnterCriticalSection(&g_cfgLock);
    if (group && idx < g_cfg.nGroups) WCPY(oldName, g_cfg.groups[idx].name);
    LeaveCriticalSection(&g_cfgLock);

    WCPY(s_edit.name, name);
    WCPY(s_edit.home, home);
    s_edit.maxSessions = (int)GetDlgItemInt(tl, IDC_LIM_MAXSESS, NULL, FALSE);
    s_edit.idleMin     = (int)GetDlgItemInt(tl, IDC_LIM_IDLE, NULL, FALSE);
    s_edit.dlLimitKB   = (int)GetDlgItemInt(tl, IDC_LIM_DL, NULL, FALSE);
    s_edit.ulLimitKB   = (int)GetDlgItemInt(tl, IDC_LIM_UL, NULL, FALSE);

    EnterCriticalSection(&g_cfgLock);
    if (group) {
        if (idx < g_cfg.nGroups) g_cfg.groups[idx] = s_edit;
        if (_wcsicmp(oldName, name) != 0)                   /* 그룹 이름 변경 → 구성원도 따라감 */
            for (i = 0; i < g_cfg.nUsers; i++)
                if (_wcsicmp(g_cfg.users[i].group, oldName) == 0) WCPY(g_cfg.users[i].group, name);
    } else if (idx < g_cfg.nUsers) {
        g_cfg.users[idx] = s_edit;
    }
    LeaveCriticalSection(&g_cfgLock);
    Config_Save();
    LogMsg(LOG_SYS, 0, L"%s '%s' 설정을 저장했습니다. (다음 로그인부터 적용)", group ? L"그룹" : L"사용자", name);

    Main_UpdateUserItem(s_editIdx);
    UserPage_Load(s_editIdx);
    return TRUE;
}

/* ---- 사용자 페이지: 창 크기에 맞춰 탭·목록을 늘림 (원래 크기보다 작으면 스크롤) ---- */
#define UT_MAXCTL 48
typedef struct { HWND c; RECT r; } UTCTL;
static UTCTL s_utCtl[UT_COUNT][UT_MAXCTL];
static int   s_utN[UT_COUNT], s_utW0[UT_COUNT], s_utH0[UT_COUNT], s_utFill[UT_COUNT];
static RECT  s_userTab0;                     /* 탭 컨트롤 원래 위치 (스크롤 0 기준) */
static int   s_userW0, s_userH0;             /* 페이지 원래 크기 */
static BOOL  s_userLayoutOk;

static BOOL CALLBACK UserTab_Record(HWND c, LPARAM lp)
{
    int i = (int)lp, n = s_utN[i];
    RECT r;
    if (GetParent(c) != s_hTab[i] || n >= UT_MAXCTL) return TRUE;
    GetWindowRect(c, &r);
    MapWindowPoints(NULL, s_hTab[i], (POINT *)&r, 2);
    s_utCtl[i][n].c = c;
    s_utCtl[i][n].r = r;
    if (GetDlgCtrlID(c) == IDC_DIR_LIST || GetDlgCtrlID(c) == IDC_IP_LIST) s_utFill[i] = n;
    s_utN[i]++;
    return TRUE;
}

/* 탭 페이지 안: 목록은 늘리고, 목록 오른쪽 버튼은 오른쪽에, 목록 아래 컨트롤은 아래에 붙임 */
static void UserTab_Layout(int i, int w, int h)
{
    int  k, dw = w - s_utW0[i], dh = h - s_utH0[i];
    RECT f;
    HDWP dwp;
    if (s_utFill[i] < 0) return;
    f = s_utCtl[i][s_utFill[i]].r;
    dwp = BeginDeferWindowPos(s_utN[i]);
    for (k = 0; k < s_utN[i] && dwp; k++) {
        RECT r = s_utCtl[i][k].r;
        if (k == s_utFill[i])
            dwp = DeferWindowPos(dwp, s_utCtl[i][k].c, NULL, r.left, r.top, r.right - r.left + dw, r.bottom - r.top + dh,
                                 SWP_NOZORDER | SWP_NOACTIVATE);
        else {
            int x = r.left, y = r.top;
            if (r.left >= f.right) x += dw;
            if (r.top >= f.bottom) y += dh;
            dwp = DeferWindowPos(dwp, s_utCtl[i][k].c, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }
    if (dwp) EndDeferWindowPos(dwp);
    {   /* 첫 열(경로·동작 외)이 남는 폭을 차지: 디렉터리는 0열, IP 는 1열 */
        HWND lv = s_utCtl[i][s_utFill[i]].c;
        RECT cr;
        int  col = (i == UT_IP) ? 1 : 0, other = ListView_GetColumnWidth(lv, col ? 0 : 1);
        GetClientRect(lv, &cr);
        if (cr.right - other > 60) ListView_SetColumnWidth(lv, col, cr.right - other);
    }
    InvalidateRect(s_hTab[i], NULL, TRUE);
}

static void UserPage_Layout(HWND h)
{
    RECT rc, dr;
    HWND tab = GetDlgItem(h, IDC_USER_TAB);
    int  W, H, i;
    if (!s_userLayoutOk) return;
    GetClientRect(h, &rc);
    W = max(rc.right, s_userW0);
    H = max(rc.bottom, s_userH0);
    s_contentH[PAGE_USER] = H;
    dr.left   = s_userTab0.left;
    dr.top    = s_userTab0.top - s_scrollY[PAGE_USER];
    dr.right  = s_userTab0.right + (W - s_userW0);
    dr.bottom = s_userTab0.bottom + (H - s_userH0) - s_scrollY[PAGE_USER];
    SetWindowPos(tab, NULL, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top, SWP_NOZORDER | SWP_NOACTIVATE);
    TabCtrl_AdjustRect(tab, FALSE, &dr);
    for (i = 0; i < UT_COUNT; i++) {
        SetWindowPos(s_hTab[i], NULL, dr.left, dr.top, dr.right - dr.left, dr.bottom - dr.top, SWP_NOZORDER | SWP_NOACTIVATE);
        UserTab_Layout(i, dr.right - dr.left, dr.bottom - dr.top);
    }
    Scroll_Update(h, PAGE_USER);
}

static INT_PTR CALLBACK UserPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SIZE) { UserPage_Layout(h); return TRUE; }
    if (Scroll_Handle(h, PAGE_USER, msg, wp)) return TRUE;
    switch (msg) {
    case WM_INITDIALOG: {
        static const int tmpl[UT_COUNT] = { IDD_UTAB_ACCOUNT, IDD_UTAB_DIRS, IDD_UTAB_IP, IDD_UTAB_LIMITS };
        static const WCHAR *names[UT_COUNT] = { L"계정", L"디렉터리 접근", L"IP 접근", L"제한" };
        HWND tab = GetDlgItem(h, IDC_USER_TAB);
        TCITEMW ti;
        RECT rc;
        int  i;

        s_hPage[PAGE_USER] = h;             /* 아래 UserPage_ShowTab/SetDirty 에서 사용 */
        InitPageCommon(h);
        Scroll_Init(h, PAGE_USER);
        ZeroMemory(&ti, sizeof(ti));
        ti.mask = TCIF_TEXT;
        for (i = 0; i < UT_COUNT; i++) {
            ti.pszText = (LPWSTR)names[i];
            TabCtrl_InsertItem(tab, i, &ti);
        }
        GetWindowRect(tab, &rc);
        MapWindowPoints(NULL, h, (POINT *)&rc, 2);
        TabCtrl_AdjustRect(tab, FALSE, &rc);
        for (i = 0; i < UT_COUNT; i++) {
            s_hTab[i] = CreateDialogParamW(g_hInst, MAKEINTRESOURCEW(tmpl[i]), h, UserTabProc, 0);
            SetWindowPos(s_hTab[i], HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOACTIVATE);
            s_utN[i] = 0; s_utFill[i] = -1;
            s_utW0[i] = rc.right - rc.left; s_utH0[i] = rc.bottom - rc.top;
            EnumChildWindows(s_hTab[i], UserTab_Record, i);
        }
        {   /* 크기 맞춤용 원래 위치 */
            RECT pc;
            GetWindowRect(tab, &s_userTab0);
            MapWindowPoints(NULL, h, (POINT *)&s_userTab0, 2);
            GetClientRect(h, &pc);
            s_userW0 = pc.right;
            s_userH0 = pc.bottom;
            s_userLayoutOk = TRUE;
        }
        UserPage_ShowTab(UT_ACCOUNT);
        SetDirty(PAGE_USER, FALSE);
        return TRUE;
    }
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->idFrom == IDC_USER_TAB && nh->code == TCN_SELCHANGE) {
            UserPage_ShowTab(TabCtrl_GetCurSel(nh->hwndFrom));
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_APPLY)  { UserPage_Apply(); return TRUE; }
        if (LOWORD(wp) == IDC_REVERT) { UserPage_Load(s_editIdx); return TRUE; }
        break;
    }
    return FALSE;
}

/* ================================================================== */
/*  페이지: 세션                                                       */
/* ================================================================== */
static SESSINFO s_sess[256];

void SessionsPage_Refresh(void)
{
    HWND  h = s_hPage[PAGE_SESSIONS], lv;
    int   n, i, sel, selRow = -1;
    DWORD selId = 0;
    WCHAR t[64];
    LVITEMW it;

    if (!h) return;
    lv = GetDlgItem(h, IDC_SESS_LIST);
    sel = LvSel(lv);
    if (sel >= 0) {
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_PARAM;
        it.iItem = sel;
        ListView_GetItem(lv, &it);
        selId = (DWORD)it.lParam;
    }
    n = Eng_Snapshot(s_sess, 256);

    SendMessageW(lv, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(lv);
    for (i = 0; i < n; i++) {
        SESSINFO *s = &s_sess[i];
        int r;
        _snwprintf(t, 64, L"%06u", s->id);
        r = LvAddRow(lv, i, t, (LPARAM)s->id);
        LvSet(lv, r, 1, s->user);
        LvSet(lv, r, 2, s->ip);
        _snwprintf(t, 64, L"%02d-%02d %02d:%02d:%02d", s->connected.wMonth, s->connected.wDay,
                   s->connected.wHour, s->connected.wMinute, s->connected.wSecond);
        LvSet(lv, r, 3, t);
        _snwprintf(t, 64, L"%u:%02u", s->idleSec / 60, s->idleSec % 60);
        LvSet(lv, r, 4, t);
        LvSet(lv, r, 5, s->lastCmd);
        LvSet(lv, r, 6, s->status);
        if (s->id == selId) selRow = r;
    }
    SendMessageW(lv, WM_SETREDRAW, TRUE, 0);
    LvSelect(lv, selRow);
    _snwprintf(t, 64, L"세션 %d개 (1초마다 갱신)", n);
    SetDlgItemTextW(h, IDC_SESS_COUNT, t);
    EnableWindow(GetDlgItem(h, IDC_SESS_KICK), selRow >= 0);
}

static INT_PTR CALLBACK SessionsPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    static const int anchors[] = { IDC_SESS_KICK, IDC_SESS_COUNT };
    switch (msg) {
    case WM_INITDIALOG: {
        HWND lv = GetDlgItem(h, IDC_SESS_LIST);
        InitPageCommon(h);
        LvInit(lv);
        LvAddCol(lv, 0, L"ID", 34);
        LvAddCol(lv, 1, L"사용자", 50);
        LvAddCol(lv, 2, L"IP 주소", 62);
        LvAddCol(lv, 3, L"접속 시각", 62);
        LvAddCol(lv, 4, L"유휴", 30);
        LvAddCol(lv, 5, L"최근 명령", 90);
        LvAddCol(lv, 6, L"상태", 160);
        Anchor_Init(h, PAGE_SESSIONS, IDC_SESS_LIST, anchors, 2);
        return TRUE;
    }
    case WM_SIZE:
        Anchor_Layout(h, PAGE_SESSIONS);
        return TRUE;
    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->idFrom == IDC_SESS_LIST && nh->code == LVN_ITEMCHANGED) {
            EnableWindow(GetDlgItem(h, IDC_SESS_KICK), LvSel(nh->hwndFrom) >= 0);
            return TRUE;
        }
        break;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_SESS_KICK) {
            HWND lv = GetDlgItem(h, IDC_SESS_LIST);
            int  sel = LvSel(lv);
            LVITEMW it;
            if (sel < 0) return TRUE;
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_PARAM;
            it.iItem = sel;
            ListView_GetItem(lv, &it);
            if (MessageBoxW(h, L"선택한 세션의 연결을 끊을까요?", APP_TITLE, MB_YESNO | MB_ICONQUESTION) == IDYES)
                Eng_Kick((DWORD)it.lParam);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ================================================================== */
/*  페이지: 로그                                                       */
/* ================================================================== */
void LogPage_Append(int kind, const WCHAR *line)
{
    HWND   h = s_hPage[PAGE_LOG], ed;
    int    len;
    BOOL   showCmd, showReply;

    if (!h) return;
    EnterCriticalSection(&g_cfgLock);
    showCmd = g_cfg.logShowCmd;
    showReply = g_cfg.logShowReply;
    LeaveCriticalSection(&g_cfgLock);
    if (kind == LOG_CMD && !showCmd) return;
    if (kind == LOG_REPLY && !showReply) return;

    ed = GetDlgItem(h, IDC_LOG_EDIT);
    len = GetWindowTextLengthW(ed);
    if (len > 400000) {                     /* 오래된 앞부분 잘라내기 */
        SendMessageW(ed, EM_SETSEL, 0, 100000);
        SendMessageW(ed, EM_REPLACESEL, FALSE, (LPARAM)L"");
        len = GetWindowTextLengthW(ed);
    }
    SendMessageW(ed, EM_SETSEL, len, len);
    SendMessageW(ed, EM_REPLACESEL, FALSE, (LPARAM)line);
    SendMessageW(ed, EM_REPLACESEL, FALSE, (LPARAM)L"\r\n");
}

/* 여러 줄을 한 번에 붙임 (편집 상자 갱신을 1회로) */
void LogPage_AppendMany(const LOGENT *e, int n, int dropped)
{
    HWND   h = s_hPage[PAGE_LOG], ed;
    BOOL   showCmd, showReply;
    size_t total = 64, pos = 0;
    WCHAR *buf;
    int    i, len;

    if (!h || (n <= 0 && !dropped)) return;
    EnterCriticalSection(&g_cfgLock);
    showCmd = g_cfg.logShowCmd;
    showReply = g_cfg.logShowReply;
    LeaveCriticalSection(&g_cfgLock);

    for (i = 0; i < n; i++) total += wcslen(e[i].text) + 2;
    buf = (WCHAR *)malloc(total * sizeof(WCHAR));
    if (!buf) return;
    if (dropped > 0) pos += (size_t)_snwprintf(buf + pos, 63, L"... (화면이 바빠 %d줄 생략) ...\r\n", dropped);
    for (i = 0; i < n; i++) {
        size_t l;
        if (e[i].kind == LOG_CMD && !showCmd) continue;
        if (e[i].kind == LOG_REPLY && !showReply) continue;
        l = wcslen(e[i].text);
        memcpy(buf + pos, e[i].text, l * sizeof(WCHAR));
        pos += l;
        buf[pos++] = L'\r'; buf[pos++] = L'\n';
    }
    buf[pos] = 0;
    if (pos) {
        ed = GetDlgItem(h, IDC_LOG_EDIT);
        len = GetWindowTextLengthW(ed);
        if (len > 400000) {                     /* 오래된 앞부분 잘라내기 */
            SendMessageW(ed, EM_SETSEL, 0, 100000);
            SendMessageW(ed, EM_REPLACESEL, FALSE, (LPARAM)L"");
            len = GetWindowTextLengthW(ed);
        }
        SendMessageW(ed, EM_SETSEL, len, len);
        SendMessageW(ed, EM_REPLACESEL, FALSE, (LPARAM)buf);
    }
    free(buf);
}

static INT_PTR CALLBACK LogPageProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    static const int anchors[] = { IDC_LOG_CMD, IDC_LOG_REPLY, IDC_LOG_CLEAR, IDC_LOG_OPENDIR };
    (void)lp;
    switch (msg) {
    case WM_INITDIALOG:
        InitPageCommon(h);
        SendDlgItemMessageW(h, IDC_LOG_EDIT, WM_SETFONT, (WPARAM)Main_GetMonoFont(), FALSE);
        SendDlgItemMessageW(h, IDC_LOG_EDIT, EM_SETLIMITTEXT, 0x7FFFFFFE, 0);
        CheckDlgButton(h, IDC_LOG_CMD, g_cfg.logShowCmd ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(h, IDC_LOG_REPLY, g_cfg.logShowReply ? BST_CHECKED : BST_UNCHECKED);
        Anchor_Init(h, PAGE_LOG, IDC_LOG_EDIT, anchors, 4);
        return TRUE;
    case WM_SIZE:
        Anchor_Layout(h, PAGE_LOG);
        return TRUE;
    case WM_CTLCOLORSTATIC:
        /* 읽기 전용 에디트를 흰 바탕으로 (회색보다 읽기 편함) */
        if ((HWND)lp == GetDlgItem(h, IDC_LOG_EDIT)) {
            SetBkColor((HDC)wp, GetSysColor(COLOR_WINDOW));
            SetTextColor((HDC)wp, GetSysColor(COLOR_WINDOWTEXT));
            return (INT_PTR)GetSysColorBrush(COLOR_WINDOW);
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_LOG_CMD:
        case IDC_LOG_REPLY:
            EnterCriticalSection(&g_cfgLock);
            g_cfg.logShowCmd = IsDlgButtonChecked(h, IDC_LOG_CMD) == BST_CHECKED;
            g_cfg.logShowReply = IsDlgButtonChecked(h, IDC_LOG_REPLY) == BST_CHECKED;
            LeaveCriticalSection(&g_cfgLock);
            Config_Save();
            return TRUE;
        case IDC_LOG_CLEAR:
            SetDlgItemTextW(h, IDC_LOG_EDIT, L"");
            return TRUE;
        case IDC_LOG_OPENDIR:
            Main_OpenLogDir();
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/* ================================================================== */
/*  페이지 관리                                                        */
/* ================================================================== */
HWND Pages_Create(int page, HWND parent)
{
    static const int tmpl[PAGE_COUNT] = { IDD_PAGE_SERVER, IDD_PAGE_SETTINGS, IDD_PAGE_USERS,
                                          IDD_PAGE_USER, IDD_PAGE_SESSIONS, IDD_PAGE_LOG };
    static DLGPROC procs[PAGE_COUNT] = { ServerPageProc, SettingsPageProc, UsersPageProc,
                                         UserPageProc, SessionsPageProc, LogPageProc };
    HWND h;
    if (page < 0 || page >= PAGE_COUNT) return NULL;
    h = CreateDialogParamW(g_hInst, MAKEINTRESOURCEW(tmpl[page]), parent, procs[page], 0);
    s_hPage[page] = h;
    if (page == PAGE_SETTINGS) SettingsPage_Load();
    if (page == PAGE_SETTINGS || page == PAGE_USER) SetDirty(page, FALSE);
    return h;
}

BOOL Pages_IsDirty(int page)
{
    return (page >= 0 && page < PAGE_COUNT) ? s_dirty[page] : FALSE;
}

BOOL Pages_Apply(int page)
{
    if (page == PAGE_SETTINGS) return SettingsPage_Apply();
    if (page == PAGE_USER)     return UserPage_Apply();
    return TRUE;
}

void Pages_Revert(int page)
{
    if (page == PAGE_SETTINGS) SettingsPage_Load();
    else if (page == PAGE_USER && s_editIdx >= 0) UserPage_Load(s_editIdx);
    else SetDirty(page, FALSE);
}

void Pages_Layout(int page, HWND hPage)
{
    (void)page; (void)hPage;
}
