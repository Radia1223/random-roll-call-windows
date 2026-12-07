/* =====================================================================
   admin.cpp —— 登录 + 管理界面
     登录视图：账号 + 密码（回车即可提交）
     管理视图：加权 / 课表 / 老师账号 / 花名册 / 数据  五个页签
     老师只能进「加权」页、只能改自己科目；超级管理员全权。
   ===================================================================== */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "data.h"
#include "admin.h"

#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include <math.h>
#include <shellapi.h>

#define TT_PALETTE_MAX 16   /* 科目块按钮池上限 */

#define CLS_ADMIN L"ChouxuehaoAdmin"

enum {
    IDC_USER = 1001, IDC_PASS, IDC_LOGIN, IDC_CANCEL, IDC_LOGINMSG,
    IDC_WHO, IDC_SUBJECT, IDC_SAVEBTN, IDC_STATUS,
    IDC_TAB0 = 1020, IDC_TAB1, IDC_TAB2, IDC_TAB3, IDC_TAB4, IDC_TAB5,
    IDC_LV = 1040, IDC_WEDIT, IDC_WAPPLY, IDC_WRESET, IDC_WZERO, IDC_TIP0,
    IDC_SLOTS = 1050, IDC_TT, IDC_TTAPPLY, IDC_TIP1,
    IDC_SU = 1055, IDC_SP, IDC_TEACH, IDC_TAPPLY, IDC_TIP2,
    IDC_ROSTER = 1060, IDC_RIMPORT, IDC_RAPPLY, IDC_TIP3,
    IDC_INFO = 1070, IDC_SAVENOW, IDC_RELOAD, IDC_EXPORT, IDC_OPENDIR, IDC_TIP4,
    IDC_TTGRID = 1080, IDC_TTERASE, IDC_TTSEL, IDC_AUTORUN,
    IDC_SUBJ = 1090, IDC_SUBJAPPLY,
    IDC_PREFLV = 1100, IDC_PREFAPPLY, IDC_PREFTIP,
    IDC_PALETTE0 = 1200
};

#define PAGE_COUNT 6

/* ---------------- 状态 ---------------- */
static HWND   g_admin = NULL;
static HFONT  g_font = NULL, g_fontTitle = NULL;
/* g_sc 是所有尺寸和字体的唯一缩放来源，等于「系统 DPI 缩放 × 用户缩放」。
   g_dpi 在打开窗口时按 LOGPIXELSX 定一次；g_zoom 由 Ctrl+滚轮改，范围 0.7~2.0。 */
static float  g_sc = 1.0f;
static float  g_dpi = 1.0f;
static float  g_zoom = 1.0f;
static const float ZOOM_MIN = 0.70f, ZOOM_MAX = 2.00f;
/* 缩放重建的延迟合并：0 表示没有待办，否则是应该重建的时刻。
   不用 SetTimer —— WM_TIMER 走 IsDialogMessageW 会被搅，实测会晚一格生效；
   主循环本来就有 15ms 的帧回调，搭它的车最稳。 */
static DWORD g_zoomApplyAt = 0;
static void ApplyZoomNow(HWND w);
static int    g_curPage = 0;
static bool   g_super = false;
static std::wstring g_loginUser, g_loginName;
static std::vector<std::wstring> g_mySubjects;
static std::wstring g_editSubject;

static HWND hUser, hPass, hLoginBtn, hLoginMsg;
static HWND hWho, hSubject, hSaveBtn, hStatus;
static HWND hTab[PAGE_COUNT];
static HWND hLv, hWEdit, hWApply, hWReset, hWZero, hTip0;
static HWND hSlots, hTtApply, hTip1;
static HWND hSu, hSp, hTeach, hTApply, hTip2;
static HWND hSubj = NULL, hSubjApply = NULL;   /* 科目列表编辑框 + 应用按钮（页2） */
static HWND hRoster, hRImport, hRApply, hTip3;
static HWND hInfo, hSaveNow, hReload, hExport, hOpenDir, hTip4;

/* 课表网格 + 科目块 */
static HWND hTtGrid = NULL;                 /* ListView 网格（7 天 × 节次） */
static HWND hTtErase = NULL;                /* 「擦除」科目块 */
static HWND hTtSel = NULL;                  /* 「已选科目」提示 */
static std::vector<HWND> g_palette;         /* 动态生成的科目块按钮 */
static int    g_ttPeriods = 8;              /* 网格节次列数 */
static std::vector<int> g_ttPeriodOfRow;   /* 第 r 行对应的 period（按 slots 排序，横行=课次） */
static std::wstring g_ttSel;                /* 当前选中的科目（点格子时填入） */
static bool   g_ttErase = false;            /* 擦除模式 */
static HWND hAutoRun = NULL;                /* 开机自动启动勾选框 */

/* 控件组的显隐集合。容量留足（单个页面控件最多 20 个左右），
   溢出会静默丢弃句柄 → 那个控件就再也收不到 SW_HIDE 而永远显示，
   所以 BuildUI 每次必须先 reset 再 add。 */
struct CtlSet {
    HWND h[64];
    int  n;
    CtlSet() : n(0) {}
    void add(HWND w) { if (w && n < 64) h[n++] = w; }
    void show(bool s) { for (int i = 0; i < n; ++i) ShowWindow(h[i], s ? SW_SHOW : SW_HIDE); }
};
static CtlSet cLogin, cTop, cPage[PAGE_COUNT];

/* 偏好页：科目勾选 ListView（勾选=该科目自动收起为边缘把手） */
static HWND hPrefLv = NULL, hPrefApply = NULL, hPrefTip = NULL;

static inline int S(int v) { return (int)(v * g_sc + 0.5f); }

static std::wstring NowText()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t b[32];
    _snwprintf(b, 31, L"%02d:%02d:%02d", st.wHour, st.wMinute, st.wSecond);
    b[31] = 0;
    return b;
}

static std::wstring GetText(HWND h)
{
    int n = h ? GetWindowTextLengthW(h) : 0;
    if (n <= 0) return L"";
    std::vector<wchar_t> b(n + 1, 0);
    GetWindowTextW(h, &b[0], n + 1);
    return std::wstring(&b[0]);
}

static void SetText(HWND h, const std::wstring &s)
{
    if (h) SetWindowTextW(h, s.c_str());
}

static void Status(const std::wstring &s)
{
    SetText(hStatus, s);
}

/* ---------------- 建控件的小工具 ---------------- */
static HWND Mk(HWND p, const wchar_t *cls, const wchar_t *txt, DWORD style,
               int x, int y, int w, int h, int id, HFONT f)
{
    HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), p, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(NULL), NULL);
    if (c && f) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

static void LvSet(HWND lv, int item, int sub, const std::wstring &s)
{
    ListView_SetItemText(lv, item, sub, (LPWSTR)s.c_str());
}

