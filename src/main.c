/*
 * main.c - 메인 창 (Serv-U 6.x 스타일: 왼쪽 트리 + 오른쪽 페이지), 트레이 아이콘
 */
#include "common.h"
#include "tls.h"

/* 트리 이미지 인덱스 */
enum { IMG_RUN, IMG_STOP, IMG_SETTINGS, IMG_USERS, IMG_USER, IMG_USEROFF, IMG_ACTIVITY, IMG_SESSIONS, IMG_LOG, IMG_COUNT };

#define NODE(page, idx)   ((LPARAM)(((page) << 16) | ((idx) & 0xFFFF)))
#define NODE_PAGE(lp)     ((int)(((lp) >> 16) & 0xFFFF))
#define NODE_IDX(lp)      ((int)((lp) & 0xFFFF))

#define ID_TREE     100
#define ID_STATUS   101
#define TIMER_UI    1
#define TIMER_LOG   2

static HWND      s_hTree, s_hStatus;
static HWND      s_pages[PAGE_COUNT];
static int       s_curPage = -1;
static HTREEITEM s_hRoot, s_hSettings, s_hUsers, s_hGroups, s_hActivity, s_hSessions, s_hLog;
static HFONT     s_hFont, s_hTitleFont, s_hMonoFont, s_hTreeFont;
static HIMAGELIST s_hImg;
static HICON     s_hIconRunBig, s_hIconRunSm, s_hIconStopSm, s_hIconConnSm, s_hIconXferSm;
static ULONGLONG s_bpsDown, s_bpsUp;       /* 최근 1초 전송 속도 */
static int       s_xferHold;               /* 전송 중 표시를 잠깐 유지 (짧은 전송도 보이게) */
static int       s_dpi = 96;
static int       s_treeW;
static BOOL      s_dragging;
static BOOL      s_suppressSel;
static BOOL      s_exiting;
static BOOL      s_trayTipShown;
static UINT      s_msgTaskbarCreated;

static int Scale(int v) { return MulDiv(v, s_dpi, 96); }

HFONT Main_GetFont(void)      { return s_hFont; }
HFONT Main_GetMonoFont(void)  { return s_hMonoFont; }
HFONT Main_GetTitleFont(void) { return s_hTitleFont; }

/* ------------------------------------------------------------------ */
/* 트레이 */
static BOOL s_trayOk;                    /* 트레이 아이콘이 등록되어 있는 것으로 알고 있음 */

static void Tray_Set(DWORD msg, BOOL balloon)
{
    BOOL ok;
    NOTIFYICONDATAW nid;
    BOOL run = Eng_IsRunning();
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd   = g_hMain;
    nid.uID    = 1;
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    nid.uCallbackMessage = WM_APP_TRAY;
    {   /* 정지 = 회색, 대기 = 초록, 접속 있음 = 파랑, 전송 중 = 파랑 + 빨간 점 */
        int ns = Eng_SessionCount();
        nid.hIcon = !run ? s_hIconStopSm :
                    s_xferHold > 0 ? (s_hIconXferSm ? s_hIconXferSm : s_hIconRunSm) :
                    ns > 0 ? (s_hIconConnSm ? s_hIconConnSm : s_hIconRunSm) : s_hIconRunSm;
        if (run && s_xferHold > 0) {
            WCHAR sd[32], su[32];
            FormatBytes(s_bpsDown, sd, 32);
            FormatBytes(s_bpsUp, su, 32);
            _snwprintf(nid.szTip, 127, L"%s - 전송 중 (세션 %d)\n↓ %s/s  ↑ %s/s", APP_TITLE, ns, sd, su);
        } else {
            _snwprintf(nid.szTip, 127, L"%s - %s%s (세션 %d)", APP_TITLE, run ? L"실행 중" : L"정지됨", g_remote ? L" [서비스]" : L"", ns);
        }
    }
    if (balloon) {
        nid.uFlags |= NIF_INFO;
        WCPY(nid.szInfoTitle, APP_TITLE);
        WCPY(nid.szInfo, L"트레이에서 계속 실행 중입니다.\n아이콘을 두 번 클릭하면 창이 열립니다.");
        nid.dwInfoFlags = NIIF_INFO;
    }
    ok = Shell_NotifyIconW(msg, &nid);
    if (msg == NIM_ADD) {
        s_trayOk = ok;                   /* 부팅 직후 탐색기가 아직 없으면 실패 → 1초 타이머가 다시 시도 */
    } else if (msg == NIM_MODIFY && !ok) {
        /* 아이콘이 사라졌음(탐색기 재시작·알림 영역 초기화 등): 다시 등록 */
        nid.uFlags &= ~NIF_INFO;
        ok = Shell_NotifyIconW(NIM_ADD, &nid);
        if (ok && s_trayOk) LogMsg(LOG_SYS, 0, L"트레이 아이콘이 사라져 다시 등록했습니다.");
        s_trayOk = ok;
    }
}

