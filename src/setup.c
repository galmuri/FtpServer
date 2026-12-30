/*
 * setup.c - 처음 설정 (예제 구성 만들기)
 *
 * 설정 파일이 없을 때 처음 실행하면 자동으로 뜨고, [서버] 메뉴에서 언제든 다시 열 수 있음.
 *
 *   <루트>\
 *     admin\     관리자 전용
 *     public\   모두 읽기·올리기·폴더 만들기 (삭제는 관리자만)
 *     docs\ videos\ music\   모두 읽기 (쓰기는 관리자만)
 *     home\<이름>\         본인만 전체 권한 (첫 접속 때 자동 생성)
 *
 *   그룹 ADMIN : 기본 홈 = 루트, 루트 아래 전체 권한
 *   그룹 USER  : 기본 홈 = 루트, 위 규칙 (권한 없는 폴더는 목록에서 숨김)
 *   가상 경로  : 체크한 다른 디스크/폴더를 루트 아래 <이름> 으로 연결 (관리자 전체, USER 는 선택)
 */
#include "common.h"

BOOL g_firstRun;

static const WCHAR *s_folders[] = { L"admin", L"public", L"docs", L"videos", L"music", L"home" };
#define NFOLDERS (sizeof(s_folders) / sizeof(s_folders[0]))

typedef struct {
    WCHAR root[MAX_PATH];
    WCHAR aName[NAME_LEN], aPass[128];
    WCHAR uName[NAME_LEN], uPass[128];
    BOOL  greet;
    /* 가상 경로 후보 (창에서 체크한 것만 만듦) */
    int   nVp;
    WCHAR vpPhys[MAX_VPATHS][MAX_PATH];
    WCHAR vpName[MAX_VPATHS][NAME_LEN];
    BOOL  vpOn[MAX_VPATHS];
    int   vpUser;                       /* USER 그룹 권한: 0 숨김, 1 읽기, 2 읽기·올리기 */
} SETUPDATA;

/* Serv-U 형식 환영 메시지 예제 (UTF-8 BOM 으로 저장) */
static const WCHAR s_greeting[] =
    L"\r\n"
    L"\t%Name[%IP]님께서 입장하셨습니다.\r\n"
    L"\r\n"
    L"\t오늘은 %Date 이며, 현재 시간은 %Time 입니다.\r\n"
    L"\r\n"
    L"\t지난 24시간 동안 %U24h 분께서 방문하셨습니다.\r\n"
    L"\r\n"
    L"\t이 FTP 서버는 %ServerDays 일 %ServerHours 시간 %ServerMins 분 %ServerSecs 초 동안 가동 중입니다.\r\n"
    L"\r\n"
    L"\t--현재 서버 상태--\r\n"
    L"\r\n"
    L"\t전체 방문자 수     : %UAll 명\r\n"
    L"\t현재 접속자 수     : %UNow 명\r\n"
    L"\t다운로드된 용량    : %ServerKbDown Kb\r\n"
    L"\t업로드된 용량      : %ServerKbUp Kb\r\n"
    L"\t다운로드된 파일 수 : %ServerFilesDown 개\r\n"
    L"\t업로드된 파일 수   : %ServerFilesUp 개\r\n"
    L"\t평균 대역폭        : %ServerAvg Kb/sec\r\n"
    L"\t현재 대역폭        : %ServerKBps Kb/sec\r\n"
    L"\r\n"
    L"\t즐거운 하루 되세요.\r\n";

static const WCHAR s_plan[] =
    L"루트\\\r\n"
    L" ├ admin\\    관리자 전용\r\n"
    L" ├ public\\   모두 읽기·올리기 (삭제는 관리자)\r\n"
    L" ├ docs\\     문서 - 모두 읽기 (쓰기는 관리자)\r\n"
    L" ├ videos\\   영상 - 모두 읽기 (쓰기는 관리자)\r\n"
    L" ├ music\\    음악 - 모두 읽기 (쓰기는 관리자)\r\n"
    L" └ home\\\r\n"
    L"     └ 이름\\ 본인만 전체 권한 (첫 접속 때 생성)\r\n"
    L"\r\n"
    L"ADMIN 그룹 : 루트 아래 전체 권한\r\n"
    L"USER 그룹  : 위 권한, 권한 없는 폴더는 목록에서 숨김\r\n"
    L"가상 경로  : 아래에서 체크한 디스크 → 루트\\보일 이름";