/* ---------------- 建界面 ---------------- */
static void BuildUI(HWND w)
{
    /* 管理窗口可以反复打开（每次都是新窗口），但这几个集合是全局的：
       不清空的话旧窗口的句柄还占着 40 个容量，新控件 add 到一半被静默截断 ——
       排在后面的（比如课表页的「用法」提示框）就永远收不到 SW_HIDE，
       变成叠在其它页上的真控件“残影”。 */
    cLogin.n = 0;
    cTop.n   = 0;
    for (int i = 0; i < PAGE_COUNT; ++i) cPage[i].n = 0;
    g_palette.clear();

    /* ============ 登录视图 ============ */
    {
        HWND t = Mk(w, L"STATIC", L"抽学号浮窗 · 管理登录",
                    SS_CENTER | SS_CENTERIMAGE, 0, 150, 900, 42, 0, g_fontTitle);
        cLogin.add(t);
        cLogin.add(Mk(w, L"STATIC", L"账号", SS_RIGHT | SS_CENTERIMAGE,
                      260, 224, 80, 26, 0, g_font));
        hUser = Mk(w, L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                   352, 222, 250, 28, IDC_USER, g_font);
        cLogin.add(hUser);
        cLogin.add(Mk(w, L"STATIC", L"密码", SS_RIGHT | SS_CENTERIMAGE,
                      260, 266, 80, 26, 0, g_font));
        hPass = Mk(w, L"EDIT", L"", ES_PASSWORD | ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                   352, 264, 250, 28, IDC_PASS, g_font);
        cLogin.add(hPass);
        HWND b1 = Mk(w, L"BUTTON", L"登录", BS_DEFPUSHBUTTON | WS_TABSTOP,
                     352, 312, 120, 34, IDC_LOGIN, g_font);
        cLogin.add(b1);
        hLoginBtn = b1;
        cLogin.add(Mk(w, L"BUTTON", L"取消", BS_PUSHBUTTON | WS_TABSTOP,
                      482, 312, 120, 34, IDC_CANCEL, g_font));
        hLoginMsg = Mk(w, L"STATIC", L"", SS_CENTER | SS_CENTERIMAGE,
                       260, 366, 380, 26, IDC_LOGINMSG, g_font);
        cLogin.add(hLoginMsg);
        HWND tip = Mk(w, L"STATIC",
                      L"提示：平时抽学号不需要登录。登录后老师可以调整自己科目的加权。",
                      SS_CENTER | SS_CENTERIMAGE, 180, 404, 540, 26, 0, g_font);
        cLogin.add(tip);
    }

    /* ============ 管理视图 - 顶部条 ============ */
    {
        hWho = Mk(w, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, 16, 14, 430, 24, IDC_WHO, g_font);
        cTop.add(hWho);
        cTop.add(Mk(w, L"STATIC", L"编辑科目", SS_RIGHT | SS_CENTERIMAGE, 440, 14, 70, 24, 0, g_font));
        hSubject = Mk(w, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                      516, 12, 190, 200, IDC_SUBJECT, g_font);
        cTop.add(hSubject);
        hSaveBtn = Mk(w, L"BUTTON", L"保存到数据文件", BS_PUSHBUTTON | WS_TABSTOP,
                      716, 11, 168, 28, IDC_SAVEBTN, g_font);
        cTop.add(hSaveBtn);
        hStatus = Mk(w, L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, 16, 44, 868, 22, IDC_STATUS, g_font);
        cTop.add(hStatus);

        static const wchar_t *kTabName[PAGE_COUNT] =
            { L"加权", L"课表", L"老师账号", L"花名册", L"数据", L"偏好" };
        for (int i = 0; i < PAGE_COUNT; ++i) {
            hTab[i] = Mk(w, L"BUTTON", kTabName[i], BS_PUSHBUTTON | WS_TABSTOP,
                         16 + i * 140, 74, 132, 32, IDC_TAB0 + i, g_font);
            cTop.add(hTab[i]);
        }
    }

    /* ============ 页 0：加权 ============ */
    {
        hLv = Mk(w, L"SysListView32", L"",
                 LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,
                 16, 118, 596, 494, IDC_LV, g_font);
        cPage[0].add(hLv);
        (void)ListView_SetExtendedListViewStyle(hLv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        static const wchar_t *cols[4] = { L"学号", L"姓名", L"权重", L"抽中概率" };
        static const int      wid [4] = { 80, 130, 90, 120 };
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW c;
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            c.pszText = (LPWSTR)cols[i];
            c.cx = S(wid[i]);
            c.iSubItem = i;
            (void)ListView_InsertColumn(hLv, i, &c);
        }

        cPage[0].add(Mk(w, L"STATIC", L"选中学生后设权重", SS_LEFT | SS_CENTERIMAGE,
                        628, 120, 256, 22, 0, g_font));
        hWEdit = Mk(w, L"EDIT", L"1", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                    628, 146, 120, 28, IDC_WEDIT, g_font);
        cPage[0].add(hWEdit);
        hWApply = Mk(w, L"BUTTON", L"应用到选中", BS_PUSHBUTTON | WS_TABSTOP,
                     756, 146, 128, 28, IDC_WAPPLY, g_font);
        cPage[0].add(hWApply);
        hWReset = Mk(w, L"BUTTON", L"该科目全部重置为 1.0", BS_PUSHBUTTON | WS_TABSTOP,
                     628, 186, 256, 30, IDC_WRESET, g_font);
        cPage[0].add(hWReset);
        hWZero = Mk(w, L"BUTTON", L"选中学生设为 0（不抽他）", BS_PUSHBUTTON | WS_TABSTOP,
                    628, 224, 256, 30, IDC_WZERO, g_font);
        cPage[0].add(hWZero);
        hTip0 = Mk(w, L"STATIC",
                   L"权重说明\r\n"
                   L"1.0＝标准机会\r\n"
                   L"2.0＝本轮里更早轮到他\r\n"
                   L"0＝这节课不抽他\r\n"
                   L"\r\n"
                   L"公平袋模式：名单里每人进袋\r\n"
                   L"1 张，轮空一圈才会重抽，\r\n"
                   L"老抽到同几个人不可能发生。\r\n"
                   L"改完立刻生效并自动保存。",
                   SS_LEFT | WS_BORDER, 628, 264, 256, 230, IDC_TIP0, g_font);
        cPage[0].add(hTip0);
    }

    /* ============ 页 1：课表（网格 + 科目块） ============ */
    {
        cPage[1].add(Mk(w, L"STATIC", L"节次时间（每行：节次 开始 结束）", SS_LEFT | SS_CENTERIMAGE,
                        16, 118, 250, 22, 0, g_font));
        hSlots = Mk(w, L"EDIT", L"",
                    ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_BORDER | WS_TABSTOP,
                    16, 144, 250, 300, IDC_SLOTS, g_font);
        cPage[1].add(hSlots);
        hTtApply = Mk(w, L"BUTTON", L"应用课表（含节次时间）", BS_PUSHBUTTON | WS_TABSTOP,
                      16, 452, 250, 32, IDC_TTAPPLY, g_font);
        cPage[1].add(hTtApply);

        /* 网格：行=课次（横行第 x 课，行 0=早读），列=周一~周日（一竖列=一天课表） */
        cPage[1].add(Mk(w, L"STATIC", L"课表（点右侧科目块 → 再点格子填入；点「擦除」块可清格）",
                        SS_LEFT | SS_CENTERIMAGE, 280, 118, 470, 22, 0, g_font));
        hTtGrid = Mk(w, L"SysListView32", L"",
                     LVS_REPORT | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP,
                     280, 144, 470, 352, IDC_TTGRID, g_font);
        cPage[1].add(hTtGrid);
        (void)ListView_SetExtendedListViewStyle(hTtGrid,
                     LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        /* 右侧科目块侧栏 */
        cPage[1].add(Mk(w, L"STATIC", L"科目块", SS_LEFT | SS_CENTERIMAGE,
                        762, 118, 122, 22, 0, g_font));
        hTtSel = Mk(w, L"STATIC", L"未选科目", SS_LEFT | SS_CENTERIMAGE | WS_BORDER,
                    762, 146, 122, 26, IDC_TTSEL, g_font);
        cPage[1].add(hTtSel);
        hTtErase = Mk(w, L"BUTTON", L"擦除此格", BS_PUSHBUTTON | WS_TABSTOP,
                      762, 178, 122, 28, IDC_TTERASE, g_font);
        cPage[1].add(hTtErase);

        /* 科目块按钮池：固定数量，随页显隐，按科目数量显示对应个数 */
        for (int i = 0; i < TT_PALETTE_MAX; ++i) {
            HWND b = Mk(w, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP,
                        762, 212 + i * 28, 122, 26, IDC_PALETTE0 + i, g_font);
            g_palette.push_back(b);
            cPage[1].add(b);
            ShowWindow(b, SW_HIDE);
        }

        hTip1 = Mk(w, L"STATIC",
                   L"用法：\r\n"
                   L"1) 先在右边点一个「科目块」选中科目；\r\n"
                   L"2) 再到左边网格里点对应格子，该格就填上这节课；\r\n"
                   L"3) 点「擦除此格」再点格子可清空；\r\n"
                   L"4) 每次点格子都会立即保存。\r\n"
                   L"\r\n"
                   L"网格列 = 节次（与左边节次时间对应）；\r\n"
                   L"行 = 周一 ~ 周日。不同科目不同颜色区分。",
                   SS_LEFT, 16, 490, 250, 120, IDC_TIP1, g_font);
        cPage[1].add(hTip1);
    }

    /* ============ 页 2：老师账号 ============ */
    {
        cPage[2].add(Mk(w, L"STATIC", L"超级管理员账号", SS_LEFT | SS_CENTERIMAGE,
                        16, 118, 130, 22, 0, g_font));
        hSu = Mk(w, L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 16, 144, 150, 28, IDC_SU, g_font);
        cPage[2].add(hSu);
        cPage[2].add(Mk(w, L"STATIC", L"密码", SS_LEFT | SS_CENTERIMAGE,
                        182, 118, 60, 22, 0, g_font));
        hSp = Mk(w, L"EDIT", L"", ES_AUTOHSCROLL | WS_BORDER | WS_TABSTOP,
                 182, 144, 150, 28, IDC_SP, g_font);
        cPage[2].add(hSp);

        cPage[2].add(Mk(w, L"STATIC", L"老师账号（每行：账号 密码 姓名 科目1,科目2）",
                        SS_LEFT | SS_CENTERIMAGE, 16, 184, 700, 22, 0, g_font));
        hTeach = Mk(w, L"EDIT", L"",
                    ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_BORDER | WS_TABSTOP,
                    16, 210, 868, 220, IDC_TEACH, g_font);
        cPage[2].add(hTeach);

        /* 科目列表：改这里的科目 -> 课表「科目块」和浮窗「选择科目/当堂科目」菜单同步 */
        cPage[2].add(Mk(w, L"STATIC",
                        L"科目列表（每行一个；改完点「应用科目」，课表科目块与浮窗菜单会同步）",
                        SS_LEFT | SS_CENTERIMAGE, 16, 436, 700, 22, 0, g_font));
        hSubj = Mk(w, L"EDIT", L"",
                   ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_BORDER | WS_TABSTOP,
                   16, 458, 560, 62, IDC_SUBJ, g_font);
        cPage[2].add(hSubj);
        hSubjApply = Mk(w, L"BUTTON", L"应用科目", BS_PUSHBUTTON | WS_TABSTOP,
                        588, 458, 150, 32, IDC_SUBJAPPLY, g_font);
        cPage[2].add(hSubjApply);

        hTApply = Mk(w, L"BUTTON", L"应用账号", BS_PUSHBUTTON | WS_TABSTOP,
                     16, 534, 130, 32, IDC_TAPPLY, g_font);
        cPage[2].add(hTApply);
        hTip2 = Mk(w, L"STATIC",
                   L"每位老师一个账号，登录后只能改自己名下科目的权重。\r\n"
                   L"科目写多个就用逗号隔开，例如：yuwen 123456 王老师 语文,通用\r\n"
                   L"给老师写了新科目也会自动加进上面的科目列表；改密码在这里改。",
                   SS_LEFT, 160, 534, 724, 70, IDC_TIP2, g_font);
        cPage[2].add(hTip2);
    }

    /* ============ 页 3：花名册 ============ */
    {
        cPage[3].add(Mk(w, L"STATIC",
                        L"每行一个学生：学号 姓名（也可直接粘贴 Excel 的两列）。没登记姓名的只显示学号。",
                        SS_LEFT | SS_CENTERIMAGE, 16, 118, 868, 24, 0, g_font));
        hRoster = Mk(w, L"EDIT", L"",
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_BORDER | WS_TABSTOP,
                     16, 148, 868, 350, IDC_ROSTER, g_font);
        cPage[3].add(hRoster);
        hRImport = Mk(w, L"BUTTON", L"从文件导入…", BS_PUSHBUTTON | WS_TABSTOP,
                      16, 512, 140, 32, IDC_RIMPORT, g_font);
        cPage[3].add(hRImport);
        hRApply = Mk(w, L"BUTTON", L"应用花名册", BS_PUSHBUTTON | WS_TABSTOP,
                     166, 512, 140, 32, IDC_RAPPLY, g_font);
        cPage[3].add(hRApply);
        hTip3 = Mk(w, L"STATIC", L"", SS_LEFT, 320, 512, 564, 70, IDC_TIP3, g_font);
        cPage[3].add(hTip3);
    }

    /* ============ 页 4：数据 ============ */
    {
        hInfo = Mk(w, L"STATIC", L"", SS_LEFT | WS_BORDER, 16, 126, 868, 160, IDC_INFO, g_font);
        cPage[4].add(hInfo);
        hSaveNow = Mk(w, L"BUTTON", L"立即保存", BS_PUSHBUTTON | WS_TABSTOP,
                      16, 296, 140, 34, IDC_SAVENOW, g_font);
        cPage[4].add(hSaveNow);
        hReload = Mk(w, L"BUTTON", L"重新加载", BS_PUSHBUTTON | WS_TABSTOP,
                     166, 296, 140, 34, IDC_RELOAD, g_font);
        cPage[4].add(hReload);
        hExport = Mk(w, L"BUTTON", L"导出固化版 exe…", BS_PUSHBUTTON | WS_TABSTOP,
                     316, 296, 190, 34, IDC_EXPORT, g_font);
        cPage[4].add(hExport);
        hOpenDir = Mk(w, L"BUTTON", L"打开数据文件夹", BS_PUSHBUTTON | WS_TABSTOP,
                      516, 296, 170, 34, IDC_OPENDIR, g_font);
        cPage[4].add(hOpenDir);
        hAutoRun = Mk(w, L"BUTTON", L"开机自动启动", BS_AUTOCHECKBOX | WS_TABSTOP,
                      16, 524, 260, 28, IDC_AUTORUN, g_font);
        cPage[4].add(hAutoRun);
        hTip4 = Mk(w, L"STATIC",
                   L"关于「导出固化版」：\r\n"
                   L"会把当前所有数据打包进一个 exe 里，生成一个自带数据的单文件程序。\r\n"
                   L"把那个 exe 拷到别的电脑（或 U 盘）上，双击就能直接用，不需要再带数据文件。\r\n"
                   L"首次运行固化版时，它会自动在同目录展开出数据文件，之后照常读写。\r\n"
                   L"\r\n"
                   L"⚠ 学校电脑如果关机还原，请把 exe 放在还原范围之外的盘或 U 盘上，\r\n"
                   L"   否则还原会连 exe 和数据一起还原掉。",
                   SS_LEFT, 16, 344, 868, 170, IDC_TIP4, g_font);
        cPage[4].add(hTip4);
    }

    /* ============ 页 5：使用偏好（按科目收起浮窗） ============ */
    {
        hPrefLv = Mk(w, L"SysListView32", L"",
                     LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,
                     16, 126, 560, 420, IDC_PREFLV, g_font);
        cPage[5].add(hPrefLv);
        (void)ListView_SetExtendedListViewStyle(
            hPrefLv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER |
                     LVS_EX_CHECKBOXES);   /* 勾选 = 该科目自动收起 */
        /* 列在建控件时插一次即可：RebuildUI 会连控件一起销毁重建，
           新 hPrefLv 自然是空列；ShowPage 只负责删行、填行。
           （老版 MinGW 头文件没有 ListView_GetColumnCount，绕开它。） */
        {
            LVCOLUMNW col;
            ZeroMemory(&col, sizeof(col));
            col.mask = LVCF_TEXT | LVCF_WIDTH;
            col.pszText = (LPWSTR)L"科目";
            col.cx = S(520);
            ListView_InsertColumn(hPrefLv, 0, &col);
        }

        hPrefApply = Mk(w, L"BUTTON", L"应用偏好", BS_PUSHBUTTON | WS_TABSTOP,
                        592, 126, 160, 36, IDC_PREFAPPLY, g_font);
        cPage[5].add(hPrefApply);

        hPrefTip = Mk(w, L"STATIC",
                      L"使用偏好设置\r\n"
                      L"\r\n"
                      L"勾选某个科目 = 上这门课时浮窗自动收起为屏幕边缘的「>」小把手，\r\n"
                      L"不打扰课堂；点击「>」才展开完整悬浮球，进入下一节自动按此表重判。\r\n"
                      L"\r\n"
                      L"不勾选的科目正常显示完整浮窗。\r\n"
                      L"只有超级管理员能改；改完点「应用偏好」立即生效。",
                      SS_LEFT, 592, 176, 292, 300, IDC_PREFTIP, g_font);
        cPage[5].add(hPrefTip);
    }
}

/* ---------------- 视图切换 ---------------- */
static void RefreshWeightList();   /* 前置声明 */
static void BuildTimetableGrid();  /* 前置声明 */
static void RefreshPalette();      /* 前置声明 */
static void TtGrid_Click(int item, int sub);  /* 前置声明 */

static void ShowPage(int p)
{
    if (!g_super && p != 0) p = 0;
    g_curPage = p;

    /* 先隐藏全部旧页，再显示目标页；最后强制整窗（含子窗口）重画一遍。
       不这样做会有残影：窗口开了 WS_CLIPCHILDREN，隐藏控件失效的区域
       落在父窗口里会被“裁掉子窗口”跳过，而被盖住的兄弟控件（列表等）
       又不会被自动通知重画 —— 旧页的「用法」框/按钮就留在屏幕上，
       要点到列表某一行那块才恢复。 */
    for (int i = 0; i < PAGE_COUNT; ++i) if (i != p) cPage[i].show(false);
    cPage[p].show(true);
    if (g_admin)
        RedrawWindow(g_admin, NULL, NULL,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);

    static const wchar_t *kTabName[PAGE_COUNT] =
        { L"加权", L"课表", L"老师账号", L"花名册", L"数据", L"偏好" };
    for (int i = 0; i < PAGE_COUNT; ++i) {
        std::wstring t = (i == p) ? (std::wstring(L"● ") + kTabName[i])
                                  : (std::wstring(L"○ ") + kTabName[i]);
        SetText(hTab[i], t);
    }

    if (p == 0) RefreshWeightList();
    if (p == 1) {
        SetText(hSlots, Data_SectionBody(L"slots"));
        BuildTimetableGrid();
    }
    if (p == 2) {
        SetText(hSu, g_data.superUser);
        SetText(hSp, g_data.superPass);
        SetText(hTeach, Data_SectionBody(L"teachers"));
        if (hSubj) SetText(hSubj, Data_SectionBody(L"subjects"));
    }
    if (p == 3) {
        SetText(hRoster, Data_SectionBody(L"roster"));
        SetText(hTip3, L"花名册只影响显示：抽到 36 号会显示成「36 张三」。\r\n"
                       L"留空也能用，就是只显示学号。");
    }
    if (p == 4) {
        std::wstring src = g_dataFromFile ? L"数据文件（实时读写）" : L"exe 内嵌快照（首次展开后转为数据文件）";
        std::wstring info;
        info += L"数据文件：" + g_dataPath + L"\r\n";
        info += L"数据来源：" + src + L"\r\n";
        const std::vector<int> pool = Data_DrawPool();
        info += L"参与抽签的学号：" + IntToW((int)pool.size()) + L" 个（";
        if (!pool.empty())
            info += IntToW(pool.front()) + L"~" + IntToW(pool.back());
        info += L"）\r\n";
        info += L"科目：" + IntToW((int)g_data.subjects.size()) + L" 个    ";
        info += L"老师账号：" + IntToW((int)g_data.teachers.size()) + L" 个    ";
        info += L"花名册：" + IntToW((int)g_data.roster.size()) + L" 人\r\n";
        info += L"本机时间：" + NowText();
        SetText(hInfo, info);
        SendMessageW(hAutoRun, BM_SETCHECK,
                     Data_AutoStartIsOn() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (p == 5) {
        /* 偏好页：科目列表 + 勾选状态（勾选=该科目收起为边缘把手） */
        ListView_DeleteAllItems(hPrefLv);
        for (size_t i = 0; i < g_data.subjects.size(); ++i) {
            LVITEMW it;
            ZeroMemory(&it, sizeof(it));
            it.mask = LVIF_TEXT;
            it.iItem = (int)i;
            it.iSubItem = 0;
            it.pszText = (LPWSTR)g_data.subjects[i].c_str();
            int pos = ListView_InsertItem(hPrefLv, &it);
            if (pos >= 0)
                ListView_SetCheckState(hPrefLv, pos, SubjectIsHidden(g_data.subjects[i]) ? TRUE : FALSE);
        }
    }
}

static void EnterLoginView()
{
    SetText(hLoginMsg, L"");
    SetText(hUser, L"");
    SetText(hPass, L"");
    cLogin.show(true);
    cTop.show(false);
    for (int i = 0; i < PAGE_COUNT; ++i) cPage[i].show(false);
    /* 回到登录视图时也整窗重画一次，避免上一页控件（或登录前的内容）留下残影 */
    if (g_admin)
        RedrawWindow(g_admin, NULL, NULL,
                     RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
    SetFocus(hUser);
}

/* 重新填充「编辑科目」下拉：科目表变了就调它 */
static void RefreshSubjectCombo()
{
    if (!hSubject) return;
    SendMessageW(hSubject, CB_RESETCONTENT, 0, 0);
    if (g_super) {
        for (size_t i = 0; i < g_data.subjects.size(); ++i)
            SendMessageW(hSubject, CB_ADDSTRING, 0, (LPARAM)g_data.subjects[i].c_str());
    } else {
        for (size_t i = 0; i < g_mySubjects.size(); ++i)
            SendMessageW(hSubject, CB_ADDSTRING, 0, (LPARAM)g_mySubjects[i].c_str());
    }
    if (SendMessageW(hSubject, CB_GETCOUNT, 0, 0) > 0)
        SendMessageW(hSubject, CB_SETCURSEL, 0, 0);
}

static void EnterAdminView()
{
    cLogin.show(false);
    cTop.show(true);

    std::wstring who;
    if (g_super) who = L"当前登录：" + g_loginUser + L"（超级管理员，可修改全部数据）";
    else {
        who = L"当前登录：" + (g_loginName.empty() ? g_loginUser : g_loginName) + L"（";
        for (size_t i = 0; i < g_mySubjects.size(); ++i) {
            if (i) who += L"、";
            who += g_mySubjects[i];
        }
        who += L"）";
    }
    SetText(hWho, who);

    RefreshSubjectCombo();

    /* 老师只给「加权」页 */
    for (int i = 1; i < PAGE_COUNT; ++i) ShowWindow(hTab[i], g_super ? SW_SHOW : SW_HIDE);

    g_editSubject.clear();
    ShowPage(0);
    Status(L"登录成功 · " + NowText());
}

/* ---------------- 登录 ---------------- */
static void DoLogin()
{
    std::wstring u = TrimW(GetText(hUser));
    std::wstring p = GetText(hPass);

    if (u.empty()) { SetText(hLoginMsg, L"请输入账号"); SetFocus(hUser); return; }

    if (u == g_data.superUser) {
        if (p != g_data.superPass) { SetText(hLoginMsg, L"密码不对"); SetFocus(hPass); return; }
        g_super = true;
        g_loginUser = u;
        g_loginName = L"超级管理员";
        g_mySubjects.clear();
        EnterAdminView();
        return;
    }

    for (size_t i = 0; i < g_data.teachers.size(); ++i) {
        const Teacher &t = g_data.teachers[i];
        if (t.user == u) {
            if (t.pass != p) { SetText(hLoginMsg, L"密码不对"); SetFocus(hPass); return; }
            g_super = false;
            g_loginUser = u;
            g_loginName = t.name;
            g_mySubjects = t.subjects;
            if (g_mySubjects.empty()) {
                SetText(hLoginMsg, L"这个账号还没分配科目，请联系管理员");
                return;
            }
            EnterAdminView();
            return;
        }
    }
    SetText(hLoginMsg, L"没找到这个账号");
    SetFocus(hUser);
}

/* ---------------- 加权页 ---------------- */
static int LvSelSid()
{
    int sel = ListView_GetNextItem(hLv, -1, LVNI_SELECTED);
    if (sel < 0) return -1;
    LVITEMW it;
    ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_PARAM;
    it.iItem = sel;
    if (!ListView_GetItem(hLv, &it)) return -1;
    return (int)it.lParam;
}

static void RefreshWeightList()
{
    if (!hLv) return;

    /* 先把当前科目定下来（下拉框第一项兜底） */
    if (g_editSubject.empty() && SendMessageW(hSubject, CB_GETCOUNT, 0, 0) > 0) {
        int c = (int)SendMessageW(hSubject, CB_GETCURSEL, 0, 0);
        if (c < 0) { SendMessageW(hSubject, CB_SETCURSEL, 0, 0); c = 0; }
        wchar_t buf[128];
        buf[0] = 0;
        SendMessageW(hSubject, CB_GETLBTEXT, c, (LPARAM)buf);
        g_editSubject = buf;
    }
    if (g_editSubject.empty()) g_editSubject = L"通用";
    const std::wstring &sub = g_editSubject;

    SendMessageW(hLv, WM_SETREDRAW, FALSE, 0);
    (void)ListView_DeleteAllItems(hLv);

    const std::vector<int> pool = Data_DrawPool();   /* 花名册里有名字的才显示 */
    for (size_t i = 0; i < pool.size(); ++i) {
        int sid = pool[i];

        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)i;
        it.lParam = sid;
        std::wstring sidTxt = IntToW(sid);
        it.pszText = (LPWSTR)sidTxt.c_str();
        (void)ListView_InsertItem(hLv, &it);

        std::wstring nm = StudentName(sid);
        LvSet(hLv, (int)i, 1, nm.empty() ? L"—" : nm);
        LvSet(hLv, (int)i, 2, DoubleToW(SubjectWeight(sub, sid), 2));

        double pr = StudentProb(sub, sid);
        LvSet(hLv, (int)i, 3, DoubleToW(pr * 100.0, 2) + L"%");
    }
    SendMessageW(hLv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hLv, NULL, TRUE);
}

static void ApplyWeight(double v)
{
    int sid = LvSelSid();
    if (sid < 0 || g_editSubject.empty()) {
        Status(L"请先在左边选中一个学生，并确认上方科目");
        return;
    }
    if (v < 0) v = 0;
    if (v > 100) v = 100;

    if (v == 1.0) {
        std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.find(g_editSubject);
        if (it != g_data.weights.end()) it->second.erase(sid);
    } else {
        g_data.weights[g_editSubject][sid] = v;
    }
    g_dataDirty = true;
    RefreshWeightList();

    if (Data_Save()) Status(L"已保存 · " + g_editSubject + L" " + IntToW(sid) + L" 号 权重 " +
                            DoubleToW(v, 2) + L" · " + NowText());
    else             Status(L"保存失败，请检查数据文件是否可写");
}

/* ---------------- 各页应用 ---------------- */
static void ApplyTimetable()
{
    std::wstring slots = GetText(hSlots);
    if (!Data_UpdateSection(L"slots", slots)) {
        SetText(hTip1, L"节次时间解析失败，请检查格式（每行：节次 开始 结束，如 1 08:00 08:45）");
        return;
    }
    /* 网格里每次点格子都已直接写入 g_data.timetable 并保存，
       这里只负责把「节次时间」落盘，并按新的节次重建网格列。 */
    Data_Save();
    BuildTimetableGrid();
    SetText(hSlots, Data_SectionBody(L"slots"));
    SetText(hTip1, L"已应用并保存 · 共 " + IntToW((int)g_data.slots.size()) + L" 节 · " + NowText());
    Status(L"课表已更新 · " + NowText());
}

/* ---------------- 课表网格 + 科目块 ---------------- */
static COLORREF ColorForSubject(const std::wstring &s)
{
    /* 同一科目固定颜色：字符串哈希映射到一组柔和底色 */
    static const COLORREF kPal[] = {
        RGB(255,224,224), RGB(224,240,255), RGB(224,255,228), RGB(255,244,224),
        RGB(240,224,255), RGB(224,255,255), RGB(255,224,240), RGB(232,240,224),
        RGB(224,232,255), RGB(255,236,224), RGB(228,248,232), RGB(248,224,248)
    };
    if (s.empty()) return GetSysColor(COLOR_WINDOW);
    unsigned h = 2166136261u;
    for (size_t i = 0; i < s.size(); ++i) { h ^= (unsigned)s[i]; h *= 16777619u; }
    return kPal[h % (sizeof(kPal) / sizeof(kPal[0]))];
}

static void RefreshPalette()
{
    g_ttSel.clear();
    g_ttErase = false;
    SetText(hTtSel, L"未选科目");
    for (int i = 0; i < (int)g_palette.size(); ++i) {
        HWND b = g_palette[i];
        if (!b) continue;
        if (i < (int)g_data.subjects.size()) {
            SetText(b, g_data.subjects[i]);
            ShowWindow(b, SW_SHOW);
        } else {
            SetText(b, L"");
            ShowWindow(b, SW_HIDE);
        }
    }
}

/* 网格行标签：0=早读、10=晚自习（用户实际课表），其余「第N课」
   （浮窗那边用 PeriodLabel 的「第N节」口径）。要改哪个节是早读/晚自习，改这里即可。 */
static std::wstring TtRowLabel(int period)
{
    if (period == 0)  return L"早读";
    if (period == 10) return L"晚自习";
    return L"第" + IntToW(period) + L"课";
}

static void BuildTimetableGrid()
{
    if (!hTtGrid) return;

    /* 横行 = 课次（按 slots 排序后的 period，0 基：period 0 = 早读）；无 slots 则默认 0..7 */
    std::vector<TimeSlot> sl = g_data.slots;
    for (size_t i = 0; i + 1 < sl.size(); ++i)
        for (size_t j = 0; j + 1 < sl.size() - i; ++j)
            if (sl[j].period > sl[j+1].period) {
                TimeSlot t = sl[j]; sl[j] = sl[j+1]; sl[j+1] = t;
            }
    g_ttPeriodOfRow.clear();
    if (sl.empty()) { for (int p = 1; p <= 8; ++p) g_ttPeriodOfRow.push_back(p); }
    else for (size_t i = 0; i < sl.size(); ++i) g_ttPeriodOfRow.push_back(sl[i].period);
    g_ttPeriods = (int)g_ttPeriodOfRow.size();

    SendMessageW(hTtGrid, WM_SETREDRAW, FALSE, 0);
    (void)ListView_DeleteAllItems(hTtGrid);
    while (ListView_DeleteColumn(hTtGrid, 0)) {}

    /* 列：第 0 列=课次；第 1..7 列=周一..周日（一竖列即一天课表） */
    static const wchar_t *kWd[] = { L"周一", L"周二", L"周三", L"周四", L"周五", L"周六", L"周日" };
    int totalW = 470, hdrW = 64;
    int colW = (totalW - hdrW) / 7;
    LVCOLUMNW c; ZeroMemory(&c, sizeof(c));
    c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    c.cx = S(hdrW); c.pszText = (LPWSTR)L"课次";
    (void)ListView_InsertColumn(hTtGrid, 0, &c);
    for (int d = 0; d < 7; ++d) {
        c.cx = S(colW); c.pszText = (LPWSTR)kWd[d];
        (void)ListView_InsertColumn(hTtGrid, d + 1, &c);
    }

    /* 行：每行一节课（横行=第 x 课），行 0 固定为「早读」 */
    for (int r = 0; r < g_ttPeriods; ++r) {
        LVITEMW it; ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT; it.iItem = r;
        std::wstring label = TtRowLabel(g_ttPeriodOfRow[r]);
        it.pszText = (LPWSTR)label.c_str();
        (void)ListView_InsertItem(hTtGrid, &it);
        int period = g_ttPeriodOfRow[r];
        for (int d = 0; d < 7; ++d) {
            int wd = d + 1;
            std::map<int, std::map<int, std::wstring> >::iterator dt = g_data.timetable.find(wd);
            std::wstring s = (dt != g_data.timetable.end() && dt->second.count(period))
                             ? dt->second[period] : L"";
            LvSet(hTtGrid, r, d + 1, s.empty() ? L"—" : s);
        }
    }
    SendMessageW(hTtGrid, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hTtGrid, NULL, TRUE);
    RefreshPalette();
}

static void TtGrid_Click(int item, int sub)
{
    /* item = 横行（课次），sub = 竖列（星期：1=周一..7=周日） */
    if (item < 0 || item >= g_ttPeriods || sub < 1 || sub > 7) return;
    int period = g_ttPeriodOfRow[item];   /* 横行 = 课次 */
    int wd = sub;                          /* 竖列 = 星期 */
    if (wd < 1 || wd > 7) return;

    std::wstring set;
    if (g_ttErase) set = L"";
    else if (!g_ttSel.empty()) set = g_ttSel;
    else { Status(L"请先在右侧点一个科目块选择科目，再点格子"); return; }

    if (set.empty()) g_data.timetable[wd].erase(period);
    else g_data.timetable[wd][period] = set;
    g_dataDirty = true;
    LvSet(hTtGrid, item, sub, set.empty() ? L"—" : set);
    InvalidateRect(hTtGrid, NULL, TRUE);

    std::wstring rowLabel = TtRowLabel(g_ttPeriodOfRow[item]);
    if (Data_Save())
        Status(L"课表已更新 · " + (set.empty() ? L"清空该格" : set) + L" · 周" +
               (std::wstring(L"一二三四五六日").substr(wd - 1, 1)) + L" " + rowLabel);
    else
        Status(L"保存失败，请检查数据文件是否可写");
}

static void ApplyTeachers()
{
    std::wstring u = TrimW(GetText(hSu));
    std::wstring p = GetText(hSp);
    if (!u.empty()) g_data.superUser = u;
    if (!p.empty()) g_data.superPass = p;

    Data_UpdateSection(L"teachers", GetText(hTeach));
    Data_Save();
    /* 老师名下的科目会自动并入科目表 -> 科目块 / 菜单同步 */
    if (hSubj) SetText(hSubj, Data_SectionBody(L"subjects"));
    RefreshSubjectCombo();
    RefreshPalette();
    SetText(hTip2, L"已应用并保存 · 老师账号 " + IntToW((int)g_data.teachers.size()) +
                   L" 个 · 科目 " + IntToW((int)g_data.subjects.size()) + L" 个 · " + NowText());
    Status(L"账号已更新 · " + NowText());
}

/* 科目列表：写完点「应用科目」，课表科目块和浮窗菜单都会跟着变 */
static void ApplySubjects()
{
    if (!hSubj) return;
    Data_UpdateSection(L"subjects", GetText(hSubj));
    Data_Save();
    RefreshSubjectCombo();
    RefreshPalette();
    if (hTtGrid) BuildTimetableGrid();
    SetText(hTip2, L"已应用并保存 · 科目 " + IntToW((int)g_data.subjects.size()) +
                   L" 个 · " + NowText());
    Status(L"科目列表已更新 · 共 " + IntToW((int)g_data.subjects.size()) + L" 个 · " + NowText());
}

static void ApplyRoster()
{
    Data_UpdateSection(L"roster", GetText(hRoster));
    Data_Save();
    SetText(hTip3, L"已应用并保存 · 花名册 " + IntToW((int)g_data.roster.size()) + L" 人 · " + NowText());
    Status(L"花名册已更新 · " + NowText());
}

static void ImportRosterFile()
{
    wchar_t path[MAX_PATH * 2];
    path[0] = 0;
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_admin;
    ofn.lpstrFilter = L"文本 / CSV 文件\0*.txt;*.csv\0所有文件\0*.*\0\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = L"选择花名册文件";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    std::wstring txt;
    if (!Data_ReadTextFile(path, txt)) {
        SetText(hTip3, L"读不了这个文件");
        return;
    }
    /* 原样塞进编辑框，等管理员确认后点「应用花名册」 */
    SetText(hRoster, txt);
    SetText(hTip3, L"已载入文件内容，确认无误后点「应用花名册」。");
}

static void ExportEmbedded()
{
    wchar_t path[MAX_PATH * 2];
    wcsncpy(path, (ExeDir() + L"\\").c_str(), MAX_PATH * 2 - 1);
    path[MAX_PATH * 2 - 1] = 0;
    std::wstring def = L"抽学号浮窗-带数据.exe";
    size_t base = wcslen(path);
    if (base + def.size() < MAX_PATH * 2 - 1)
        wcsncpy(path + base, def.c_str(), def.size() + 1);

    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_admin;
    ofn.lpstrFilter = L"可执行文件\0*.exe\0所有文件\0*.*\0\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = L"导出固化版（自带数据的单文件 exe）";
    ofn.lpstrDefExt = L"exe";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;

    Data_Save();     /* 先把当前改动落到数据文件，再固化 */

    std::wstring err;
    if (Embed_ExportWithData(path, err))
        SetText(hTip4, L"导出成功：\r\n" + std::wstring(path) +
                       L"\r\n这个 exe 自带全部数据，拷到 U 盘就能用。");
    else
        SetText(hTip4, L"导出失败：" + err);
}

/* ---------------- 窗口过程 ---------------- */
static void OnCommand(HWND w, int id, int code)
{
    /* 科目块按钮（连续 id 区间）：点一下选中该科目 */
    if (id >= IDC_PALETTE0 && id < IDC_PALETTE0 + TT_PALETTE_MAX) {
        if (code == BN_CLICKED) {
            int i = id - IDC_PALETTE0;
            if (i < (int)g_data.subjects.size()) {
                g_ttSel = g_data.subjects[i];
                g_ttErase = false;
                for (int k = 0; k < (int)g_palette.size(); ++k) {
                    if (g_palette[k] && k < (int)g_data.subjects.size())
                        SetText(g_palette[k], g_data.subjects[k]);
                }
                SetText(g_palette[i], L"▸ " + g_ttSel);
                SetText(hTtSel, L"已选：" + g_ttSel + L"（点格子填入）");
                Status(L"已选科目：" + g_ttSel + L"，点网格格子填入");
            }
        }
        return;
    }

    switch (id) {
    case IDOK:                 /* IsDialogMessage 处理回车时走这个 id */
        /* 只有登录视图才把回车当「提交登录」；
           进了管理视图后回车不应该再动登录逻辑（否则会把焦点抢到隐藏的账号框上）。 */
        if (IsWindowVisible(hUser)) DoLogin();
        break;
    case IDCANCEL:             /* Esc */
        /* 登录视图里 Esc = 取消；管理视图里 Esc 不关窗，
           避免误按把还没点「应用」的课表/花名册/账号编辑丢掉（关窗请点右上角 ✕）。 */
        if (IsWindowVisible(hUser)) DestroyWindow(w);
        break;
    case IDC_LOGIN:
        if (code == BN_CLICKED) DoLogin();
        break;
    case IDC_CANCEL:
        if (code == BN_CLICKED) DestroyWindow(w);
        break;
    case IDC_TAB0: case IDC_TAB1: case IDC_TAB2: case IDC_TAB3: case IDC_TAB4:
    case IDC_TAB5:
        if (code == BN_CLICKED) ShowPage(id - IDC_TAB0);
        break;
    case IDC_PREFAPPLY:
        if (code == BN_CLICKED) {
            /* 读回每个科目的勾选状态，写入 [prefs] 段并落盘 */
            std::wstring body;
            for (size_t i = 0; i < g_data.subjects.size(); ++i) {
                LVITEMW it;
                ZeroMemory(&it, sizeof(it));
                it.mask = LVIF_TEXT;
                it.iItem = (int)i;
                it.iSubItem = 0;
                wchar_t buf[128];
                buf[0] = 0;
                it.pszText = buf;
                it.cchTextMax = 128;
                if (ListView_GetItem(hPrefLv, &it) && ListView_GetCheckState(hPrefLv, (int)i))
                    body += std::wstring(buf) + L"\n";
            }
            HiddenSubjectsApply(body);
            Status(L"使用偏好已保存 · " + NowText());
        }
        break;
    case IDC_SUBJECT:
        if (code == CBN_SELCHANGE) {
            wchar_t buf[128];
            int c = (int)SendMessageW(hSubject, CB_GETCURSEL, 0, 0);
            if (c >= 0) {
                SendMessageW(hSubject, CB_GETLBTEXT, c, (LPARAM)buf);
                g_editSubject = buf;
                RefreshWeightList();
            }
        }
        break;
    case IDC_WAPPLY:
        if (code == BN_CLICKED) ApplyWeight(_wtof(GetText(hWEdit).c_str()));
        break;
    case IDC_WZERO:
        if (code == BN_CLICKED) { SetText(hWEdit, L"0"); ApplyWeight(0); }
        break;
    case IDC_WRESET:
        if (code == BN_CLICKED) {
            if (g_editSubject.empty()) { Status(L"请先选科目"); break; }
            g_data.weights[g_editSubject].clear();
            g_dataDirty = true;
            RefreshWeightList();
            if (Data_Save()) Status(L"「" + g_editSubject + L"」已全部重置为 1.0 · " + NowText());
        }
        break;
    case IDC_TTAPPLY:  if (code == BN_CLICKED) ApplyTimetable(); break;
    case IDC_TAPPLY:   if (code == BN_CLICKED) ApplyTeachers();  break;
    case IDC_SUBJAPPLY: if (code == BN_CLICKED) ApplySubjects();  break;
    case IDC_RAPPLY:   if (code == BN_CLICKED) ApplyRoster();    break;
    case IDC_RIMPORT:  if (code == BN_CLICKED) ImportRosterFile(); break;
    case IDC_SAVEBTN:
        if (code == BN_CLICKED) {
            if (Data_Save()) Status(L"已保存 · " + NowText());
            else             Status(L"保存失败，数据文件可能不可写");
        }
        break;
    case IDC_SAVENOW:
        if (code == BN_CLICKED) {
            if (Data_Save()) { Status(L"已保存 · " + NowText()); ShowPage(4); }
        }
        break;
    case IDC_RELOAD:
        if (code == BN_CLICKED) {
            if (Data_Load()) {
                Data_Normalize();
                g_dataFromFile = true;
                ShowPage(g_curPage);
                Status(L"已从数据文件重新加载 · " + NowText());
            } else Status(L"重新加载失败");
        }
        break;
    case IDC_EXPORT:   if (code == BN_CLICKED) ExportEmbedded(); break;
    case IDC_OPENDIR:
        if (code == BN_CLICKED) {
            std::wstring p = g_dataPath;
            size_t s = p.find_last_of(L"\\/");
            if (s != std::wstring::npos) p = p.substr(0, s);
            ShellExecuteW(NULL, L"open", p.c_str(), NULL, NULL, SW_SHOWNORMAL);
        }
        break;
    case IDC_TTERASE:
        if (code == BN_CLICKED) {
            g_ttErase = true;
            g_ttSel.clear();
            for (int k = 0; k < (int)g_palette.size(); ++k)
                if (g_palette[k] && k < (int)g_data.subjects.size())
                    SetText(g_palette[k], g_data.subjects[k]);
            SetText(hTtSel, L"擦除模式（点格子清空）");
            Status(L"擦除模式：点格子即清空该格");
        }
        break;
    case IDC_AUTORUN:
        if (code == BN_CLICKED) {
            bool on = (SendMessageW(hAutoRun, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (Data_AutoStartSet(on))
                Status(on ? L"已设为开机自动启动" : L"已取消开机自动启动");
            else
                Status(L"设置开机启动失败（可能被安全软件拦截）");
        }
        break;
    }
}

static LRESULT CALLBACK AdminProc(HWND w, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE:
        BuildUI(w);
        EnterLoginView();
        return 0;

    case WM_COMMAND:
        OnCommand(w, LOWORD(wp), HIWORD(wp));
        return 0;

    case WM_NOTIFY: {
        LPNMHDR nh = (LPNMHDR)lp;
        if (nh && nh->idFrom == IDC_LV) {
            if (nh->code == NM_CLICK || nh->code == NM_DBLCLK) {
                int sid = LvSelSid();
                if (sid >= 0 && !g_editSubject.empty())
                    SetText(hWEdit, DoubleToW(SubjectWeight(g_editSubject, sid), 2));
            }
        } else if (nh && nh->idFrom == IDC_TTGRID) {
            if (nh->code == NM_CLICK || nh->code == NM_DBLCLK) {
                /* 注意：必须用 SubItemHitTest 才能拿到列号；
                   普通 ListView_HitTest 不会填 hi.iSubItem（恒为 0），
                   会导致点格子永远无效。坐标用通知自带的 ptAction
                   （控件客户区坐标），0/0 时退回 GetMessagePos。 */
                NMLISTVIEW *nv = (NMLISTVIEW *)lp;
                LVHITTESTINFO hi;
                ZeroMemory(&hi, sizeof(hi));
                POINT pt = nv ? nv->ptAction : POINT{0, 0};
                if (pt.x == 0 && pt.y == 0) {
                    DWORD pos = GetMessagePos();
                    pt.x = (short)LOWORD(pos); pt.y = (short)HIWORD(pos);
                    ScreenToClient(hTtGrid, &pt);
                }
                hi.pt = pt;
                int idx = (int)SendMessageW(hTtGrid, LVM_SUBITEMHITTEST, 0, (LPARAM)&hi);
                if (idx >= 0 && hi.iSubItem >= 1) TtGrid_Click(idx, hi.iSubItem);
            } else if (nh->code == NM_CUSTOMDRAW) {
                NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW*)lp;
                switch (cd->nmcd.dwDrawStage) {
                case CDDS_PREPAINT:
                    return CDRF_NOTIFYITEMDRAW;
                case CDDS_ITEMPREPAINT:
                    return CDRF_NOTIFYSUBITEMDRAW;
                case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
                    if (cd->iSubItem >= 1) {
                        wchar_t buf[64]; buf[0] = 0;
                        LVITEMW it; ZeroMemory(&it, sizeof(it));
                        it.mask = LVIF_TEXT;
                        it.iItem = (int)cd->nmcd.dwItemSpec;
                        it.iSubItem = cd->iSubItem;
                        it.pszText = buf; it.cchTextMax = 64;
                        (void)ListView_GetItem(hTtGrid, &it);
                        std::wstring s = buf;
                        if (!s.empty() && s != L"—") {
                            cd->clrTextBk = ColorForSubject(s);
                            cd->clrText   = RGB(20, 20, 20);
                        } else {
                            cd->clrTextBk = GetSysColor(COLOR_WINDOW);
                            cd->clrText   = GetSysColor(COLOR_WINDOWTEXT);
                        }
                    }
                    return CDRF_NEWFONT;
                }
                }
                return CDRF_DODEFAULT;
            }
        }
        break;
    }

    case WM_CLOSE:
        DestroyWindow(w);
        return 0;

    case WM_DESTROY:
        g_adminOpen = false;
        g_admin = NULL;
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}

/* ---------------- 界面缩放（Ctrl + 滚轮） ---------------- */

static const wchar_t *REG_KEY = L"Software\\Chouxuehao";

/* 按当前 g_sc 重建两个字体。g_sc = 系统 DPI 缩放 × 用户缩放，
   用户调字号和系统 DPI 因此走同一条路：S() 里的控件尺寸会自动跟着变。 */
static void MakeAdminFonts()
{
    int dpiY = (int)(96.0f * g_sc + 0.5f);
    /* 上一次可能回退到了 DEFAULT_GUI_FONT（系统共享对象），它不能 DeleteObject */
    HFONT stock = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (g_font && g_font != stock) DeleteObject(g_font);
    if (g_fontTitle && g_fontTitle != g_font && g_fontTitle != stock) DeleteObject(g_fontTitle);
    g_font = CreateFontW(-MulDiv(9, dpiY, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                         L"Microsoft YaHei UI");
    g_fontTitle = CreateFontW(-MulDiv(15, dpiY, 72), 0, 0, 0, FW_BOLD, 0, 0, 0,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                              L"Microsoft YaHei UI");
    if (!g_font)      g_font = stock;
    if (!g_fontTitle) g_fontTitle = g_font;
}

/* 缩放比例优先存数据文件（跟 exe 走，学校还原软件清不掉）；
   注册表 admin_zoom 只作旧值迁移的兜底。 */
static void LoadZoom()
{
    g_zoom = 1.0f;
    if (g_data.adminZoom >= 70 && g_data.adminZoom <= 200) {
        g_zoom = g_data.adminZoom / 100.0f;
        return;
    }
    /* 数据文件里还没写过：把注册表旧值迁移进来，只这一次 */
    HKEY k = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD v = 100, sz = sizeof(v), type = 0;
        if (RegQueryValueExW(k, L"admin_zoom", NULL, &type, (BYTE *)&v, &sz) == ERROR_SUCCESS &&
            type == REG_DWORD && v >= 70 && v <= 200) {
            g_zoom = (float)v / 100.0f;
            g_data.adminZoom = (int)v;
            Data_Save();
        }
        RegCloseKey(k);
    }
}

static void SaveZoom()
{
    int pct = (int)(g_zoom * 100.0f + 0.5f);
    g_data.adminZoom = pct;
    Data_Save();
    HKEY k = NULL;   /* 注册表也写一份：两处都在时以数据文件为准 */
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL, 0, KEY_WRITE,
                        NULL, &k, NULL) == ERROR_SUCCESS) {
        DWORD v = (DWORD)pct;
        RegSetValueExW(k, L"admin_zoom", 0, REG_DWORD, (const BYTE *)&v, sizeof(v));
        RegCloseKey(k);
    }
}

static BOOL CALLBACK CollectChildProc(HWND h, LPARAM p)
{
    ((std::vector<HWND> *)p)->push_back(h);
    return TRUE;
}

/* 整套 UI 重建（缩放后所有控件尺寸/字体都要换）。
   EnumChildWindows 是深度优先、父先子后，逐个 DestroyWindow 正好是安全顺序
   （先销毁父窗口时子窗口会跟着没，后面再对失效句柄调用只是返回 FALSE）。 */
static void RebuildUI(HWND w)
{
    /* 先把界面状态记下来，重建后要回到原位 */
    const bool logged = !g_loginUser.empty();
    const int  page   = g_curPage;
    const std::wstring subj = g_editSubject;

    std::vector<HWND> kids;
    EnumChildWindows(w, CollectChildProc, (LPARAM)&kids);
    for (size_t i = 0; i < kids.size(); ++i) DestroyWindow(kids[i]);

    MakeAdminFonts();
    BuildUI(w);

    if (logged) {
        EnterAdminView();               /* 会清空 g_editSubject 并跳到第 0 页 */
        g_editSubject = subj;
        if (!subj.empty() && hSubject) {
            int n = (int)SendMessageW(hSubject, CB_GETCOUNT, 0, 0);
            for (int i = 0; i < n; ++i) {
                wchar_t b[128];
                b[0] = 0;
                SendMessageW(hSubject, CB_GETLBTEXT, i, (LPARAM)b);
                if (subj == b) { SendMessageW(hSubject, CB_SETCURSEL, i, 0); break; }
            }
        }
        ShowPage(page);
        Status(L"界面缩放 " + IntToW((int)(g_zoom * 100.0f + 0.5f)) + L"%");
    } else {
        EnterLoginView();
    }
    RedrawWindow(w, NULL, NULL,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

/* 窗口外框跟着 S(900)xS(660) 走，并保证缩放后右下角不出屏 */
static void ResizeAdminWindow(HWND w)
{
    RECT r;
    r.left = 0; r.top = 0;
    r.right = S(900); r.bottom = S(660);
    DWORD st = (DWORD)GetWindowLongW(w, GWL_STYLE);
    DWORD ex = (DWORD)GetWindowLongW(w, GWL_EXSTYLE);
    AdjustWindowRectEx(&r, st, FALSE, ex);
    int ww = r.right - r.left, wh = r.bottom - r.top;

    RECT cur;
    GetWindowRect(w, &cur);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int x = cur.left, y = cur.top;
    if (x + ww > sw) x = sw - ww;
    if (y + wh > sh) y = sh - wh;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    SetWindowPos(w, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* 缩放重建用延迟合并：一次重建要销毁并重建 70 多个控件（含两个 ListView 的数据），
   实测 0.3~0.5s。如果每格滚轮都立刻重建，连续滚三格会卡成幻灯片。
   所以滚轮只改目标值，150ms 内没有新滚动才统一重建一次。 */
void Admin_Zoom(int delta)
{
    if (!g_admin || !IsWindow(g_admin) || delta == 0) return;

    /* 滚轮一格 120 = 10%；一次滚多格按倍数走 */
    int notches = delta / 120;
    if (notches == 0) notches = (delta > 0 ? 1 : -1);

    float nz = g_zoom + 0.10f * (float)notches;
    if (nz < ZOOM_MIN) nz = ZOOM_MIN;
    if (nz > ZOOM_MAX) nz = ZOOM_MAX;
    if (fabsf(nz - g_zoom) < 0.001f) return;   /* 已到上下限，不必重建 */

    g_zoom = nz;
    SaveZoom();                              /* 立刻落盘：马上关窗口也不会丢 */
    g_zoomApplyAt = GetTickCount() + 150;    /* 每次滚动都往后推，合并连续滚动 */
}

/* 主循环每帧调一次：到了约定时刻才真正重建 */
void Admin_Tick()
{
    if (!g_zoomApplyAt) return;
    if (!g_admin || !IsWindow(g_admin)) { g_zoomApplyAt = 0; return; }
    if ((int)(GetTickCount() - g_zoomApplyAt) < 0) return;   /* 无符号相减 + 转 int，能扛回绕 */
    g_zoomApplyAt = 0;
    ApplyZoomNow(g_admin);
}

/* 由主循环帧回调触发：真正应用缩放。
   V3.1.0 优化：重建 70+ 控件时若每建一个就绘制一次，会出现登录标题被放大、
   顶部残留「编辑科目」下拉框的中间态（录屏里缩放过程能看到）。
   做法：整段重建期间用 WM_SETREDRAW 冻结父窗口绘制，全部建好、显隐设好、
   外框尺寸调好后再一次性放开并整窗重画 —— 用户只会看到缩放前/缩放后两帧。 */
static void ApplyZoomNow(HWND w)
{
    g_sc = g_dpi * g_zoom;
    SendMessageW(w, WM_SETREDRAW, FALSE, 0);
    RebuildUI(w);
    ResizeAdminWindow(w);
    SendMessageW(w, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(w, NULL, NULL,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_FRAME);
}

/* ---------------- 对外接口 ---------------- */
bool Admin_IsOpen() { return g_admin != NULL && IsWindow(g_admin); }
HWND Admin_Hwnd()   { return g_admin; }

void Admin_Open(HWND owner)
{
    if (g_admin && IsWindow(g_admin)) {
        SetForegroundWindow(g_admin);
        return;
    }

    /* 公共控件（ListView 所在库） */
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    /* 字体与缩放：g_sc = 系统 DPI × 用户缩放（Ctrl+滚轮，记在注册表里） */
    {
        HDC dc = GetDC(NULL);
        g_dpi = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f;
        ReleaseDC(NULL, dc);
        if (g_dpi <= 0.0f) g_dpi = 1.0f;
        LoadZoom();
        g_sc = g_dpi * g_zoom;
        MakeAdminFonts();
    }

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = AdminProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = CLS_ADMIN;
    wc.hIcon = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    DWORD exStyle = WS_EX_CONTROLPARENT | WS_EX_TOPMOST;
    RECT r;
    r.left = 0; r.top = 0;
    r.right = S(900); r.bottom = S(660);
    AdjustWindowRectEx(&r, style, FALSE, exStyle);
    int w = r.right - r.left, h = r.bottom - r.top;

    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int x = (sw - w) / 2, y = (sh - h) / 2;
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    g_admin = CreateWindowExW(exStyle, CLS_ADMIN, L"抽学号浮窗 · 管理",
                              style, x, y, w, h, owner, NULL,
                              GetModuleHandleW(NULL), NULL);
    if (!g_admin) return;

    g_adminOpen = true;
    ShowWindow(g_admin, SW_SHOW);
    SetForegroundWindow(g_admin);
}