static void Tray_Remove(void)
{
    NOTIFYICONDATAW nid;
    ZeroMemory(&nid, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hMain;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

static void ShowMain(void)
{
    ShowWindow(g_hMain, SW_SHOW);
    if (IsIconic(g_hMain)) ShowWindow(g_hMain, SW_RESTORE);
    SetForegroundWindow(g_hMain);
}

static void HideToTray(void)
{
    ShowWindow(g_hMain, SW_HIDE);
    if (!s_trayTipShown) {
        s_trayTipShown = TRUE;
        Tray_Set(NIM_MODIFY, TRUE);
    }
}

/* ------------------------------------------------------------------ */
/* 전송 속도: 누적 바이트의 1초 간 증가량 */
static void Speed_Tick(void)
{
    static ULONGLONG s_t0, s_d0, s_u0;
    LONG conn, logins;
    LONGLONG d, u;
    DWORD sec;
    ULONGLONG now = GetTickCount64();
    Eng_GetStats(&conn, &logins, &d, &u, &sec);
    if (s_t0 && now - s_t0 >= 500) {
        ULONGLONG ms = now - s_t0;
        s_bpsDown = ((ULONGLONG)d >= s_d0) ? ((ULONGLONG)d - s_d0) * 1000 / ms : 0;   /* 서버 재시작으로 줄면 0 */
        s_bpsUp   = ((ULONGLONG)u >= s_u0) ? ((ULONGLONG)u - s_u0) * 1000 / ms : 0;
        if (s_bpsDown || s_bpsUp) s_xferHold = 2; else if (s_xferHold > 0) s_xferHold--;
        s_t0 = now; s_d0 = (ULONGLONG)d; s_u0 = (ULONGLONG)u;
    } else if (!s_t0) {
        s_t0 = now; s_d0 = (ULONGLONG)d; s_u0 = (ULONGLONG)u;
    }
}

void Main_GetSpeed(ULONGLONG *downBps, ULONGLONG *upBps)
{
    *downBps = s_bpsDown;
    *upBps = s_bpsUp;
}

/* ------------------------------------------------------------------ */
/* 상태 표시 */
static void UpdateStatusBar(void)
{
    WCHAR t[160], dn[32], up[32], sd[32], su[32];
    LONG  conn, logins;
    LONGLONG d, u;
    DWORD upSec;
    int   port;

    Eng_GetStats(&conn, &logins, &d, &u, &upSec);
    EnterCriticalSection(&g_cfgLock);
    port = g_cfg.port;
    LeaveCriticalSection(&g_cfgLock);

    SendMessageW(s_hStatus, SB_SETTEXTW, 0, (LPARAM)((g_remote && !Eng_Connected()) ? L" ⚠ 서비스 연결 안 됨" :
                   Eng_IsRunning() ? (g_remote ? L" ● 서버 실행 중 (서비스)" : L" ● 서버 실행 중") : L" ○ 서버 정지됨"));
    _snwprintf(t, 128, L" 포트 %d", port);
    SendMessageW(s_hStatus, SB_SETTEXTW, 1, (LPARAM)t);
    _snwprintf(t, 128, L" 세션 %d", Eng_SessionCount());
    SendMessageW(s_hStatus, SB_SETTEXTW, 2, (LPARAM)t);
    FormatBytes((ULONGLONG)d, dn, 32);
    FormatBytes((ULONGLONG)u, up, 32);
    FormatBytes(s_bpsDown, sd, 32);
    FormatBytes(s_bpsUp, su, 32);
    _snwprintf(t, 160, L" ↓ %s (%s/s)   ↑ %s (%s/s)", dn, sd, up, su);
    t[159] = 0;
    SendMessageW(s_hStatus, SB_SETTEXTW, 3, (LPARAM)t);
}

static void UpdateState(void)
{
    TVITEMW it;
    BOOL run = Eng_IsRunning();
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    it.hItem = s_hRoot;
    it.pszText = run ? L"로컬 서버 - 실행 중" : L"로컬 서버 - 정지됨";
    it.iImage = it.iSelectedImage = run ? IMG_RUN : IMG_STOP;
    TreeView_SetItem(s_hTree, &it);
    Tray_Set(NIM_MODIFY, FALSE);
    UpdateStatusBar();
    ServerPage_Update();
}

/* ------------------------------------------------------------------ */
/* 트리 */
static HTREEITEM TreeAdd(HTREEITEM parent, const WCHAR *text, int img, LPARAM lp)
{
    TVINSERTSTRUCTW tis;
    ZeroMemory(&tis, sizeof(tis));
    tis.hParent = parent;
    tis.hInsertAfter = TVI_LAST;
    tis.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE | TVIF_PARAM;
    tis.item.pszText = (LPWSTR)text;
    tis.item.iImage = tis.item.iSelectedImage = img;
    tis.item.lParam = lp;
    return TreeView_InsertItem(s_hTree, &tis);
}

static void BuildTree(void)
{
    s_hRoot     = TreeAdd(TVI_ROOT, L"로컬 서버", IMG_STOP, NODE(PAGE_SERVER, 0));
    s_hSettings = TreeAdd(s_hRoot, L"설정", IMG_SETTINGS, NODE(PAGE_SETTINGS, 0));
    s_hUsers    = TreeAdd(s_hRoot, L"사용자", IMG_USERS, NODE(PAGE_USERS, 0));
    s_hGroups   = TreeAdd(s_hRoot, L"그룹", IMG_USERS, NODE(PAGE_USERS, GROUP_FLAG));
    s_hActivity = TreeAdd(s_hRoot, L"활동", IMG_ACTIVITY, NODE(PAGE_SESSIONS, 0));
    s_hSessions = TreeAdd(s_hActivity, L"세션", IMG_SESSIONS, NODE(PAGE_SESSIONS, 0));
    s_hLog      = TreeAdd(s_hActivity, L"로그", IMG_LOG, NODE(PAGE_LOG, 0));
    Main_RebuildUserTree(-1);
    TreeView_Expand(s_hTree, s_hRoot, TVE_EXPAND);
    TreeView_Expand(s_hTree, s_hActivity, TVE_EXPAND);
}

/* idx: 사용자 인덱스, 또는 그룹 인덱스 | GROUP_FLAG */
static HTREEITEM FindUserItem(int idx)
{
    HTREEITEM h = TreeView_GetChild(s_hTree, IS_GROUP_IDX(idx) ? s_hGroups : s_hUsers);
    TVITEMW it;
    while (h) {
        ZeroMemory(&it, sizeof(it));
        it.mask = TVIF_PARAM;
        it.hItem = h;
        TreeView_GetItem(s_hTree, &it);
        if (NODE_IDX(it.lParam) == idx) return h;
        h = TreeView_GetNextSibling(s_hTree, h);
    }
    return NULL;
}

void Main_RebuildUserTree(int selectIdx)
{
    HTREEITEM h, sel = NULL;
    int i;
    WCHAR name[NAME_LEN];
    BOOL dis, more;

    s_suppressSel = TRUE;
    if (selectIdx != -1) TreeView_SelectItem(s_hTree, NULL);   /* 아래에서 다시 선택할 때 알림이 오도록 */
    while ((h = TreeView_GetChild(s_hTree, s_hUsers)) != NULL)
        TreeView_DeleteItem(s_hTree, h);
    while ((h = TreeView_GetChild(s_hTree, s_hGroups)) != NULL)
        TreeView_DeleteItem(s_hTree, h);
    for (i = 0; ; i++) {
        EnterCriticalSection(&g_cfgLock);
        if (i >= g_cfg.nUsers) { LeaveCriticalSection(&g_cfgLock); break; }
        WCPY(name, g_cfg.users[i].name);
        dis = g_cfg.users[i].disabled;
        LeaveCriticalSection(&g_cfgLock);
        h = TreeAdd(s_hUsers, name, dis ? IMG_USEROFF : IMG_USER, NODE(PAGE_USER, i));
        if (i == selectIdx) sel = h;
    }
    for (i = 0; ; i++) {
        EnterCriticalSection(&g_cfgLock);
        more = i < g_cfg.nGroups;
        if (more) WCPY(name, g_cfg.groups[i].name);
        LeaveCriticalSection(&g_cfgLock);
        if (!more) break;
        h = TreeAdd(s_hGroups, name, IMG_USERS, NODE(PAGE_USER, i | GROUP_FLAG));
        if ((i | GROUP_FLAG) == selectIdx) sel = h;
    }
    TreeView_Expand(s_hTree, s_hUsers, TVE_EXPAND);
    TreeView_Expand(s_hTree, s_hGroups, TVE_EXPAND);
    s_suppressSel = FALSE;

    if (sel) {
        TreeView_SelectItem(s_hTree, sel);
    } else if (selectIdx == -2) {
        TreeView_SelectItem(s_hTree, s_hUsers);
    } else if (selectIdx == -3) {
        TreeView_SelectItem(s_hTree, s_hGroups);
    }
}

void Main_UpdateUserItem(int idx)
{
    HTREEITEM h = FindUserItem(idx);
    TVITEMW it;
    WCHAR name[NAME_LEN];
    BOOL dis = FALSE, group = IS_GROUP_IDX(idx);
    int  i = GIDX(idx);
    if (!h) return;
    EnterCriticalSection(&g_cfgLock);
    if (group) {
        if (i >= g_cfg.nGroups) { LeaveCriticalSection(&g_cfgLock); return; }
        WCPY(name, g_cfg.groups[i].name);
    } else {
        if (i >= g_cfg.nUsers) { LeaveCriticalSection(&g_cfgLock); return; }
        WCPY(name, g_cfg.users[i].name);
        dis = g_cfg.users[i].disabled;
    }
    LeaveCriticalSection(&g_cfgLock);
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    it.hItem = h;
    it.pszText = name;
    it.iImage = it.iSelectedImage = group ? IMG_USERS : (dis ? IMG_USEROFF : IMG_USER);
    TreeView_SetItem(s_hTree, &it);
}

void Main_SelectUser(int idx)
{
    HTREEITEM h = FindUserItem(idx);
    if (h) TreeView_SelectItem(s_hTree, h);
}

int Main_SelectedUser(void)
{
    HTREEITEM h = TreeView_GetSelection(s_hTree);
    TVITEMW it;
    if (!h) return -1;
    ZeroMemory(&it, sizeof(it));
    it.mask = TVIF_PARAM;
    it.hItem = h;
    TreeView_GetItem(s_hTree, &it);
    if (NODE_PAGE(it.lParam) == PAGE_USER) return NODE_IDX(it.lParam);
    if (NODE_PAGE(it.lParam) == PAGE_USERS) return UsersPage_Selected();
    return -1;
}

static void SelectNode(HTREEITEM h)
{
    if (h) TreeView_SelectItem(s_hTree, h);
}

/* ------------------------------------------------------------------ */
/* 페이지 */
static void Layout(void)
{
    RECT rc, rs;
    int  sh, i, x;
    GetClientRect(g_hMain, &rc);
    SendMessageW(s_hStatus, WM_SIZE, 0, 0);
    GetWindowRect(s_hStatus, &rs);
    sh = rs.bottom - rs.top;
    {
        int parts[4];
        int w = rc.right;
        parts[0] = Scale(150);
        parts[1] = parts[0] + Scale(90);
        parts[2] = parts[1] + Scale(90);
        parts[3] = -1;
        (void)w;
        SendMessageW(s_hStatus, SB_SETPARTS, 4, (LPARAM)parts);
    }
    if (s_treeW < Scale(120)) s_treeW = Scale(120);
    if (s_treeW > rc.right - Scale(300)) s_treeW = max(Scale(120), rc.right - Scale(300));
    MoveWindow(s_hTree, 0, 0, s_treeW, rc.bottom - sh, TRUE);
    x = s_treeW + Scale(5);
    for (i = 0; i < PAGE_COUNT; i++)
        if (s_pages[i]) MoveWindow(s_pages[i], x, 0, rc.right - x, rc.bottom - sh, TRUE);
}

static void ShowPage(int page)
{
    int i;
    for (i = 0; i < PAGE_COUNT; i++)              /* 먼저 다른 페이지를 모두 숨김 */
        if (s_pages[i] && i != page) ShowWindow(s_pages[i], SW_HIDE);
    if (s_pages[page]) {
        ShowWindow(s_pages[page], SW_SHOW);
        /* 옛 페이지 그림이 남지 않게 새 페이지 전체를 지우고 다시 그림 */
        RedrawWindow(s_pages[page], NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    }
    s_curPage = page;
}

HWND Main_CurrentPageWnd(void)
{
    return (s_curPage >= 0) ? s_pages[s_curPage] : NULL;
}

/* 변경 내용이 있으면 확인. FALSE = 이동 취소 */
static BOOL ConfirmLeavePage(void)
{
    int r;
    if (s_curPage < 0 || !Pages_IsDirty(s_curPage)) return TRUE;
    r = MessageBoxW(g_hMain, L"변경한 내용이 아직 적용되지 않았습니다.\n적용하시겠습니까?",
                    APP_TITLE, MB_YESNOCANCEL | MB_ICONQUESTION);
    if (r == IDCANCEL) return FALSE;
    if (r == IDYES) return Pages_Apply(s_curPage);
    Pages_Revert(s_curPage);
    return TRUE;
}

static void OnTreeSelChanged(LPARAM lp)
{
    int page = NODE_PAGE(lp);
    switch (page) {
    case PAGE_USER:     UserPage_Load(NODE_IDX(lp)); break;
    case PAGE_SETTINGS: SettingsPage_Load(); break;
    case PAGE_USERS:    UsersPage_SetMode(IS_GROUP_IDX(NODE_IDX(lp))); UsersPage_Refresh(); break;
    case PAGE_SESSIONS: SessionsPage_Refresh(); break;
    case PAGE_SERVER:   ServerPage_Update(); break;
    }
    ShowPage(page);
}

/* ------------------------------------------------------------------ */
static HICON LoadIco(int id, int size)
{
    return (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(id), IMAGE_ICON, size, size, LR_DEFAULTCOLOR);
}

static void CreateFonts(void)
{
    LOGFONTW lf;
    HDC hdc = GetDC(NULL);
    s_dpi = GetDeviceCaps(hdc, LOGPIXELSY);
    ReleaseDC(NULL, hdc);

    ZeroMemory(&lf, sizeof(lf));
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    WCPY(lf.lfFaceName, L"맑은 고딕");
    lf.lfHeight = -MulDiv(9, s_dpi, 72);
    lf.lfWeight = FW_NORMAL;
    s_hFont = CreateFontIndirectW(&lf);

    lf.lfHeight = -MulDiv(10, s_dpi, 72);
    s_hTreeFont = CreateFontIndirectW(&lf);

    lf.lfHeight = -MulDiv(12, s_dpi, 72);
    lf.lfWeight = FW_SEMIBOLD;
    s_hTitleFont = CreateFontIndirectW(&lf);

    lf.lfHeight = -MulDiv(9, s_dpi, 72);
    lf.lfWeight = FW_NORMAL;
    WCPY(lf.lfFaceName, L"굴림체");          /* 한글 고정폭 (Windows 기본 포함) */
    s_hMonoFont = CreateFontIndirectW(&lf);
}

static void OnCreate(HWND hwnd)
{
    int i, sm, ids[IMG_COUNT] = { IDI_RUN, IDI_STOP, IDI_T_SETTINGS, IDI_T_USERS, IDI_T_USER,
                                  IDI_T_USEROFF, IDI_T_ACTIVITY, IDI_T_SESSIONS, IDI_T_LOG };
    g_hMain = hwnd;
    s_treeW = Scale(200);

    sm = Scale(16);
    s_hImg = ImageList_Create(sm, sm, ILC_COLOR32 | ILC_MASK, IMG_COUNT, 0);
    for (i = 0; i < IMG_COUNT; i++) {
        HICON h = LoadIco(ids[i], sm);
        ImageList_AddIcon(s_hImg, h);
        DestroyIcon(h);
    }
    s_hIconRunSm  = LoadIco(IDI_RUN, GetSystemMetrics(SM_CXSMICON));
    s_hIconStopSm = LoadIco(IDI_STOP, GetSystemMetrics(SM_CXSMICON));
    s_hIconConnSm = LoadIco(IDI_RUN_CONN, GetSystemMetrics(SM_CXSMICON));
    s_hIconXferSm = LoadIco(IDI_RUN_XFER, GetSystemMetrics(SM_CXSMICON));

    s_hTree = CreateWindowExW(0, WC_TREEVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_LINESATROOT | TVS_HASBUTTONS |
        TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_TRACKSELECT,
        0, 0, 100, 100, hwnd, (HMENU)ID_TREE, g_hInst, NULL);
    SendMessageW(s_hTree, WM_SETFONT, (WPARAM)s_hTreeFont, FALSE);
    TreeView_SetImageList(s_hTree, s_hImg, TVSIL_NORMAL);
    TreeView_SetItemHeight(s_hTree, Scale(22));
    SetWindowTheme(s_hTree, L"Explorer", NULL);
    TreeView_SetExtendedStyle(s_hTree, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS, TVS_EX_DOUBLEBUFFER | TVS_EX_FADEINOUTEXPANDOS);
    TreeView_SetIndent(s_hTree, Scale(14));

    s_hStatus = CreateWindowExW(0, STATUSCLASSNAMEW, L"", WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, hwnd, (HMENU)ID_STATUS, g_hInst, NULL);
    SendMessageW(s_hStatus, WM_SETFONT, (WPARAM)s_hFont, FALSE);

    for (i = 0; i < PAGE_COUNT; i++)
        s_pages[i] = Pages_Create(i, hwnd);

    BuildTree();
    if (s_msgTaskbarCreated) {
        typedef BOOL (WINAPI *CWMFEX)(HWND, UINT, DWORD, void *);
        CWMFEX fn = (CWMFEX)GetProcAddress(GetModuleHandleW(L"user32.dll"), "ChangeWindowMessageFilterEx");
        if (fn) fn(hwnd, s_msgTaskbarCreated, 1 /* MSGFLT_ALLOW */, NULL);
    }
    Tray_Set(NIM_ADD, FALSE);
    Layout();
    TreeView_SelectItem(s_hTree, s_hRoot);
    OnTreeSelChanged(NODE(PAGE_SERVER, 0));
    UpdateState();
    SetTimer(hwnd, TIMER_UI, 1000, NULL);
    SetTimer(hwnd, TIMER_LOG, 100, NULL);
}

static void DoExit(void)
{
    int n = g_remote ? 0 : Eng_SessionCount();     /* 서비스에 연결된 경우 창을 닫아도 서버는 계속 실행 */
    if (n > 0) {
        WCHAR m[160];
        _snwprintf(m, 160, L"접속 중인 세션이 %d개 있습니다.\n모두 끊고 종료하시겠습니까?", n);
        ShowMain();
        if (MessageBoxW(g_hMain, m, APP_TITLE, MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    if (!ConfirmLeavePage()) { ShowMain(); return; }
    s_exiting = TRUE;
    DestroyWindow(g_hMain);
}

static void OpenFolder(const WCHAR *path)
{
    if (!EnsureDir(path)) {
        MessageBoxW(g_hMain, L"폴더를 열 수 없습니다.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    ShellExecuteW(g_hMain, L"open", path, NULL, NULL, SW_SHOWNORMAL);
}

void Main_OpenRoot(void)
{
    WCHAR p[MAX_PATH];
    EnterCriticalSection(&g_cfgLock);
    WCPY(p, g_cfg.rootDir);
    LeaveCriticalSection(&g_cfgLock);
    OpenFolder(p);
}

void Main_OpenLogDir(void)
{
    WCHAR p[MAX_PATH];
    _snwprintf(p, MAX_PATH, L"%s\\Logs", g_exeDir);
    p[MAX_PATH - 1] = 0;
    OpenFolder(p);
}

void Main_StartServer(void)
{
    if (!Eng_Start())
        MessageBoxW(g_hMain, L"서버를 시작하지 못했습니다.\n로그에서 원인을 확인하세요.", APP_TITLE, MB_ICONERROR);
    UpdateState();
}

void Main_StopServer(void)
{
    int n = Eng_SessionCount();
    if (n > 0) {
        WCHAR m[160];
        _snwprintf(m, 160, L"접속 중인 세션이 %d개 있습니다.\n모두 끊고 서버를 정지하시겠습니까?", n);
        if (MessageBoxW(g_hMain, m, APP_TITLE, MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    Eng_Stop();
    UpdateState();
}

/* ------------------------------------------------------------------ */
/* 설정 백업 / 복원 (FtpServer.ini 통째로) */
static BOOL PickIni(HWND owner, BOOL save, WCHAR *path)
{
    OPENFILENAMEW of;
    ZeroMemory(&of, sizeof(of));
    of.lStructSize = sizeof(of);
    of.hwndOwner   = owner;
    of.lpstrFilter = L"설정 파일 (*.ini)\0*.ini\0모든 파일 (*.*)\0*.*\0";
    of.lpstrFile   = path;
    of.nMaxFile    = MAX_PATH;
    of.lpstrInitialDir = g_exeDir;
    of.lpstrDefExt = L"ini";
    if (save) {
        of.lpstrTitle = L"설정 백업 - 저장할 파일";
        of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        return GetSaveFileNameW(&of);
    }
    of.lpstrTitle = L"설정 복원 - 백업 파일 선택";
    of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    return GetOpenFileNameW(&of);
}

/* ---------------- 프로그램 업데이트 / 되돌리기 (update.bat 호출) ---------------- */
#pragma comment(lib, "version.lib")

static BOOL FileVerText(const WCHAR *path, WCHAR *out, int cch)
{
    DWORD h = 0, sz = GetFileVersionInfoSizeW(path, &h);
    BYTE *buf;
    VS_FIXEDFILEINFO *fi = NULL;
    UINT n = 0;
    BOOL ok = FALSE;
    out[0] = 0;
    if (!sz) return FALSE;
    buf = (BYTE *)malloc(sz);
    if (!buf) return FALSE;
    if (GetFileVersionInfoW(path, 0, sz, buf) && VerQueryValueW(buf, L"\\", (LPVOID *)&fi, &n) && fi) {
        _snwprintf(out, cch, L"%u.%u.%u.%u", HIWORD(fi->dwFileVersionMS), LOWORD(fi->dwFileVersionMS),
                   HIWORD(fi->dwFileVersionLS), LOWORD(fi->dwFileVersionLS));
        out[cch - 1] = 0;
        ok = TRUE;
    }
    free(buf);
    return ok;
}

/* PE 머리의 Machine 값 (0x8664 = x64, 0x14c = x86). 실행 파일이 아니면 0 */
static WORD PeMachine(const WCHAR *path)
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    BYTE hd[64];
    DWORD got = 0, off, sig = 0;
    WORD m = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (ReadFile(f, hd, 64, &got, NULL) && got == 64 && hd[0] == 'M' && hd[1] == 'Z') {
        off = *(DWORD *)(hd + 0x3C);
        if (off < 0x10000000 && SetFilePointer(f, (LONG)off, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
            ReadFile(f, &sig, 4, &got, NULL) && got == 4 && sig == 0x00004550)
            if (!ReadFile(f, &m, 2, &got, NULL) || got != 2) m = 0;
    }
    CloseHandle(f);
    return m;
}

static BOOL RunUpdateBat(HWND hwnd, const WCHAR *bat, BOOL rollback)
{
    WCHAR args[MAX_PATH * 2 + 32];
    HINSTANCE r;
    _snwprintf(args, MAX_PATH * 2 + 32, L"/c \"\"%s\" %s\"", bat, rollback ? L"/rollback" : L"/update");
    args[MAX_PATH * 2 + 31] = 0;
    /* runas = UAC 확인 창. 이 창은 update.bat 이 종료한 뒤 새 파일로 다시 띄움 */
    r = ShellExecuteW(hwnd, L"runas", L"cmd.exe", args, g_exeDir, SW_SHOWNORMAL);
    return (INT_PTR)r > 32;
}

static void Main_Update(HWND hwnd)
{
    WCHAR bat[MAX_PATH], newDir[MAX_PATH], newExe[MAX_PATH], self[MAX_PATH];
    WCHAR vOld[32], vNew[32], msg[900];
    WORD  mNew, mOld;
    if (!ConfirmLeavePage()) return;

    _snwprintf(bat, MAX_PATH, L"%s\\update.bat", g_exeDir);        bat[MAX_PATH - 1] = 0;
    _snwprintf(newDir, MAX_PATH, L"%s\\new", g_exeDir);            newDir[MAX_PATH - 1] = 0;
    _snwprintf(newExe, MAX_PATH, L"%s\\new\\FtpServer.exe", g_exeDir); newExe[MAX_PATH - 1] = 0;
    GetModuleFileNameW(NULL, self, MAX_PATH);
    if (GetFileAttributesW(bat) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(hwnd, L"실행 폴더에 update.bat 이 없습니다.\n배포 폴더(dist)의 update.bat, rollback.bat 을 이 프로그램 옆에 복사한 뒤 다시 시도하세요.",
                    APP_TITLE, MB_ICONWARNING);
        return;
    }
    {   /* 매번 파일 선택 (new 폴더에 파일이 있으면 그것이 기본 선택) */
        WCHAR pick[MAX_PATH] = L"";
        OPENFILENAMEW of;
        if (GetFileAttributesW(newExe) != INVALID_FILE_ATTRIBUTES) WCpy(pick, MAX_PATH, newExe);
        ZeroMemory(&of, sizeof(of));
        of.lStructSize = sizeof(of);
        of.hwndOwner = hwnd;
        of.lpstrFilter = L"FtpServer 실행 파일 (*.exe)\0*.exe\0";
        of.lpstrFile = pick; of.nMaxFile = MAX_PATH;
        of.lpstrInitialDir = (GetFileAttributesW(newDir) != INVALID_FILE_ATTRIBUTES) ? newDir : g_exeDir;
        of.lpstrTitle = L"업데이트 - 새로 빌드한 FtpServer.exe 선택";
        of.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
        if (!GetOpenFileNameW(&of)) return;
        if (_wcsicmp(pick, self) == 0) {
            MessageBoxW(hwnd, L"지금 실행 중인 파일은 선택할 수 없습니다.", APP_TITLE, MB_ICONWARNING);
            return;
        }
        if (_wcsicmp(pick, newExe) != 0) {                /* 다른 곳의 파일이면 new 폴더로 복사 */
            CreateDirectoryW(newDir, NULL);
            if (!CopyFileW(pick, newExe, FALSE)) {
                MessageBoxW(hwnd, L"선택한 파일을 new 폴더로 복사하지 못했습니다.", APP_TITLE, MB_ICONERROR);
                return;
            }
        }
    }
    mNew = PeMachine(newExe);
    mOld = PeMachine(self);
    if (!mNew) {
        MessageBoxW(hwnd, L"new\\FtpServer.exe 가 올바른 실행 파일이 아닙니다.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    FileVerText(self, vOld, 32);
    if (!FileVerText(newExe, vNew, 32)) WCpy(vNew, 32, L"알 수 없음");
    _snwprintf(msg, 900, L"프로그램을 업데이트합니다.\n\n  현재 버전: %s\n  새 버전:   %s\n\n"
               L"%s진행하면 관리자 확인 창이 뜨고, 서비스와 이 창이 잠시 종료된 뒤 새 파일로 교체되어 자동으로 다시 시작됩니다.\n"
               L"(접속 중인 세션은 끊어집니다. 설정·사용자·로그는 그대로 유지, 이전 파일은 FtpServer.exe.bak 으로 보관)\n\n계속할까요?",
               vOld[0] ? vOld : L"?", vNew,
               (mOld && mNew != mOld) ? L"※ 경고: 새 파일의 종류(32/64비트)가 현재와 다릅니다.\n\n" : L"");
    msg[899] = 0;
    if (MessageBoxW(hwnd, msg, APP_TITLE, MB_YESNO | MB_ICONQUESTION | ((mOld && mNew != mOld) ? MB_DEFBUTTON2 : 0)) != IDYES) return;
    LogMsg(LOG_SYS, 0, L"프로그램 업데이트를 시작합니다 (%s → %s).", vOld, vNew);
    if (!RunUpdateBat(hwnd, bat, FALSE))
        MessageBoxW(hwnd, L"업데이트를 시작하지 못했습니다. (관리자 확인 창을 취소했을 수 있습니다)", APP_TITLE, MB_ICONWARNING);
}

static void Main_Rollback(HWND hwnd)
{
    WCHAR bat[MAX_PATH], bak[MAX_PATH], vB[32], vC[32], self[MAX_PATH], msg[600];
    if (!ConfirmLeavePage()) return;
    _snwprintf(bat, MAX_PATH, L"%s\\update.bat", g_exeDir);  bat[MAX_PATH - 1] = 0;
    _snwprintf(bak, MAX_PATH, L"%s\\FtpServer.exe.bak", g_exeDir); bak[MAX_PATH - 1] = 0;
    if (GetFileAttributesW(bat) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(hwnd, L"실행 폴더에 update.bat 이 없습니다.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    if (GetFileAttributesW(bak) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(hwnd, L"되돌릴 이전 파일(FtpServer.exe.bak)이 없습니다.", APP_TITLE, MB_ICONINFORMATION);
        return;
    }
    GetModuleFileNameW(NULL, self, MAX_PATH);
    FileVerText(self, vC, 32);
    if (!FileVerText(bak, vB, 32)) WCpy(vB, 32, L"알 수 없음");
    _snwprintf(msg, 600, L"이전 버전으로 되돌립니다.\n\n  현재 버전: %s\n  되돌릴 버전: %s\n\n"
               L"관리자 확인 창이 뜨고, 서비스와 이 창이 잠시 종료된 뒤 자동으로 다시 시작됩니다. 계속할까요?",
               vC[0] ? vC : L"?", vB);
    msg[599] = 0;
    if (MessageBoxW(hwnd, msg, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    LogMsg(LOG_SYS, 0, L"이전 버전으로 되돌립니다 (%s → %s).", vC, vB);
    if (!RunUpdateBat(hwnd, bat, TRUE))
        MessageBoxW(hwnd, L"되돌리기를 시작하지 못했습니다. (관리자 확인 창을 취소했을 수 있습니다)", APP_TITLE, MB_ICONWARNING);
}

static void Main_BackupConfig(HWND hwnd)
{
    WCHAR path[MAX_PATH], m[MAX_PATH + 128];
    SYSTEMTIME st;
    if (!ConfirmLeavePage()) return;                      /* 적용 안 한 변경이 있으면 먼저 물어봄 */
    if (GetFileAttributesW(g_iniPath) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(hwnd, L"저장된 설정 파일이 아직 없습니다.", APP_TITLE, MB_ICONINFORMATION);
        return;
    }
    GetLocalTime(&st);
    _snwprintf(path, MAX_PATH, L"FtpServer_backup_%04d%02d%02d_%02d%02d%02d.ini",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    path[MAX_PATH - 1] = 0;
    if (!PickIni(hwnd, TRUE, path)) return;
    if (_wcsicmp(path, g_iniPath) == 0) {
        MessageBoxW(hwnd, L"현재 설정 파일과 같은 파일입니다. 다른 이름이나 폴더를 고르세요.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    if (!CopyFileW(g_iniPath, path, FALSE)) {
        _snwprintf(m, MAX_PATH + 128, L"백업 파일을 만들지 못했습니다. (오류 %u)", GetLastError());
        MessageBoxW(hwnd, m, APP_TITLE, MB_ICONERROR);
        return;
    }
    LogMsg(LOG_SYS, 0, L"설정을 백업했습니다: %s", path);
    _snwprintf(m, MAX_PATH + 128, L"설정을 백업했습니다.\n%s\n\n(로그인 메시지 파일 Greeting.txt 등은 따로 보관하세요)", path);
    MessageBoxW(hwnd, m, APP_TITLE, MB_ICONINFORMATION);
}

static void Main_RestoreConfig(HWND hwnd)
{
    WCHAR path[MAX_PATH], keep[MAX_PATH + 64], tmp[MAX_PATH + 8], probe[16], m[MAX_PATH + 512];
    SYSTEMTIME st;
    BOOL wasRun, haveOld;

    if (!ConfirmLeavePage()) return;
    path[0] = 0;
    if (!PickIni(hwnd, FALSE, path)) return;
    if (_wcsicmp(path, g_iniPath) == 0) {
        MessageBoxW(hwnd, L"현재 사용 중인 설정 파일입니다. 백업해 둔 다른 파일을 고르세요.", APP_TITLE, MB_ICONWARNING);
        return;
    }
    probe[0] = 0;
    GetPrivateProfileStringW(L"Server", L"Port", L"", probe, 16, path);
    if (!probe[0]) {
        MessageBoxW(hwnd, L"이 파일은 이 프로그램의 설정 백업이 아닌 것 같습니다. ([Server] 구역에 Port 가 없음)",
                    APP_TITLE, MB_ICONWARNING);
        return;
    }
    wasRun = Eng_IsRunning();
    _snwprintf(m, MAX_PATH + 512,
        L"선택한 파일로 설정을 복원합니다.\n%s\n\n"
        L"• 서버를 잠시 멈추고 설정을 교체한 뒤 %s\n"
        L"• 접속 중인 세션은 끊어집니다.\n"
        L"• 지금 설정은 FtpServer.ini.before_restore_날짜 로 자동 보관됩니다.\n\n계속할까요?",
        path, wasRun ? L"서버를 다시 시작합니다." : L"(지금 서버는 정지 상태라 시작하지 않습니다.)");
    if (MessageBoxW(hwnd, m, APP_TITLE, MB_YESNO | MB_ICONQUESTION) != IDYES) return;

    /* 1) 지금 설정 보관 */
    haveOld = (GetFileAttributesW(g_iniPath) != INVALID_FILE_ATTRIBUTES);
    if (haveOld) {
        GetLocalTime(&st);
        _snwprintf(keep, MAX_PATH + 64, L"%s.before_restore_%04d%02d%02d_%02d%02d%02d",
                   g_iniPath, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        keep[MAX_PATH + 63] = 0;
        if (!CopyFileW(g_iniPath, keep, FALSE)) {
            MessageBoxW(hwnd, L"현재 설정을 보관하지 못해 복원을 중단합니다.", APP_TITLE, MB_ICONERROR);
            return;
        }
    }
    /* 2) 서버 정지 → 3) 교체 */
    SetCursor(LoadCursorW(NULL, (LPCWSTR)IDC_WAIT));
    Eng_Stop();
    _snwprintf(tmp, MAX_PATH + 8, L"%s.tmp", g_iniPath);
    tmp[MAX_PATH + 7] = 0;
    if (!CopyFileW(path, tmp, FALSE) ||
        !MoveFileExW(tmp, g_iniPath, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD e = GetLastError();
        DeleteFileW(tmp);
        _snwprintf(m, MAX_PATH + 512, L"설정 파일을 교체하지 못했습니다. (오류 %u)\n이전 설정 그대로 서버를 다시 시작합니다.", e);
        MessageBoxW(hwnd, m, APP_TITLE, MB_ICONERROR);
        if (wasRun) Eng_Start();
        UpdateState();
        return;
    }
    /* 4) 새 설정 읽기 (이 창 + 서비스) */
    Config_Load();
    Config_ApplyRunAtLogon(g_cfg.runAtLogon);
    if (g_remote) Eng_Reload(TRUE);                      /* 서비스가 설정과 FTPS 인증서를 다시 읽음 */
    else if (g_cfg.tlsEnable) Tls_InitServer();
    LogMsg(LOG_SYS, 0, L"설정을 복원했습니다: %s", path);
    /* 5) 화면 갱신 → 6) 서버 재시작 */
    Main_RebuildUserTree(-2);
    if (wasRun && !Eng_Start())
        MessageBoxW(hwnd, L"설정은 복원했지만 서버를 시작하지 못했습니다.\n로그에서 원인을 확인하세요. (포트가 다른 프로그램과 겹치는지 등)",
                    APP_TITLE, MB_ICONERROR);
    UpdateState();
    UpdateStatusBar();
    MessageBoxW(hwnd, L"설정을 복원했습니다.", APP_TITLE, MB_ICONINFORMATION);
}

static void OnCommand(HWND hwnd, int id)
{
    int idx;
    switch (id) {
    case IDM_START:     Main_StartServer(); break;
    case IDM_STOP:      Main_StopServer(); break;
    case IDM_OPENROOT:  Main_OpenRoot(); break;
    case IDM_HIDE:      HideToTray(); break;
    case IDM_EXIT:      DoExit(); break;
    case IDM_TRAY_OPEN: ShowMain(); break;
    case IDM_VIEW_SESS: SelectNode(s_hSessions); break;
    case IDM_VIEW_LOG:  SelectNode(s_hLog); break;
    case IDM_VIEW_SETTINGS: SelectNode(s_hSettings); break;
    case IDM_NEWUSER:
        if (ConfirmLeavePage()) Users_New(hwnd, FALSE);
        break;
    case IDM_SETUP:
        if (ConfirmLeavePage()) Setup_Run(hwnd);
        break;
    case IDM_BACKUP:
        Main_BackupConfig(hwnd);
        break;
    case IDM_RESTORE:
        Main_RestoreConfig(hwnd);
        break;
    case IDM_UPDATE:
        Main_Update(hwnd);
        break;
    case IDM_ROLLBACK:
        Main_Rollback(hwnd);
        break;
    case IDM_NEWGROUP:
        if (ConfirmLeavePage()) Users_New(hwnd, TRUE);
        break;
    case IDM_COPYUSER:
        idx = Main_SelectedUser();
        if (idx < 0) MessageBoxW(hwnd, L"복사할 사용자나 그룹을 먼저 선택하세요.", APP_TITLE, MB_ICONINFORMATION);
        else if (ConfirmLeavePage()) Users_Copy(hwnd, idx);
        break;
    case IDM_DELUSER:
        idx = Main_SelectedUser();
        if (idx < 0) MessageBoxW(hwnd, L"삭제할 사용자나 그룹을 먼저 선택하세요.", APP_TITLE, MB_ICONINFORMATION);
        else Users_Delete(hwnd, idx);
        break;
    case IDM_ABOUT:
        MessageBoxW(hwnd,
            APP_TITLE L"  v" APP_VERSION L"\n\n"
            L"Win32 API / Winsock2 로만 작성한 개인용 FTP 서버\n"
            L"(UI 구성은 Serv-U 6.x 를 참고)\n\n"
            L"설정 파일: 실행 파일 폴더의 FtpServer.ini\n"
            L"로그: 실행 파일 폴더의 Logs\\",
            L"정보", MB_ICONINFORMATION);
        break;
    }
}

static void TreeContextMenu(HWND hwnd)
{
    POINT pt, cpt;
    TVHITTESTINFO ht;
    HMENU m;
    int   page = -1, cmd;
    TVITEMW it;

    GetCursorPos(&pt);
    cpt = pt;
    ScreenToClient(s_hTree, &cpt);
    ZeroMemory(&ht, sizeof(ht));
    ht.pt = cpt;
    TreeView_HitTest(s_hTree, &ht);
    if (ht.hItem) {
        if (TreeView_GetSelection(s_hTree) != ht.hItem) {
            TreeView_SelectItem(s_hTree, ht.hItem);
            if (TreeView_GetSelection(s_hTree) != ht.hItem) return;    /* 이동 취소됨 */
        }
        ZeroMemory(&it, sizeof(it));
        it.mask = TVIF_PARAM;
        it.hItem = ht.hItem;
        TreeView_GetItem(s_hTree, &it);
        page = NODE_PAGE(it.lParam);
    }
    m = CreatePopupMenu();
    if (page == PAGE_SERVER) {
        AppendMenuW(m, MF_STRING | (Eng_IsRunning() ? MF_GRAYED : 0), IDM_START, L"서버 시작");
        AppendMenuW(m, MF_STRING | (Eng_IsRunning() ? 0 : MF_GRAYED), IDM_STOP, L"서버 정지");
        AppendMenuW(m, MF_SEPARATOR, 0, NULL);
        AppendMenuW(m, MF_STRING, IDM_OPENROOT, L"FTP 루트 폴더 열기");
    } else if (page == PAGE_USERS || page == PAGE_USER) {
        BOOL grp = IS_GROUP_IDX(NODE_IDX(it.lParam));
        AppendMenuW(m, MF_STRING, grp ? IDM_NEWGROUP : IDM_NEWUSER, grp ? L"새 그룹..." : L"새 사용자...");
        if (page == PAGE_USER) {
            AppendMenuW(m, MF_STRING, IDM_COPYUSER, grp ? L"그룹 복사..." : L"사용자 복사...");
            AppendMenuW(m, MF_SEPARATOR, 0, NULL);
            AppendMenuW(m, MF_STRING, IDM_DELUSER, grp ? L"그룹 삭제" : L"사용자 삭제");
        }
    } else {
        DestroyMenu(m);
        return;
    }
    cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(m);
    if (cmd) OnCommand(hwnd, cmd);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == s_msgTaskbarCreated && s_msgTaskbarCreated) {
        Tray_Set(NIM_ADD, FALSE);
        return 0;
    }
    switch (msg) {
    case WM_CREATE:
        OnCreate(hwnd);
        return 0;

    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) { HideToTray(); return 0; }
        Layout();
        return 0;

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = Scale(640);
        mm->ptMinTrackSize.y = Scale(420);
        return 0;
    }

    /* 트리/페이지 사이 분할선 드래그 */
    case WM_SETCURSOR:
        if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
            POINT pt;
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            if (pt.x >= s_treeW && pt.x < s_treeW + Scale(5)) {
                SetCursor(LoadCursor(NULL, IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN:
        if (GET_X_LPARAM(lp) >= s_treeW && GET_X_LPARAM(lp) < s_treeW + Scale(5)) {
            s_dragging = TRUE;
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE:
        if (s_dragging) {
            s_treeW = GET_X_LPARAM(lp);
            Layout();
        }
        return 0;
    case WM_LBUTTONUP:
        if (s_dragging) { s_dragging = FALSE; ReleaseCapture(); }
        return 0;

    case WM_NOTIFY: {
        NMHDR *nh = (NMHDR *)lp;
        if (nh->idFrom == ID_TREE) {
            if (nh->code == TVN_SELCHANGINGW) {
                if (s_suppressSel) return FALSE;
                return ConfirmLeavePage() ? FALSE : TRUE;
            }
            if (nh->code == TVN_SELCHANGEDW) {
                NMTREEVIEWW *tv = (NMTREEVIEWW *)lp;
                if (!s_suppressSel && tv->itemNew.hItem) OnTreeSelChanged(tv->itemNew.lParam);
                return 0;
            }
            if (nh->code == NM_RCLICK) {
                TreeContextMenu(hwnd);
                return TRUE;
            }
        }
        break;
    }

    case WM_COMMAND:
        OnCommand(hwnd, LOWORD(wp));
        return 0;

    case WM_INITMENUPOPUP: {
        HMENU m = (HMENU)wp;
        BOOL run = Eng_IsRunning();
        EnableMenuItem(m, IDM_START, MF_BYCOMMAND | (run ? MF_GRAYED : MF_ENABLED));
        EnableMenuItem(m, IDM_STOP,  MF_BYCOMMAND | (run ? MF_ENABLED : MF_GRAYED));
        break;
    }

    case WM_TIMER:
        if (wp == TIMER_LOG) {                      /* 쌓인 로그를 묶어서 화면에 반영 (WM_TIMER 는 입력보다 후순위) */
            LOGENT ent[300];
            int n, dropped = 0, i;
            n = Log_UiPop(ent, 300, &dropped);
            if (n > 0 || dropped) LogPage_AppendMany(ent, n, dropped);
            for (i = 0; i < n; i++) free(ent[i].text);
            return 0;
        }
        if (wp == TIMER_UI) {
            static BOOL s_lastRun = 2;
            BOOL nowRun = Eng_IsRunning();
            if (nowRun != s_lastRun) { s_lastRun = nowRun; UpdateState(); }
            Speed_Tick();
            UpdateStatusBar();
            Tray_Set(NIM_MODIFY, FALSE);
            if (s_curPage == PAGE_SERVER)   ServerPage_Update();
            if (s_curPage == PAGE_SESSIONS) SessionsPage_Refresh();
        }
        return 0;

    case WM_APP_LOG: {
        WCHAR *line = (WCHAR *)lp;
        LogPage_Append((int)wp, line);
        free(line);
        return 0;
    }
    case WM_APP_STATE:
        UpdateState();
        return 0;

    case WM_APP_SHOW:
        ShowMain();
        return 0;

    case WM_APP_TRAY:
        if (lp == WM_LBUTTONDBLCLK) {
            ShowMain();
        } else if (lp == WM_RBUTTONUP) {
            POINT pt;
            HMENU root = LoadMenuW(g_hInst, MAKEINTRESOURCEW(IDR_TRAYMENU));
            HMENU m = GetSubMenu(root, 0);
            BOOL run = Eng_IsRunning();
            EnableMenuItem(m, IDM_START, MF_BYCOMMAND | (run ? MF_GRAYED : MF_ENABLED));
            EnableMenuItem(m, IDM_STOP,  MF_BYCOMMAND | (run ? MF_ENABLED : MF_GRAYED));
            SetMenuDefaultItem(m, IDM_TRAY_OPEN, FALSE);
            GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
            PostMessageW(hwnd, WM_NULL, 0, 0);
            DestroyMenu(root);
        }
        return 0;

    case WM_CLOSE:
        HideToTray();               /* X 버튼 = 트레이로 (종료는 메뉴에서) */
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp) {
            if (!g_remote) Server_Stop();       /* 서비스에 연결된 경우 서버는 서비스가 계속 실행 */
            Tray_Remove();
        }
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_UI);
        KillTimer(hwnd, TIMER_LOG);
        Tray_Remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ------------------------------------------------------------------ */
int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdLine, int nShow)
{
    HANDLE mtx;
    WNDCLASSEXW wc;
    INITCOMMONCONTROLSEX icc;
    MSG    msg;
    HWND   hwnd;
    RECT   wa;
    int    w, h;
    BOOL   startHidden;
    (void)hPrev;

    SetProcessDPIAware();

    /* Windows 서비스로 실행됨 / 관리자 권한 작업 (창 없이 처리) */
    if (wcsstr(cmdLine, L"/service")) return Svc_RunAsService();
    {
        int rc;
        if (Svc_HandleAdminArgs(cmdLine, &rc)) return rc;
    }

    mtx = CreateMutexW(NULL, TRUE, APP_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(APP_CLASS, NULL);
        if (other) PostMessageW(other, WM_APP_SHOW, 0, 0);
        return 0;
    }

    g_hInst = hInst;
    Util_Init();
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_TREEVIEW_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TAB_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);
    s_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    Config_Load();
    CreateFonts();
    startHidden = (wcsstr(cmdLine, L"/min") != NULL) || g_cfg.startMinimized;

    s_hIconRunBig = LoadIco(IDI_RUN, GetSystemMetrics(SM_CXICON));
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInst;
    wc.hIcon         = s_hIconRunBig;
    wc.hIconSm       = LoadIco(IDI_RUN, GetSystemMetrics(SM_CXSMICON));
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszMenuName  = MAKEINTRESOURCEW(IDR_MAINMENU);
    wc.lpszClassName = APP_CLASS;
    RegisterClassExW(&wc);

    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    w = min(Scale(920), wa.right - wa.left);
    h = min(Scale(640), wa.bottom - wa.top);
    hwnd = CreateWindowExW(0, APP_CLASS, APP_TITLE, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        wa.left + ((wa.right - wa.left) - w) / 2, wa.top + ((wa.bottom - wa.top) - h) / 2, w, h,
        NULL, NULL, hInst, NULL);
    if (!hwnd) return 1;

    LogMsg(LOG_SYS, 0, L"%s v%s 시작 (설정: %s)", APP_TITLE, APP_VERSION, g_iniPath);
    if (g_cfg.nUsers == 0 && !g_firstRun)
        LogMsg(LOG_SYS, 0, L"등록된 사용자가 없습니다. [사용자] 메뉴 → [새 사용자]로 추가하세요.");

    if (!startHidden) {
        ShowWindow(hwnd, nShow);
        UpdateWindow(hwnd);
    }
    if (g_firstRun) {                       /* 설정 파일이 없음: 처음 설정 창 */
        if (startHidden) ShowMain();
        Setup_EnsureGreeting();             /* Greeting.txt 가 없으면 예제로 생성 */
        if (!Setup_Run(hwnd)) {             /* 건너뛰기: 기본값으로 저장 */
            EnsureDir(g_cfg.rootDir);
            if (!g_cfg.signonFile[0]) WCPY(g_cfg.signonFile, L".\\Greeting.txt");
            Config_Save();
            LogMsg(LOG_SYS, 0, L"처음 설정을 건너뛰었습니다. [서버] 메뉴 → [예제 구성 만들기]로 언제든 다시 열 수 있습니다.");
        }
    }
    /* 서비스로 등록되어 있으면 서비스(엔진)에 연결, 아니면 이 창이 서버를 직접 실행 */
    if (Svc_IsInstalled()) {
        if (Eng_Sync()) {
            UpdateState();
        } else {
            LogMsg(LOG_ERR, 0, L"서비스와 연결하지 못해 이 창에서는 서버를 시작하지 않습니다. ([설정]에서 서비스 상태 확인)");
        }
    } else if (g_cfg.autoStart && !Eng_IsRunning()) {
        Main_StartServer();
    }

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        HWND page = Main_CurrentPageWnd();
        if (page && IsDialogMessageW(page, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    Eng_Shutdown();                          /* 서비스 연결 폴링 중지 */
    if (!g_remote) Server_Stop();            /* 서비스에 연결된 경우 서버는 그대로 둠 */
    CoUninitialize();
    if (mtx) { ReleaseMutex(mtx); CloseHandle(mtx); }
    return (int)msg.wParam;
}