/* ------------------------------------------------------------------ */
static BOOL WriteUtf8Bom(const WCHAR *path, const WCHAR *text)
{
    HANDLE h;
    DWORD  wr;
    int    n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char  *b;
    BOOL   ok;
    if (n <= 0) return FALSE;
    b = (char *)malloc(n + 3);
    if (!b) return FALSE;
    b[0] = (char)0xEF; b[1] = (char)0xBB; b[2] = (char)0xBF;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, b + 3, n, NULL, NULL);
    h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { free(b); return FALSE; }
    ok = WriteFile(h, b, (DWORD)(n - 1 + 3), &wr, NULL);
    CloseHandle(h);
    free(b);
    return ok;
}

static void Join(WCHAR *out, const WCHAR *a, const WCHAR *b);

/* 처음 실행: 실행 폴더에 Greeting.txt 가 없으면 예제로 만든다 (있으면 그대로 둠) */
BOOL Setup_EnsureGreeting(void)
{
    WCHAR path[MAX_PATH];
    Join(path, g_exeDir, L"Greeting.txt");
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return FALSE;
    if (!WriteUtf8Bom(path, s_greeting)) {
        LogMsg(LOG_ERR, 0, L"환영 메시지 파일 생성 실패: %s", path);
        return FALSE;
    }
    LogMsg(LOG_SYS, 0, L"환영 메시지 파일을 만들었습니다: %s", path);
    return TRUE;
}

static void Join(WCHAR *out, const WCHAR *a, const WCHAR *b)
{
    _snwprintf(out, MAX_PATH, L"%s%s%s", a, a[wcslen(a) - 1] == L'\\' ? L"" : L"\\", b);
    out[MAX_PATH - 1] = 0;
}

static void AddRule(USERACCT *u, const WCHAR *root, const WCHAR *sub, DWORD perm)
{
    if (u->nDir >= MAX_DIRS) return;
    if (sub) Join(u->dir[u->nDir].path, root, sub);
    else     WCPY(u->dir[u->nDir].path, root);
    u->dir[u->nDir].perm = perm;
    u->nDir++;
}

static BOOL BadName(const WCHAR *n)
{
    return !n[0] || wcspbrk(n, L" \t/\\:*?\"<>|%") != NULL;
}

/* 그룹을 이름으로 찾아 덮어쓰거나 추가 (잠금 상태에서 호출) */
static void PutGroup(const USERACCT *g)
{
    int i = Config_FindGroup(g->name);
    if (i >= 0) g_cfg.groups[i] = *g;
    else if (g_cfg.nGroups < MAX_GROUPS) g_cfg.groups[g_cfg.nGroups++] = *g;
}

/* ------------------------------------------------------------------ */
static BOOL Setup_Apply(HWND owner, const SETUPDATA *d)
{
    WCHAR    p[MAX_PATH], greet[MAX_PATH], msg[1024], vpMsg[160];
    USERACCT *a;
    size_t   i;
    int      nv = 0;
    const DWORD shareRW = P_FREAD | P_FWRITE | P_FAPPEND | P_DLIST | P_DCREATE | P_INHERIT;

    /* 1. 폴더 */
    if (!EnsureDir(d->root)) {
        MessageBoxW(owner, L"루트 폴더를 만들 수 없습니다.", APP_TITLE, MB_ICONERROR);
        return FALSE;
    }
    for (i = 0; i < NFOLDERS; i++) {
        Join(p, d->root, s_folders[i]);
        if (!EnsureDir(p)) {
            _snwprintf(msg, 1024, L"폴더를 만들 수 없습니다:\n%s", p);
            msg[1023] = 0;
            MessageBoxW(owner, msg, APP_TITLE, MB_ICONERROR);
            return FALSE;
        }
    }
    {                                                    /* 가상 경로의 실제 폴더도 없으면 만듦 (없으면 FTP 목록에 안 나옴) */
        int k;
        for (k = 0; k < d->nVp; k++)
            if (d->vpOn[k] && GetFileAttributesW(d->vpPhys[k]) == INVALID_FILE_ATTRIBUTES && !EnsureDir(d->vpPhys[k])) {
                _snwprintf(msg, 1024, L"가상 경로 폴더를 만들 수 없습니다 (드라이브를 확인하세요):\n%s\n\n이 항목은 건너뜁니다.", d->vpPhys[k]);
                msg[1023] = 0;
                MessageBoxW(owner, msg, APP_TITLE, MB_ICONWARNING);
            }
    }

    a = (USERACCT *)calloc(4, sizeof(USERACCT));
    if (!a) return FALSE;

    /* 2. 그룹 ADMIN : 루트 전체 권한 */
    WCPY(a[0].name, L"ADMIN");
    WCPY(a[0].home, d->root);
    AddRule(&a[0], d->root, NULL, P_FULL);

    /* 3. 그룹 USER : 루트는 목록만(상속 없음) → 권한 준 폴더만 보임 */
    WCPY(a[1].name, L"USER");
    WCPY(a[1].home, d->root);
    AddRule(&a[1], d->root, NULL, P_DLIST);
    AddRule(&a[1], d->root, L"public", shareRW);
    AddRule(&a[1], d->root, L"docs", P_READONLY);
    AddRule(&a[1], d->root, L"videos", P_READONLY);
    AddRule(&a[1], d->root, L"music", P_READONLY);
    AddRule(&a[1], d->root, L"home", P_DLIST);
    AddRule(&a[1], d->root, L"home\\" USER_VAR, P_FULL);
    if (d->vpUser > 0) {                             /* 가상 경로: 실제 경로에 규칙 */
        int k;
        for (k = 0; k < d->nVp; k++)
            if (d->vpOn[k]) AddRule(&a[1], d->vpPhys[k], NULL, d->vpUser == 1 ? P_READONLY : shareRW);
    }

    /* 4. 사용자 (홈은 비워서 그룹 기본 홈을 따름) */
    WCPY(a[2].name, d->aName);
    WCPY(a[2].group, L"ADMIN");
    Config_SetPassword(&a[2], d->aPass);
    if (d->uName[0]) {
        WCPY(a[3].name, d->uName);
        WCPY(a[3].group, L"USER");
        Config_SetPassword(&a[3], d->uPass);
    }

    Join(greet, g_exeDir, L"Greeting.txt");

    EnterCriticalSection(&g_cfgLock);
    PutGroup(&a[0]);
    PutGroup(&a[1]);
    if (g_cfg.nUsers < MAX_USERS) g_cfg.users[g_cfg.nUsers++] = a[2];
    if (d->uName[0] && g_cfg.nUsers < MAX_USERS) g_cfg.users[g_cfg.nUsers++] = a[3];
    Join(g_cfg.rootDir, d->root, L"home");
    g_cfg.tlsEnable  = TRUE;          /* FTPS 사용 가능 (필수 여부는 설정 화면 옵션, 기본 off) */
    if (d->greet) WCPY(g_cfg.signonFile, L".\\Greeting.txt");   /* 실행 폴더 기준 상대 경로 */
    {   /* 가상 경로: 루트 아래 <이름> (같은 위치·이름이 있으면 바꿈) */
        int k, j;
        for (k = 0; k < d->nVp; k++) {
            VPATHDEF v;
            if (!d->vpOn[k]) continue;
            WCPY(v.phys, d->vpPhys[k]);
            WCPY(v.map, d->root);
            WCPY(v.name, d->vpName[k]);
            for (j = 0; j < g_cfg.nVPaths; j++)
                if (_wcsicmp(g_cfg.vpaths[j].map, v.map) == 0 && _wcsicmp(g_cfg.vpaths[j].name, v.name) == 0) break;
            if (j < g_cfg.nVPaths) g_cfg.vpaths[j] = v;
            else if (g_cfg.nVPaths < MAX_VPATHS) g_cfg.vpaths[g_cfg.nVPaths++] = v;
            nv++;
        }
    }
    LeaveCriticalSection(&g_cfgLock);

    SecureZeroMemory(a, 4 * sizeof(USERACCT));
    free(a);

    if (d->greet && GetFileAttributesW(greet) == INVALID_FILE_ATTRIBUTES)
        WriteUtf8Bom(greet, s_greeting);
    Config_Save();

    LogMsg(LOG_SYS, 0, L"예제 구성을 만들었습니다: 루트 %s, 그룹 ADMIN·USER, 사용자 %s%s%s, 가상 경로 %d개",
           d->root, d->aName, d->uName[0] ? L", " : L"", d->uName, nv);
    vpMsg[0] = 0;
    if (nv) {
        _snwprintf(vpMsg, 160, L"가상 경로: %d개 (루트 아래, 일반 사용자는 %s)\n", nv,
                   d->vpUser == 0 ? L"안 보임" : d->vpUser == 1 ? L"읽기 전용" : L"읽기·올리기");
        vpMsg[159] = 0;
    }
    Main_RebuildUserTree(-3);

    _snwprintf(msg, 1024,
        L"예제 구성을 만들었습니다.\n\n"
        L"루트: %s\n"
        L"관리자: %s (그룹 ADMIN, 모든 폴더 전체 권한)\n"
        L"%s%s%s"
        L"%s%s\n"
        L"FileZilla 에서 이 PC 의 IP, 포트 21 로 접속해 보세요.\n"
        L"(암호화: FTPS 사용 가능 / 평문 접속도 허용 - [설정]에서 \"암호화 필수\"로 바꿀 수 있음)\n\n"
        L"권한은 트리의 [그룹] → ADMIN / USER → [디렉터리 접근] 에서 고칠 수 있습니다.",
        d->root, d->aName,
        d->uName[0] ? L"사용자: " : L"", d->uName, d->uName[0] ? L" (그룹 USER, 첫 접속 때 home\\이름 개인 폴더 생성)\n" : L"",
        d->greet ? L"환영 메시지: Greeting.txt (설정 화면에서 바꿀 수 있음)\n" : L"", vpMsg);
    msg[1023] = 0;
    MessageBoxW(owner, msg, APP_TITLE, MB_ICONINFORMATION);
    return TRUE;
}

/* ------------------------------------------------------------------ */
/* 가상 경로 후보 목록 (체크 상자) */
static void LvSelectRow(HWND lv, int r)
{
    ListView_SetItemState(lv, -1, 0, LVIS_SELECTED);
    ListView_SetItemState(lv, r, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(lv, r, FALSE);
}

static void Vp_SetRow(HWND lv, SETUPDATA *d, int r)
{
    WCHAR label[MAX_PATH + 48], vol[MAX_PATH];
    int   k = r;
    ListView_SetItemText(lv, r, 0, d->vpName[k]);
    WCPY(label, d->vpPhys[k]);
    if (wcslen(d->vpPhys[k]) == 3 && GetVolumeInformationW(d->vpPhys[k], vol, MAX_PATH, NULL, NULL, NULL, NULL, 0) && vol[0]) {
        _snwprintf(label, MAX_PATH + 48, L"%s  (%s)", d->vpPhys[k], vol);
        label[MAX_PATH + 47] = 0;
    }
    ListView_SetItemText(lv, r, 1, label);
    ListView_SetCheckState(lv, r, d->vpOn[k]);
    LvSelectRow(lv, r);
}

static void Vp_AddRow(HWND lv, SETUPDATA *d, int k)
{
    LVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_TEXT | LVIF_PARAM;
    it.iItem = ListView_GetItemCount(lv);
    it.pszText = d->vpName[k];
    it.lParam = k;
    Vp_SetRow(lv, d, ListView_InsertItem(lv, &it));
}

/* 고정 디스크를 후보로 (체크 안 된 상태) */
static void Vp_Detect(SETUPDATA *d)
{
    WCHAR drives[256], *p;
    d->nVp = 0;
    if (!GetLogicalDriveStringsW(255, drives)) return;
    for (p = drives; *p && d->nVp < MAX_VPATHS; p += wcslen(p) + 1) {
        if (GetDriveTypeW(p) != DRIVE_FIXED) continue;
        WCPY(d->vpPhys[d->nVp], p);                    /* "H:\" */
        _snwprintf(d->vpName[d->nVp], NAME_LEN, L"%c드라이브", towupper(p[0]));
        d->vpOn[d->nVp] = FALSE;
        d->nVp++;
    }
}

static BOOL Vp_BadName(const WCHAR *n)
{
    size_t i;
    if (!n[0] || wcspbrk(n, L"\\/:*?\"<>|") || wcscmp(n, L".") == 0 || wcscmp(n, L"..") == 0) return TRUE;
    for (i = 0; i < NFOLDERS; i++) if (_wcsicmp(n, s_folders[i]) == 0) return TRUE;    /* 예제 폴더와 겹침 */
    return FALSE;
}

/* ------------------------------------------------------------------ */
static INT_PTR CALLBACK SetupProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    SETUPDATA *d = (SETUPDATA *)GetWindowLongPtrW(h, DWLP_USER);
    switch (msg) {
    case WM_INITDIALOG:
        d = (SETUPDATA *)lp;
        SetWindowLongPtrW(h, DWLP_USER, (LONG_PTR)d);
        SendDlgItemMessageW(h, IDC_SU_PLAN, WM_SETFONT, (WPARAM)Main_GetMonoFont(), FALSE);
        SetDlgItemTextW(h, IDC_SU_PLAN, s_plan);
        SetDlgItemTextW(h, IDC_SU_ROOT, d->root);
        SetDlgItemTextW(h, IDC_SU_ANAME, L"admin");
        SetDlgItemTextW(h, IDC_SU_UNAME, L"user1");
        SendDlgItemMessageW(h, IDC_SU_ROOT, EM_LIMITTEXT, MAX_PATH - 20, 0);
        SendDlgItemMessageW(h, IDC_SU_ANAME, EM_LIMITTEXT, NAME_LEN - 1, 0);
        SendDlgItemMessageW(h, IDC_SU_UNAME, EM_LIMITTEXT, NAME_LEN - 1, 0);
        SendDlgItemMessageW(h, IDC_SU_APASS, EM_LIMITTEXT, 120, 0);
        SendDlgItemMessageW(h, IDC_SU_UPASS, EM_LIMITTEXT, 120, 0);
        CheckDlgButton(h, IDC_SU_GREET, BST_CHECKED);
        {
            HWND lv = GetDlgItem(h, IDC_SU_VPLIST), cb = GetDlgItem(h, IDC_SU_VPUSER);
            LVCOLUMNW c;
            RECT rc;
            int  k;
            ListView_SetExtendedListViewStyle(lv, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            SetWindowTheme(lv, L"Explorer", NULL);
            GetClientRect(lv, &rc);
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH;
            c.pszText = L"보일 이름";
            c.cx = (rc.right - rc.left) * 2 / 5;
            ListView_InsertColumn(lv, 0, &c);
            c.pszText = L"실제 경로";
            c.cx = (rc.right - rc.left) - c.cx - GetSystemMetrics(SM_CXVSCROLL);
            ListView_InsertColumn(lv, 1, &c);
            Vp_Detect(d);
            for (k = 0; k < d->nVp; k++) Vp_AddRow(lv, d, k);
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"안 보임 (관리자만)");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"읽기 전용");
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"읽기·올리기 (삭제는 관리자)");
            SendMessageW(cb, CB_SETCURSEL, 0, 0);
        }
        SetFocus(GetDlgItem(h, IDC_SU_APASS));
        return FALSE;

    case WM_NOTIFY: {
        NMHDR *nm = (NMHDR *)lp;
        if (nm->idFrom == IDC_SU_VPLIST && nm->code == NM_DBLCLK) {
            SendMessageW(h, WM_COMMAND, MAKEWPARAM(IDC_SU_VPRENAME, BN_CLICKED), 0);
            return TRUE;
        }
        break;
    }

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SU_BROWSE: {
            WCHAR p[MAX_PATH];
            GetDlgItemTextW(h, IDC_SU_ROOT, p, MAX_PATH);
            if (BrowseFolder(h, L"FTP 루트로 쓸 폴더를 선택하세요. (하위 폴더가 만들어집니다)", p))
                SetDlgItemTextW(h, IDC_SU_ROOT, p);
            return TRUE;
        }
        case IDC_SU_VPADD: {                     /* 보일 이름 + 실제 경로(찾아보기) */
            HWND  lv = GetDlgItem(h, IDC_SU_VPLIST);
            VPATHDEF v;
            int   k;
            if (d->nVp >= MAX_VPATHS) { MessageBoxW(h, L"더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return TRUE; }
            ZeroMemory(&v, sizeof(v));
            if (!Vp_EditDialog(h, &v, TRUE)) return TRUE;
            if (Vp_BadName(v.name)) {
                MessageBoxW(h, L"쓸 수 없는 이름입니다.\n(admin·public·docs·videos·music·home 은 예제 폴더와 겹칩니다)", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            for (k = 0; k < d->nVp; k++)
                if (_wcsicmp(d->vpPhys[k], v.phys) == 0) break;
            if (k == d->nVp) { k = d->nVp++; Vp_AddRow(lv, d, k); }   /* 빈 줄 추가 후 아래에서 채움 */
            WCPY(d->vpPhys[k], v.phys);
            WCPY(d->vpName[k], v.name);
            d->vpOn[k] = TRUE;
            Vp_SetRow(lv, d, k);
            return TRUE;
        }
        case IDC_SU_VPRENAME: {                  /* 선택한 항목 편집 */
            HWND  lv = GetDlgItem(h, IDC_SU_VPLIST);
            int   r = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
            VPATHDEF v;
            if (r < 0) { MessageBoxW(h, L"편집할 항목을 먼저 선택하세요.", APP_TITLE, MB_ICONINFORMATION); return TRUE; }
            ZeroMemory(&v, sizeof(v));
            WCPY(v.phys, d->vpPhys[r]);
            WCPY(v.name, d->vpName[r]);
            if (!Vp_EditDialog(h, &v, TRUE)) return TRUE;
            if (Vp_BadName(v.name)) {
                MessageBoxW(h, L"쓸 수 없는 이름입니다.\n(\\ / : * ? \" < > | 와 admin·public·docs·videos·music·home 은 사용 불가)",
                            APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            WCPY(d->vpPhys[r], v.phys);
            WCPY(d->vpName[r], v.name);
            d->vpOn[r] = TRUE;
            Vp_SetRow(lv, d, r);
            return TRUE;
        }
        case IDOK: {
            int  ia, iu, ig, k, j;
            WCHAR q[512];
            HWND lv = GetDlgItem(h, IDC_SU_VPLIST);
            for (k = 0; k < d->nVp; k++) d->vpOn[k] = ListView_GetCheckState(lv, k) ? TRUE : FALSE;
            d->vpUser = (int)SendDlgItemMessageW(h, IDC_SU_VPUSER, CB_GETCURSEL, 0, 0);
            if (d->vpUser < 0) d->vpUser = 0;
            for (k = 0; k < d->nVp; k++) {
                if (!d->vpOn[k]) continue;
                if (Vp_BadName(d->vpName[k])) {
                    _snwprintf(q, 512, L"가상 경로 이름 '%s' 은(는) 쓸 수 없습니다. [이름 바꾸기]로 고치세요.", d->vpName[k]);
                    q[511] = 0;
                    MessageBoxW(h, q, APP_TITLE, MB_ICONWARNING);
                    return TRUE;
                }
                for (j = 0; j < k; j++)
                    if (d->vpOn[j] && _wcsicmp(d->vpName[j], d->vpName[k]) == 0) {
                        _snwprintf(q, 512, L"가상 경로 이름 '%s' 이(가) 겹칩니다.", d->vpName[k]);
                        q[511] = 0;
                        MessageBoxW(h, q, APP_TITLE, MB_ICONWARNING);
                        return TRUE;
                    }
            }
            GetDlgItemTextW(h, IDC_SU_ROOT, d->root, MAX_PATH);
            NormalizeDirPath(d->root);
            GetDlgItemTextW(h, IDC_SU_ANAME, d->aName, NAME_LEN);
            GetDlgItemTextW(h, IDC_SU_UNAME, d->uName, NAME_LEN);
            GetDlgItemTextW(h, IDC_SU_APASS, d->aPass, 128);
            GetDlgItemTextW(h, IDC_SU_UPASS, d->uPass, 128);
            TrimW(d->aName);
            TrimW(d->uName);
            d->greet = IsDlgButtonChecked(h, IDC_SU_GREET) == BST_CHECKED;

            if (!d->root[0] || d->root[1] != L':') {
                MessageBoxW(h, L"루트 폴더를 전체 경로로 입력하세요. (예: D:\\FtpServer)", APP_TITLE, MB_ICONWARNING);
                SetFocus(GetDlgItem(h, IDC_SU_ROOT));
                return TRUE;
            }
            if (BadName(d->aName) || (d->uName[0] && BadName(d->uName))) {
                MessageBoxW(h, L"이름은 비울 수 없고, 공백이나 / \\ : * ? \" < > | % 문자는 쓸 수 없습니다.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            if (d->uName[0] && _wcsicmp(d->aName, d->uName) == 0) {
                MessageBoxW(h, L"관리자와 사용자 이름이 같습니다.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            if (!d->aPass[0] || (d->uName[0] && !d->uPass[0])) {
                MessageBoxW(h, L"비밀번호를 입력하세요.\n(비밀번호가 없으면 아무 값으로나 로그인되므로 예제에서는 필수입니다)",
                            APP_TITLE, MB_ICONWARNING);
                SetFocus(GetDlgItem(h, !d->aPass[0] ? IDC_SU_APASS : IDC_SU_UPASS));
                return TRUE;
            }
            EnterCriticalSection(&g_cfgLock);
            ia = Config_FindUser(d->aName);
            iu = d->uName[0] ? Config_FindUser(d->uName) : -1;
            ig = (Config_FindGroup(L"ADMIN") >= 0) || (Config_FindGroup(L"USER") >= 0);
            if (g_cfg.nUsers + 2 > MAX_USERS) ia = -2;
            LeaveCriticalSection(&g_cfgLock);
            if (ia == -2) { MessageBoxW(h, L"사용자를 더 추가할 수 없습니다.", APP_TITLE, MB_ICONWARNING); return TRUE; }
            if (ia >= 0 || iu >= 0) {
                MessageBoxW(h, L"같은 이름의 사용자가 이미 있습니다. 다른 이름을 쓰세요.", APP_TITLE, MB_ICONWARNING);
                return TRUE;
            }
            if (ig) {
                _snwprintf(q, 512, L"ADMIN / USER 그룹이 이미 있습니다.\n예제 규칙으로 덮어쓸까요?\n(그 그룹에 속한 다른 사용자에게도 적용됩니다)");
                if (MessageBoxW(h, q, APP_TITLE, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return TRUE;
            }
            if (Setup_Apply(h, d)) EndDialog(h, IDOK);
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

/* 처음 설정 창. 만들었으면 TRUE */
BOOL Setup_Run(HWND owner)
{
    SETUPDATA *d = (SETUPDATA *)calloc(1, sizeof(SETUPDATA));
    INT_PTR    r;
    if (!d) return FALSE;
    Join(d->root, g_exeDir, L"FtpServer");
    r = DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_SETUP), owner, SetupProc, (LPARAM)d);
    SecureZeroMemory(d, sizeof(*d));
    free(d);
    return r == IDOK;
}
