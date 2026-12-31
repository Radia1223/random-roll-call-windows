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
#include <algorithm>
#include <utility>

#define TT_PALETTE_MAX 32   /* 科目块按钮池上限（双列排布，最多支持 32 个科目） */

#define CLS_ADMIN L"ChouxuehaoAdmin"

enum {
    IDC_USER = 1001, IDC_PASS, IDC_LOGIN, IDC_CANCEL, IDC_LOGINMSG,
    IDC_WHO, IDC_SUBJECT, IDC_SAVEBTN, IDC_STATUS,
    IDC_TAB0 = 1020, IDC_TAB1, IDC_TAB2, IDC_TAB3, IDC_TAB4, IDC_TAB5,
    IDC_LV = 1040, IDC_WEDIT, IDC_WAPPLY, IDC_WRESET, IDC_WZERO, IDC_TIP0, IDC_LRESETDRAW,
    IDC_SLOTS = 1050, IDC_TT, IDC_TTAPPLY, IDC_TIP1,
    IDC_SU = 1055, IDC_SP, IDC_TEACH, IDC_TAPPLY, IDC_TIP2,
    IDC_ROSTER = 1060, IDC_RIMPORT, IDC_RAPPLY, IDC_TIP3,
    IDC_INFO = 1070, IDC_SAVENOW, IDC_RELOAD, IDC_EXPORT, IDC_OPENDIR, IDC_TIP4, IDC_EXPORTLOCKED,
    IDC_TTGRID = 1080, IDC_TTERASE, IDC_TTSEL, IDC_AUTORUN,
    IDC_SUBJ = 1090, IDC_SUBJAPPLY,
    IDC_PREFLV = 1100, IDC_PREFAPPLY, IDC_PREFTIP,
    IDC_PALETTE0 = 1200
};

#define PAGE_COUNT 6

/* ---------------- 状态 ---------------- */
static HWND   g_admin = NULL;
static HFONT  g_font = NULL, g_fontTitle = NULL;
/* 控件与字体共用 g_sc；系统 DPI × 用户缩放还要受当前显示器工作区限制。 */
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
static bool   g_authenticated = false, g_super = false, g_lotteryAdmin = false;
static std::wstring g_loginUser, g_loginName;
static std::vector<std::wstring> g_mySubjects;
static std::wstring g_editSubject;

static HWND hUser, hPass, hLoginBtn, hLoginMsg;
static HWND hWho, hSubject, hSaveBtn, hStatus;
static HWND hTab[PAGE_COUNT];
static HWND hLv, hWEdit, hWApply, hWReset, hWZero, hTip0, hLResetDraw = NULL;
static HWND hSlots, hTtApply, hTip1;
static HWND hSu, hSp, hTeach, hTApply, hTip2;
static HWND hSubj = NULL, hSubjApply = NULL;   /* 科目列表编辑框 + 应用按钮（页2） */
static HWND hRoster, hRImport, hRApply, hTip3;
static HWND hInfo, hSaveNow, hReload, hExport, hExportLocked = NULL, hOpenDir, hTip4;

/* 课表网格 + 科目块 */
static HWND hTtGrid = NULL;                 /* ListView 网格（7 天 × 节次） */
static HWND hTtErase = NULL;                /* 「擦除」科目块 */
static HWND hTtSel = NULL;                  /* 「已选科目」提示 */
static std::vector<HWND> g_palette;         /* 动态生成的科目块按钮 */
static int    g_ttPeriods = 0;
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

struct LayoutItem {
    HWND handle;
    int x, y, width, height;
    bool title;
};
static std::vector<LayoutItem> g_layout;
static std::map<HWND, std::wstring> g_fieldBase;
static std::vector<std::wstring> g_prefRows;
static const int WEIGHT_WIDTHS[] = { 80, 130, 90, 120 };

static void ClearSession()
{
    g_authenticated = g_super = g_lotteryAdmin = false;
    g_loginUser.clear();
    g_loginName.clear();
    g_mySubjects.clear();
    g_editSubject.clear();
    g_ttSel.clear();
    g_ttErase = false;
    g_ttPeriods = 0;
    g_ttPeriodOfRow.clear();
    g_fieldBase.clear();
    g_prefRows.clear();
    g_curPage = 0;
}

static void ReleaseFonts(HFONT normal, HFONT title)
{
    HFONT stock = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (title && title != normal && title != stock) DeleteObject(title);
    if (normal && normal != stock) DeleteObject(normal);
}
static std::wstring NowText()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    return ClockText(st.wHour, st.wMinute, st.wSecond);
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

static void Feedback(const std::wstring &message, HWND tip = NULL)
{
    Status(message);
    if (tip) SetText(tip, message);
}

static bool SaveChanges(const std::wstring &success, HWND tip = NULL)
{
    if (!Data_Save()) {
        std::wstring msg = L"未保存：写入数据文件失败。";
        if (!g_lastDataError.empty()) msg += L"原因：" + g_lastDataError;
        else msg += L"修改仍在内存中，请检查文件是否可写，再重试保存。";
        Feedback(msg, tip);
        return false;
    }
    Feedback(success + L" · " + NowText(), tip);
    return true;
}

static bool PutField(HWND edit, const std::wstring &value, bool draft = false)
{
    if (!edit) return false;
    std::wstring lines;
    const bool multiline = (GetWindowLongW(edit, GWL_STYLE) & ES_MULTILINE) != 0;
    if (multiline) {
        lines.reserve(value.size());
        for (size_t pos = 0; pos < value.size(); ++pos) {
            if (value[pos] == L'\r' || value[pos] == L'\n') {
                if (value[pos] == L'\r' && pos + 1 < value.size() && value[pos + 1] == L'\n') ++pos;
                lines += L"\r\n";
            } else lines += value[pos];
        }
    }
    if (!SetWindowTextW(edit, multiline ? lines.c_str() : value.c_str())) return false;
    if (!draft) g_fieldBase[edit] = GetText(edit);
    return true;
}

static bool FieldChanged(HWND edit)
{
    const auto base = g_fieldBase.find(edit);
    return base != g_fieldBase.end() && GetText(edit) != base->second;
}
/* ---------------- 建控件的小工具 ---------------- */
static HWND Mk(HWND p, const wchar_t *cls, const wchar_t *txt, DWORD style,
               int x, int y, int w, int h, int id, HFONT f)
{
    HWND c = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                             S(x), S(y), S(w), S(h), p, (HMENU)(INT_PTR)id,
                             GetModuleHandleW(NULL), NULL);
    if (c) {
        g_layout.push_back(LayoutItem{c, x, y, w, h, f == g_fontTitle && f != g_font});
        if (f) SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
        if (lstrcmpW(cls, L"EDIT") == 0 && (style & ES_MULTILINE))
            SendMessageW(c, EM_SETLIMITTEXT, 0, 0);
    }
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
    g_layout.clear();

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
                      L"提示：平时抽学号不需要登录。老师/管理员管理课堂加权，lottery 账号独立管理抽奖加权。",
                      SS_CENTER | SS_CENTERIMAGE, 130, 404, 640, 26, 0, g_font);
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
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW c;
            ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            c.pszText = (LPWSTR)cols[i];
            c.cx = S(WEIGHT_WIDTHS[i]);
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
        hWZero = Mk(w, L"BUTTON", L"选中学生重置为 1.0", BS_PUSHBUTTON | WS_TABSTOP,
                    628, 224, 256, 30, IDC_WZERO, g_font);
        cPage[0].add(hWZero);
        hLResetDraw = Mk(w, L"BUTTON", L"重置本轮抽奖已抽记录", BS_PUSHBUTTON | WS_TABSTOP,
                         628, 262, 256, 30, IDC_LRESETDRAW, g_font);
        cPage[0].add(hLResetDraw);
        ShowWindow(hLResetDraw, SW_HIDE);
        hTip0 = Mk(w, L"STATIC",
                   L"权重说明（不得低于 1.0）\r\n"
                   L"1.0＝标准均等机会（最低值）\r\n"
                   L"2.0＝本轮里抽中概率翻倍\r\n"
                   L"范围：1.0 ～ 100.0\r\n"
                   L"\r\n"
                   L"公平袋模式：名单里每人进袋\r\n"
                   L"1 张，轮空一圈才会重抽，\r\n"
                   L"老抽到同几个人不可能发生。\r\n"
                   L"改完立刻生效并自动保存。",
                   SS_LEFT | WS_BORDER, 628, 302, 256, 230, IDC_TIP0, g_font);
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

        /* 右侧科目块侧栏（双列布局，最多支持 32 个科目） */
        cPage[1].add(Mk(w, L"STATIC", L"科目块", SS_LEFT | SS_CENTERIMAGE,
                        758, 118, 134, 22, 0, g_font));
        hTtSel = Mk(w, L"STATIC", L"未选科目", SS_LEFT | SS_CENTERIMAGE | WS_BORDER,
                    758, 146, 134, 26, IDC_TTSEL, g_font);
        cPage[1].add(hTtSel);
        hTtErase = Mk(w, L"BUTTON", L"擦除此格", BS_PUSHBUTTON | WS_TABSTOP,
                      758, 178, 134, 28, IDC_TTERASE, g_font);
        cPage[1].add(hTtErase);

        /* 科目块按钮池：16 行 × 2 列 = 32 个，随页显隐 */
        for (int i = 0; i < TT_PALETTE_MAX; ++i) {
            int col = i % 2;
            int row = i / 2;
            HWND b = Mk(w, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP,
                        758 + col * 69, 212 + row * 26, 65, 24, IDC_PALETTE0 + i, g_font);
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
                   L"横行对应实际节次，列为周一至周日。\r\n"
                   L"没有节次时，请先填写并应用左侧时间表。",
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
                   L"账号、密码不可包含空白字符；给老师分配的新科目会并入科目列表。",
                   SS_LEFT, 160, 534, 724, 70, IDC_TIP2, g_font);
        cPage[2].add(hTip2);
    }

    /* ============ 页 3：花名册 ============ */
    {
        cPage[3].add(Mk(w, L"STATIC",
                        L"花名册决定抽签范围：只抽已填写姓名的学号；没有任何姓名时才使用 [students] 名单。",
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
                      16, 296, 116, 34, IDC_SAVENOW, g_font);
        cPage[4].add(hSaveNow);
        hReload = Mk(w, L"BUTTON", L"重新加载", BS_PUSHBUTTON | WS_TABSTOP,
                     142, 296, 116, 34, IDC_RELOAD, g_font);
        cPage[4].add(hReload);
        hOpenDir = Mk(w, L"BUTTON", L"打开所在文件夹", BS_PUSHBUTTON | WS_TABSTOP,
                      268, 296, 150, 34, IDC_OPENDIR, g_font);
        cPage[4].add(hOpenDir);
        hExport = Mk(w, L"BUTTON", L"导出固化版 exe…", BS_PUSHBUTTON | WS_TABSTOP,
                     428, 296, 210, 34, IDC_EXPORT, g_font);
        cPage[4].add(hExport);
        hExportLocked = Mk(w, L"BUTTON", L"导出固定版 exe…（锁超管）", BS_PUSHBUTTON | WS_TABSTOP,
                           648, 296, 236, 34, IDC_EXPORTLOCKED, g_font);
        cPage[4].add(hExportLocked);
        hAutoRun = Mk(w, L"BUTTON", L"开机自动启动", BS_AUTOCHECKBOX | WS_TABSTOP,
                      16, 536, 260, 28, IDC_AUTORUN, g_font);
        cPage[4].add(hAutoRun);
        hTip4 = Mk(w, L"STATIC",
                   L"关于「固化版」与「固定版」：\r\n"
                   L"· 固化版：将全部数据混淆封装进单个 exe 中，运行时绝不生成明文 txt（防学生偷看）；\r\n"
                   L"  在管理界面修改权重/课表后会直接写回 exe 自身，目录中顶多保留 1 个 .bak 备份。\r\n"
                   L"· 固定版：在固化版基础上，永久锁定当前超级管理员的账号和密码（完全不可更改，\r\n"
                   L"  也无法被降级导出为非固定版）。导出前请先确认超管密码已是最终密码。\r\n"
                   L"\r\n"
                   L"⚠ 学校电脑若 C 盘整盘还原，请把 exe 放在不还原的 D 盘或 U 盘上。",
                   SS_LEFT, 16, 344, 868, 184, IDC_TIP4, g_font);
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

static bool ReadPreferences(std::set<std::wstring> &checked)
{
    if (g_prefRows != g_data.subjects || ListView_GetItemCount(hPrefLv) != (int)g_prefRows.size()) return false;
    for (size_t row = 0; row < g_prefRows.size(); ++row) {
        UINT state = ListView_GetItemState(hPrefLv, (int)row, LVIS_STATEIMAGEMASK);
        if (state == INDEXTOSTATEIMAGEMASK(2)) checked.insert(g_prefRows[row]);
        else if (state != INDEXTOSTATEIMAGEMASK(1)) return false;
    }
    return true;
}

static std::wstring PendingButtons()
{
    if (!g_authenticated) return L"";
    switch (g_curPage) {
    case 0: if (FieldChanged(hWEdit)) return L"「应用到选中」"; break;
    case 1: if (FieldChanged(hSlots)) return L"「应用课表（含节次时间）」"; break;
    case 2: {
        bool accounts = (!g_superLocked && (FieldChanged(hSu) || FieldChanged(hSp))) || FieldChanged(hTeach);
        bool subjects = FieldChanged(hSubj);
        if (accounts && subjects) return L"「应用账号」和「应用科目」";
        if (accounts) return L"「应用账号」";
        if (subjects) return L"「应用科目」";
        break;
    }
    case 3: if (FieldChanged(hRoster)) return L"「应用花名册」"; break;
    case 5: {
        std::set<std::wstring> checked;
        if (!ReadPreferences(checked)) return L"「应用偏好」";
        for (size_t row = 0; row < g_prefRows.size(); ++row)
            if ((checked.count(g_prefRows[row]) != 0) != SubjectIsHidden(g_prefRows[row])) return L"「应用偏好」";
        break;
    }
    }
    return L"";
}

static bool ConfirmDiscard(HWND owner)
{
    const std::wstring buttons = PendingButtons();
    if (buttons.empty()) return true;
    const std::wstring message = L"继续将放弃本页未应用的编辑。要保留编辑，请选“否”，再点" + buttons + L"。\r\n继续吗？";
    return MessageBoxW(owner, message.c_str(), L"放弃草稿？", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}
static void ShowPage(int p)
{
    if (!g_authenticated || p < 0 || p >= PAGE_COUNT) return;
    if (!g_super && p != 0) p = 0;
    g_curPage = p;

    /* 先隐藏全部旧页，再显示目标页；最后强制整窗（含子窗口）重画一遍。
       不这样做会有残影：窗口开了 WS_CLIPCHILDREN，隐藏控件失效的区域
       落在父窗口里会被“裁掉子窗口”跳过，而被盖住的兄弟控件（列表等）
       又不会被自动通知重画 —— 旧页的「用法」框/按钮就留在屏幕上，
       要点到列表某一行那块才恢复。 */
    for (int i = 0; i < PAGE_COUNT; ++i) if (i != p) cPage[i].show(false);
    cPage[p].show(true);

    static const wchar_t *kTabName[PAGE_COUNT] =
        { L"加权", L"课表", L"老师账号", L"花名册", L"数据", L"偏好" };
    for (int i = 0; i < PAGE_COUNT; ++i) {
        const wchar_t *label = (i == 0 && g_lotteryAdmin) ? L"抽奖加权" : kTabName[i];
        std::wstring t = (i == p) ? (std::wstring(L"● ") + label)
                                  : (std::wstring(L"○ ") + label);
        SetText(hTab[i], t);
    }

    if (p == 0) {
        ShowWindow(hLResetDraw, g_lotteryAdmin ? SW_SHOW : SW_HIDE);
        RefreshWeightList();
    }
    if (p == 1) {
        PutField(hSlots, Data_SectionBody(L"slots"));
        BuildTimetableGrid();
    }
    if (p == 2) {
        PutField(hSu, g_data.superUser);
        PutField(hSp, g_superLocked ? L"（固定版已锁定）" : g_data.superPass);
        SendMessageW(hSu, EM_SETREADONLY, g_superLocked ? TRUE : FALSE, 0);
        SendMessageW(hSp, EM_SETREADONLY, g_superLocked ? TRUE : FALSE, 0);
        EnableWindow(hSu, g_superLocked ? FALSE : TRUE);
        EnableWindow(hSp, g_superLocked ? FALSE : TRUE);
        PutField(hTeach, Data_SectionBody(L"teachers"));
        PutField(hSubj, Data_SectionBody(L"subjects"));
        if (g_superLocked) {
            SetText(hTip2,
                    L"当前为「固定版」：超级管理员账号与密码已永久锁定，不可修改。\r\n"
                    L"您仍可正常增删老师账号与科目；多科目用英文逗号隔开，例如：yuwen 123456 王老师 语文,通用");
        }
    }
    if (p == 3) {
        PutField(hRoster, Data_SectionBody(L"roster"));
        SetText(hTip3, L"每行填写学号、姓名，可粘贴 Excel 两列或导入 CSV/TSV。\r\n应用会替换整份花名册；确认时可查看新的抽签范围。");
    }
    if (p == 4) {
        std::wstring src;
        if (g_embeddedMode) {
            src = g_superLocked
                ? L"固定版（单文件内嵌混淆读写 · 不生成 txt · 超管账号密码已永久锁定）"
                : L"固化版（单文件内嵌混淆读写 · 不生成 txt · 顶多保留 .bak）";
        } else {
            src = g_dataFromFile ? L"外部数据文件（实时读写，支持记事本热重载）"
                                 : L"默认内存数据（待首次写入数据文件）";
        }
        std::wstring info;
        info += (g_embeddedMode ? L"程序路径：" : L"数据文件：") + g_dataPath + L"\r\n";
        info += L"运行模式：" + src + L"\r\n";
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
        EnableWindow(hExport, g_superLocked ? FALSE : TRUE);
        SendMessageW(hAutoRun, BM_SETCHECK,
                     Data_AutoStartIsOn() ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    if (p == 5) {
        /* 偏好页：科目列表 + 勾选状态（勾选=该科目收起为边缘把手） */
        ListView_DeleteAllItems(hPrefLv);
        g_prefRows = g_data.subjects;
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
    if (g_admin) RedrawWindow(g_admin, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

static void EnterLoginView()
{
    ClearSession();
    SetText(hWho, L"");
    SetText(hSu, L"");
    SetText(hSp, L"");
    SetText(hTeach, L"");
    SendMessageW(hSubject, CB_RESETCONTENT, 0, 0);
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

static const std::vector<std::wstring> &SubjectChoices()
{
    return g_super ? g_data.subjects : g_mySubjects;
}

static std::wstring SelectedSubject()
{
    if (!g_authenticated || !hSubject) return L"";
    const LRESULT index = SendMessageW(hSubject, CB_GETCURSEL, 0, 0);
    const auto &choices = SubjectChoices();
    return index >= 0 && (size_t)index < choices.size() ? choices[(size_t)index] : std::wstring();
}

static void RefreshSubjectCombo()
{
    SendMessageW(hSubject, CB_RESETCONTENT, 0, 0);
    if (g_lotteryAdmin) {
        SendMessageW(hSubject, CB_ADDSTRING, 0, (LPARAM)L"抽奖模式（独立权重）");
        SendMessageW(hSubject, CB_SETCURSEL, 0, 0);
        EnableWindow(hSubject, FALSE);
        g_editSubject = L"抽奖模式";
        return;
    }
    EnableWindow(hSubject, TRUE);
    const auto &choices = SubjectChoices();
    LRESULT selected = CB_ERR;
    for (size_t index = 0; index < choices.size(); ++index) {
        LRESULT added = SendMessageW(hSubject, CB_ADDSTRING, 0, (LPARAM)choices[index].c_str());
        if (added < 0) break;
        if (index == 0 || choices[index] == g_editSubject) selected = added;
    }
    SendMessageW(hSubject, CB_SETCURSEL, (WPARAM)selected, 0);
    g_editSubject = SelectedSubject();
}

static void EnterAdminView()
{
    if (!g_authenticated) return;
    SetText(hPass, L"");
    cLogin.show(false);
    cTop.show(true);

    std::wstring who;
    if (g_lotteryAdmin) {
        who = L"当前登录：" + g_loginUser + L"（抽奖管理员 · 独立管理抽奖权重）";
    } else if (g_super) {
        who = L"当前登录：" + g_loginUser + (g_superLocked
            ? L"（固定版超级管理员 · 账号密码已锁定）"
            : L"（超级管理员，可修改全部数据）");
    } else {
        who = L"当前登录：" + (g_loginName.empty() ? g_loginUser : g_loginName) + L"（";
        for (size_t i = 0; i < g_mySubjects.size(); ++i) {
            if (i) who += L"、";
            who += g_mySubjects[i];
        }
        who += L"）";
    }
    SetText(hWho, who);

    if (g_lotteryAdmin) {
        SetText(hWReset, L"抽奖权重全部重置为 1.0");
        SetText(hWZero, L"选中学生重置为 1.0");
        SetText(hTip0,
                L"抽奖权重说明（完全独立于课堂）\r\n"
                L"1.0＝标准均等机会（最低值）\r\n"
                L"2.0＝本轮抽奖中概率翻倍\r\n"
                L"权重范围：1.0 ～ 100.0（不得低于 1）\r\n"
                L"\r\n"
                L"抽奖模式拥有独立的已抽轮次与权重，\r\n"
                L"不会影响或读取平时上课的各科加权。\r\n"
                L"改完立刻生效并自动保存。");
    } else {
        SetText(hWReset, L"该科目全部重置为 1.0");
        SetText(hWZero, L"选中学生重置为 1.0");
        SetText(hTip0,
                L"权重说明（不得低于 1.0）\r\n"
                L"1.0＝标准均等机会（最低值）\r\n"
                L"2.0＝本轮里抽中概率翻倍\r\n"
                L"权重范围：1.0 ～ 100.0\r\n"
                L"\r\n"
                L"公平袋模式：名单里每人进袋\r\n"
                L"1 张，轮空一圈才会重抽，\r\n"
                L"老抽到同几个人不可能发生。\r\n"
                L"改完立刻生效并自动保存。");
    }

    RefreshSubjectCombo();

    /* 老师和抽奖管理员只显示页 0 */
    for (int i = 1; i < PAGE_COUNT; ++i) ShowWindow(hTab[i], g_super ? SW_SHOW : SW_HIDE);

    ShowPage(0);
    Status(L"登录成功 · " + NowText());
}

/* ---------------- 登录 ---------------- */
static void DoLogin()
{
    if (g_authenticated) return;
    ClearSession();
    std::wstring u = TrimW(GetText(hUser));
    std::wstring p = GetText(hPass);

    if (u.empty()) { SetText(hLoginMsg, L"请输入账号"); SetFocus(hUser); return; }

    if (u == g_data.superUser) {
        if (p != g_data.superPass) { SetText(hLoginMsg, L"密码不对"); SetFocus(hPass); return; }
        g_super = true;
        g_loginUser = u;
        g_loginName = L"超级管理员";
        g_mySubjects.clear();
        g_authenticated = true;
        EnterAdminView();
        return;
    }

    if (u == g_data.lotteryUser) {
        if (p != g_data.lotteryPass) { SetText(hLoginMsg, L"密码不对"); SetFocus(hPass); return; }
        g_lotteryAdmin = true;
        g_super = false;
        g_loginUser = u;
        g_loginName = L"抽奖管理员";
        g_mySubjects.clear();
        g_authenticated = true;
        EnterAdminView();
        return;
    }

    for (size_t i = 0; i < g_data.teachers.size(); ++i) {
        const Teacher &t = g_data.teachers[i];
        if (t.user == u) {
            if (t.pass != p) { SetText(hLoginMsg, L"密码不对"); SetFocus(hPass); return; }
            if (t.subjects.empty()) {
                SetText(hLoginMsg, L"这个账号还没分配科目，请联系管理员");
                return;
            }
            g_loginUser = u;
            g_loginName = t.name;
            g_mySubjects = t.subjects;
            g_authenticated = true;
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

static bool CanEditWeight()
{
    if (g_lotteryAdmin) return g_authenticated && g_curPage == 0;
    return g_authenticated && g_curPage == 0 && !g_editSubject.empty() &&
           g_editSubject == SelectedSubject() && IsSubjectKnown(g_editSubject);
}

static void SyncWeightEdit()
{
    const int sid = LvSelSid();
    const bool selected = sid >= 0 && CanEditWeight();
    const double curW = selected ? (g_lotteryAdmin ? LotteryWeight(sid) : SubjectWeight(g_editSubject, sid)) : 1.0;
    PutField(hWEdit, selected ? WeightText(curW) : std::wstring());
    EnableWindow(hWEdit, selected);
    EnableWindow(hWApply, selected);
    EnableWindow(hWZero, selected);
}

static void RefreshWeightList()
{
    if (!hLv) return;
    int selectedSid = LvSelSid(), restoreRow = -1;
    g_fieldBase.erase(hWEdit);
    const std::wstring &sub = g_editSubject;

    SendMessageW(hLv, WM_SETREDRAW, FALSE, 0);
    (void)ListView_DeleteAllItems(hLv);

    const std::vector<int> pool = CanEditWeight() ? Data_DrawPool() : std::vector<int>();
    for (size_t i = 0; i < pool.size(); ++i) {
        int sid = pool[i];

        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)i;
        it.lParam = sid;
        std::wstring sidTxt = IntToW(sid);
        it.pszText = (LPWSTR)sidTxt.c_str();
        int row = ListView_InsertItem(hLv, &it);
        if (row < 0) continue;
        if (sid == selectedSid) restoreRow = row;
        std::wstring nm = StudentName(sid);
        LvSet(hLv, row, 1, nm.empty() ? L"—" : nm);
        const double w = g_lotteryAdmin ? LotteryWeight(sid) : SubjectWeight(sub, sid);
        const double pr = g_lotteryAdmin ? LotteryProb(sid) : StudentProb(sub, sid);
        LvSet(hLv, row, 2, WeightText(w));
        LvSet(hLv, row, 3, DoubleToW(pr * 100.0, 2) + L"%");
    }
    if (restoreRow >= 0) {
        ListView_SetItemState(hLv, restoreRow, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(hLv, restoreRow, FALSE);
    }
    SyncWeightEdit();
    EnableWindow(hWReset, CanEditWeight());
    SendMessageW(hLv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hLv, NULL, TRUE);
}

static void ApplyWeight(double v)
{
    int sid = LvSelSid();
    if (sid < 0 || !CanEditWeight()) {
        Status(g_lotteryAdmin ? L"请先在左边选中一个学生" : L"请先在左边选中一个学生，并确认上方科目");
        return;
    }

    if (g_lotteryAdmin) {
        if (v == 1.0) g_data.lotteryWeights.erase(sid);
        else g_data.lotteryWeights[sid] = v;
        g_dataDirty = true;
        RefreshWeightList();
        SaveChanges(L"已保存 · 抽奖模式 " + IntToW(sid) + L" 号权重 " + WeightText(v));
        return;
    }

    if (v == 1.0) {
        std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.find(g_editSubject);
        if (it != g_data.weights.end()) it->second.erase(sid);
    } else {
        g_data.weights[g_editSubject][sid] = v;
    }
    g_dataDirty = true;
    RefreshWeightList();

    SaveChanges(L"已保存 · " + g_editSubject + L" " + IntToW(sid) + L" 号权重 " + WeightText(v));
}

/* ---------------- 各页应用 ---------------- */
static bool UpdateSection(const wchar_t *section, const std::wstring &body, HWND tip)
{
    std::wstring error;
    if (Data_UpdateSection(section, body, &error)) return true;
    Feedback(L"未应用：" + error, tip);
    return false;
}

static void ApplyTimetable()
{
    if (!UpdateSection(L"slots", GetText(hSlots), hTip1)) return;
    PutField(hSlots, Data_SectionBody(L"slots"));
    BuildTimetableGrid();
    SaveChanges(L"节次时间已保存 · 共 " + IntToW((int)g_data.slots.size()) + L" 节", hTip1);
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
    if (!g_ttSel.empty() && !IsSubjectKnown(g_ttSel)) g_ttSel.clear();
    const bool active = g_authenticated && g_super && g_curPage == 1;
    if (g_data.slots.empty()) SetText(hTtSel, L"请先配置节次");
    else if (g_ttErase) SetText(hTtSel, L"擦除模式");
    else SetText(hTtSel, g_ttSel.empty() ? std::wstring(L"未选科目") : L"已选：" + g_ttSel);
    for (size_t index = 0; index < g_palette.size(); ++index) {
        HWND button = g_palette[index];
        if (!button) continue;
        bool used = index < g_data.subjects.size();
        if (used) {
            const std::wstring &subject = g_data.subjects[index];
            SetText(button, subject == g_ttSel ? L"▸ " + subject : subject);
        }
        ShowWindow(button, active && used ? SW_SHOW : SW_HIDE);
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

    g_ttPeriodOfRow.clear();
    for (size_t index = 0; index < g_data.slots.size(); ++index)
        g_ttPeriodOfRow.push_back(g_data.slots[index].period);
    std::sort(g_ttPeriodOfRow.begin(), g_ttPeriodOfRow.end());
    g_ttPeriods = (int)g_ttPeriodOfRow.size();
    EnableWindow(hTtGrid, g_ttPeriods != 0);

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
    if (!g_authenticated || !g_super || g_curPage != 1) return;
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
    SaveChanges(L"课表已保存 · " + (set.empty() ? L"清空该格" : set) + L" · 周" +
                std::wstring(L"一二三四五六日").substr(wd - 1, 1) + L" " + rowLabel);
}

static void ApplyTeachers()
{
    std::wstring error;
    const bool subjectDraft = FieldChanged(hSubj);
    const std::wstring su = g_superLocked ? g_data.superUser : GetText(hSu);
    const std::wstring sp = g_superLocked ? g_data.superPass : GetText(hSp);
    if (!Data_UpdateAccounts(su, sp, GetText(hTeach), &error)) {
        Feedback(L"账号未应用：" + error, hTip2);
        return;
    }
    g_loginUser = g_data.superUser;
    SetText(hWho, L"当前登录：" + g_loginUser + (g_superLocked
        ? L"（固定版超级管理员 · 账号密码已锁定）"
        : L"（超级管理员，可修改全部数据）"));
    PutField(hSu, g_data.superUser);
    PutField(hSp, g_superLocked ? L"（固定版已锁定）" : g_data.superPass);
    PutField(hTeach, Data_SectionBody(L"teachers"));
    if (!subjectDraft) PutField(hSubj, Data_SectionBody(L"subjects"));
    RefreshSubjectCombo();
    RefreshPalette();
    SaveChanges(subjectDraft ? L"账号已保存；科目草稿尚未应用" : L"账号已保存", hTip2);
}

/* 科目列表：写完点「应用科目」，课表科目块和浮窗菜单都会跟着变 */
static void ApplySubjects()
{
    const std::wstring raw = GetText(hSubj);
    std::set<std::wstring> submitted;
    {
        const std::vector<std::wstring> tokens = SplitW(raw, L"\r\n");
        for (size_t i = 0; i < tokens.size(); ++i) {
            std::wstring s = TrimW(tokens[i]);
            if (!s.empty() && s[0] != L'#') submitted.insert(s);
        }
    }
    if (!UpdateSection(L"subjects", raw, hTip2)) return;
    PutField(hSubj, Data_SectionBody(L"subjects"));
    if (!FieldChanged(hTeach)) PutField(hTeach, Data_SectionBody(L"teachers"));
    RefreshSubjectCombo();
    RefreshPalette();

    std::wstring retained;
    for (size_t i = 0; i < g_data.subjects.size(); ++i) {
        const std::wstring &s = g_data.subjects[i];
        if (!submitted.count(s)) {
            if (!retained.empty()) retained += L"、";
            retained += s;
        }
    }
    std::wstring msg = PendingButtons().empty() ? L"科目列表已保存" : L"科目列表已保存；账号草稿尚未应用";
    if (!retained.empty()) msg += L"（以下科目仍被课表/老师引用或为系统内置，已自动保留：" + retained + L"）";
    SaveChanges(msg, hTip2);
}

static std::wstring PoolSummary(std::vector<int> &pool)
{
    std::sort(pool.begin(), pool.end());
    std::wstring result = L"共 " + IntToW((int)pool.size()) + L" 人";
    for (size_t first = 0; first < pool.size();) {
        size_t last = first;
        while (last + 1 < pool.size() && (long long)pool[last + 1] - pool[last] == 1) ++last;
        result += first ? L"、" : L"：";
        result += IntToW(pool[first]);
        if (last != first) result += L"–" + IntToW(pool[last]);
        first = last + 1;
        if (result.size() > 180 && first < pool.size()) { result += L" 等（仅列出部分学号）"; break; }
    }
    return result;
}

static void ApplyRoster()
{
    const std::wstring body = GetText(hRoster);
    std::vector<int> pool;
    {
        AppData previous = g_data;
        const bool dirty = g_dataDirty;
        if (!UpdateSection(L"roster", body, hTip3)) return;
        pool = Data_DrawPool();
        std::swap(previous, g_data);
        g_dataDirty = dirty;
    }
    const std::wstring prompt = L"填写了姓名时，仅这些学号参与抽签；无人填写姓名时，使用 [students]。\r\n\r\n应用后的抽签名单" +
                                PoolSummary(pool) + L"。\r\n\r\n替换整份花名册并保存吗？";
    if (MessageBoxW(g_admin, prompt.c_str(), L"确认抽签范围", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) {
        Status(L"未应用花名册，草稿已保留");
        return;
    }
    if (!g_authenticated || !g_super || g_curPage != 3 || !UpdateSection(L"roster", body, hTip3)) return;
    PutField(hRoster, Data_SectionBody(L"roster"));
    SaveChanges(L"花名册已保存 · 抽签名单共 " + IntToW((int)pool.size()) + L" 人", hTip3);
}

static void ImportRosterFile()
{
    wchar_t path[MAX_PATH * 2];
    path[0] = 0;
    OPENFILENAMEW ofn;
    ZeroMemory(&ofn, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_admin;
    ofn.lpstrFilter = L"文本 / CSV / TSV 文件\0*.txt;*.csv;*.tsv\0所有文件\0*.*\0\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = MAX_PATH * 2;
    ofn.lpstrTitle = L"选择花名册文件";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) {
        if (CommDlgExtendedError()) Feedback(L"打开花名册文件对话框失败", hTip3);
        return;
    }

    std::wstring txt;
    if (!Data_ReadTextFile(path, txt) || txt.find(L'\0') != std::wstring::npos) {
        Feedback(L"无法读取文本花名册，原草稿未替换", hTip3);
        return;
    }
    if (!ConfirmDiscard(g_admin)) return;
    if (!PutField(hRoster, txt, true)) { Feedback(L"无法载入花名册文本", hTip3); return; }
    Feedback(L"已载入草稿，尚未应用。请核对有姓名的学号，再点「应用花名册」确认抽签范围。", hTip3);
}

static void ExportEmbedded(bool lockSuper)
{
    if (g_superLocked) lockSuper = true;
    if (lockSuper) {
        std::wstring prompt =
            L"即将导出「固定版 exe」：\r\n"
            L"1) 单文件内嵌混淆存储，运行时绝不生成明文 txt（顶多保留 1 个 .bak）；\r\n"
            L"2) 超级管理员账号（" + g_data.superUser + L"）和密码将被永久锁定，导出后完全不可更改。\r\n\r\n"
            L"请确认当前超级管理员账号和密码已是最终设置，继续导出吗？";
        if (MessageBoxW(g_admin, prompt.c_str(), L"确认导出固定版",
                        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    }

    wchar_t path[MAX_PATH * 2];
    wcsncpy(path, (ExeDir() + L"\\").c_str(), MAX_PATH * 2 - 1);
    path[MAX_PATH * 2 - 1] = 0;
    std::wstring def = lockSuper ? L"抽学号浮窗-固定版.exe" : L"抽学号浮窗-固化版.exe";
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
    ofn.lpstrTitle = lockSuper ? L"导出固定版（单文件 · 永久锁定超管账号密码）"
                               : L"导出固化版（单文件 · 不生成 txt）";
    ofn.lpstrDefExt = L"exe";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) {
        if (CommDlgExtendedError()) Feedback(L"打开导出文件对话框失败", hTip4);
        return;
    }
    if (!g_authenticated || !g_super || !SaveChanges(L"数据已保存，正在导出", hTip4)) return;
    std::wstring err;
    if (Embed_ExportWithData(path, err, lockSuper)) {
        Feedback((lockSuper ? L"固定版导出成功（超管已锁定）：" : L"固化版导出成功：") + std::wstring(path), hTip4);
    } else {
        Feedback(L"导出失败：" + err, hTip4);
    }
}

/* ---------------- 窗口过程 ---------------- */
static void OnCommand(HWND w, int id, int code)
{
    if (!g_authenticated) {
        if (code == BN_CLICKED && (id == IDOK || id == IDC_LOGIN)) DoLogin();
        else if (code == BN_CLICKED && (id == IDCANCEL || id == IDC_CANCEL)) DestroyWindow(w);
        return;
    }
    if (!g_super && id != IDC_TAB0 && id != IDC_SUBJECT && id != IDC_SAVEBTN &&
        id != IDC_WAPPLY && id != IDC_WZERO && id != IDC_WRESET &&
        !(g_lotteryAdmin && id == IDC_LRESETDRAW)) return;
    HWND control = GetDlgItem(w, id);
    if (!control || !IsWindowVisible(control) || !IsWindowEnabled(control)) return;
    /* 科目块按钮（连续 id 区间）：点一下选中该科目 */
    if (id >= IDC_PALETTE0 && id < IDC_PALETTE0 + TT_PALETTE_MAX) {
        if (code == BN_CLICKED) {
            int i = id - IDC_PALETTE0;
            if (i < (int)g_data.subjects.size()) {
                g_ttSel = g_data.subjects[i];
                g_ttErase = false;
                RefreshPalette();
                Status(L"已选科目：" + g_ttSel + L"，点网格格子填入");
            }
        }
        return;
    }

    switch (id) {
    case IDC_TAB0: case IDC_TAB1: case IDC_TAB2: case IDC_TAB3: case IDC_TAB4:
    case IDC_TAB5:
        if (code == BN_CLICKED && id - IDC_TAB0 != g_curPage && ConfirmDiscard(w)) ShowPage(id - IDC_TAB0);
        break;
    case IDC_PREFAPPLY:
        if (code == BN_CLICKED) {
            std::set<std::wstring> checked;
            if (!ReadPreferences(checked)) {
                Feedback(L"科目列表已变更或未能完整显示，请重新进入偏好页后再应用。", hPrefTip);
                break;
            }
            for (size_t row = 0; row < g_prefRows.size(); ++row)
                SubjectSetHidden(g_prefRows[row], checked.count(g_prefRows[row]) != 0, false);
            SaveChanges(L"使用偏好已保存");
        }
        break;
    case IDC_SUBJECT:
        if (code == CBN_SELCHANGE) {
            const std::wstring selected = SelectedSubject();
            if (selected != g_editSubject) {
                if (g_curPage == 0 && !ConfirmDiscard(w)) { RefreshSubjectCombo(); break; }
                g_editSubject = selected;
                if (g_curPage == 0) RefreshWeightList();
            }
        }
        break;
    case IDC_WAPPLY:
        if (code == BN_CLICKED) {
            double value;
            if (Data_ParseWeight(GetText(hWEdit), value)) ApplyWeight(value);
            else { Status(L"未应用：请输入 1 到 100 之间的完整有效数值（权值不得低于 1）。"); SetFocus(hWEdit); }
        }
        break;
    case IDC_WZERO:
        if (code == BN_CLICKED) ApplyWeight(1.0);
        break;
    case IDC_WRESET:
        if (code == BN_CLICKED) {
            if (!CanEditWeight()) { Status(L"请先选择有权限编辑的科目"); break; }
            if (g_lotteryAdmin) {
                if (MessageBoxW(w, L"将抽奖模式的全部学生权重重置为 1.0 吗？",
                                L"重置抽奖权重", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
                g_data.lotteryWeights.clear();
                g_dataDirty = true;
                RefreshWeightList();
                SaveChanges(L"抽奖模式权重已全部重置为 1.0 并保存");
                break;
            }
            const std::wstring prompt = L"将「" + g_editSubject + L"」的全部权重重置为 1，并替换当前权重输入吗？";
            if (MessageBoxW(w, prompt.c_str(), L"重置权重", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
            g_data.weights.erase(g_editSubject);
            g_dataDirty = true;
            RefreshWeightList();
            SaveChanges(L"「" + g_editSubject + L"」权重已全部重置并保存");
        }
        break;
    case IDC_LRESETDRAW:
        if (code == BN_CLICKED && g_lotteryAdmin) {
            Data_ResetLotteryDraws();
            Status(L"已重置本轮抽奖的已抽记录 · " + NowText());
        }
        break;
    case IDC_TTAPPLY:  if (code == BN_CLICKED) ApplyTimetable(); break;
    case IDC_TAPPLY:   if (code == BN_CLICKED) ApplyTeachers();  break;
    case IDC_SUBJAPPLY: if (code == BN_CLICKED) ApplySubjects();  break;
    case IDC_RAPPLY:   if (code == BN_CLICKED) ApplyRoster();    break;
    case IDC_RIMPORT:  if (code == BN_CLICKED) ImportRosterFile(); break;
    case IDC_SAVEBTN:
    case IDC_SAVENOW:
        if (code == BN_CLICKED) {
            const std::wstring buttons = PendingButtons();
            if (!buttons.empty()) Status(L"没有执行保存：请先点" + buttons + L"应用本页草稿，再保存。");
            else if (SaveChanges(L"已保存") && id == IDC_SAVENOW) ShowPage(4);
        }
        break;
    case IDC_RELOAD:
        if (code == BN_CLICKED) {
            if (g_dataDirty && MessageBoxW(w, L"重新加载将放弃内存中尚未写入文件的修改。继续吗？", L"重新加载", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) break;
            if (Data_Load()) {
                Data_Normalize();
                g_dataFromFile = !g_embeddedMode;
                EnterLoginView();
                SetText(hLoginMsg, L"数据已重新加载，请重新登录");
            } else {
                std::wstring msg = L"重新加载失败：";
                msg += g_lastDataError.empty() ? L"请检查数据文件格式或权限。" : g_lastDataError;
                Feedback(msg, hTip4);
            }
        }
        break;
    case IDC_EXPORT:       if (code == BN_CLICKED) ExportEmbedded(false); break;
    case IDC_EXPORTLOCKED: if (code == BN_CLICKED) ExportEmbedded(true);  break;
    case IDC_OPENDIR:
        if (code == BN_CLICKED) {
            std::wstring p = g_dataPath;
            size_t s = p.find_last_of(L"\\/");
            if (s != std::wstring::npos) p = p.substr(0, s);
            if ((INT_PTR)ShellExecuteW(w, L"open", p.c_str(), NULL, NULL, SW_SHOWNORMAL) <= 32)
                Status(L"无法打开数据文件夹");
        }
        break;
    case IDC_TTERASE:
        if (code == BN_CLICKED) {
            g_ttErase = true;
            g_ttSel.clear();
            RefreshPalette();
            Status(L"擦除模式：点格子即清空该格");
        }
        break;
    case IDC_AUTORUN:
        if (code == BN_CLICKED) {
            bool on = (SendMessageW(hAutoRun, BM_GETCHECK, 0, 0) == BST_CHECKED);
            if (Data_AutoStartSet(on))
                Status(on ? L"已设为开机自动启动（若 C 盘有还原，需在解除还原时配置一次）"
                          : L"已取消开机自动启动");
            else {
                SendMessageW(hAutoRun, BM_SETCHECK, Data_AutoStartIsOn() ? BST_CHECKED : BST_UNCHECKED, 0);
                Status(L"设置开机启动失败（可能被安全软件拦截）");
            }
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
        if (!g_authenticated || !nh) break;
        if (g_curPage == 0 && nh->hwndFrom == hLv && nh->idFrom == IDC_LV) {
            if (nh->code == LVN_ITEMCHANGING || nh->code == LVN_ITEMCHANGED) {
                const NMLISTVIEW *change = (const NMLISTVIEW *)lp;
                if ((change->uChanged & LVIF_STATE) && ((change->uOldState ^ change->uNewState) & LVIS_SELECTED)) {
                    if (nh->code == LVN_ITEMCHANGING && FieldChanged(hWEdit)) {
                        if (!ConfirmDiscard(w)) return TRUE;
                        g_fieldBase.erase(hWEdit);
                    } else if (nh->code == LVN_ITEMCHANGED) SyncWeightEdit();
                }
            }
        } else if (g_super && g_curPage == 1 && nh->hwndFrom == hTtGrid && nh->idFrom == IDC_TTGRID) {
            if (nh->code == NM_CLICK) {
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

    case WM_EXITSIZEMOVE:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (w == g_admin && !IsIconic(w)) g_zoomApplyAt = GetTickCount() + 1;
        break;

    case WM_CLOSE:
        if (!ConfirmDiscard(w)) return 0;
        if (g_authenticated && g_dataDirty && MessageBoxW(w, L"仍有修改未写入数据文件。仍要关闭管理窗口吗？", L"尚未保存", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return 0;
        DestroyWindow(w);
        return 0;

    case WM_DESTROY:
        ClearSession();
        g_zoomApplyAt = 0;
        g_layout.clear();
        g_adminOpen = false;
        g_admin = NULL;
        return 0;
    case WM_NCDESTROY:
        ReleaseFonts(g_font, g_fontTitle);
        g_font = g_fontTitle = NULL;
        break;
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
    HFONT stock = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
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
    /* 兼容旧版注册表设置；登录前只读。 */
    HKEY k = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD v = 100, sz = sizeof(v), type = 0;
        if (RegQueryValueExW(k, L"admin_zoom", NULL, &type, (BYTE *)&v, &sz) == ERROR_SUCCESS &&
            type == REG_DWORD && v >= 70 && v <= 200) {
            g_zoom = (float)v / 100.0f;
        }
        RegCloseKey(k);
    }
}

static void SaveZoom()
{
    if (!g_authenticated || !g_super) return;
    g_data.adminZoom = (int)(g_zoom * 100.0f + 0.5f);
    g_dataDirty = true;
    SaveChanges(L"界面缩放已保存（不应用表单草稿）");
}

static const DWORD ADMIN_STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
static const DWORD ADMIN_EXSTYLE = WS_EX_CONTROLPARENT | WS_EX_TOPMOST;
static const int CLIENT_WIDTH = 900, CLIENT_HEIGHT = 660;

static RECT AdminWorkArea(HWND anchor)
{
    POINT cursor = {0, 0};
    GetCursorPos(&cursor);
    HMONITOR monitor = anchor ? MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST)
                              : MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) return info.rcWork;
    RECT work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    return work;
}

static float FitScale(const RECT &work)
{
    RECT frame = {};
    AdjustWindowRectEx(&frame, ADMIN_STYLE, FALSE, ADMIN_EXSTYLE);
    LONG width = work.right - work.left - (frame.right - frame.left);
    LONG height = work.bottom - work.top - (frame.bottom - frame.top);
    float horizontal = (float)(width > 0 ? width : 1) / CLIENT_WIDTH;
    float vertical = (float)(height > 0 ? height : 1) / CLIENT_HEIGHT;
    return horizontal < vertical ? horizontal : vertical;
}

static float AdminScale(const RECT &work)
{
    float limit = FitScale(work), requested = g_dpi * g_zoom;
    return requested < limit ? requested : limit;
}

static RECT AdminBounds(const RECT &work, const RECT *current)
{
    RECT frame = {0, 0, S(CLIENT_WIDTH), S(CLIENT_HEIGHT)};
    AdjustWindowRectEx(&frame, ADMIN_STYLE, FALSE, ADMIN_EXSTYLE);
    LONG width = frame.right - frame.left, height = frame.bottom - frame.top;
    if (width > work.right - work.left) width = work.right - work.left;
    if (height > work.bottom - work.top) height = work.bottom - work.top;
    LONG x = current ? current->left : work.left + (work.right - work.left - width) / 2;
    LONG y = current ? current->top : work.top + (work.bottom - work.top - height) / 2;
    if (x > work.right - width) x = work.right - width;
    if (y > work.bottom - height) y = work.bottom - height;
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    RECT bounds = {x, y, x + width, y + height};
    return bounds;
}

static void ScaleControls()
{
    HFONT oldNormal = g_font, oldTitle = g_fontTitle;
    MakeAdminFonts();
    for (size_t index = 0; index < g_layout.size(); ++index) {
        const LayoutItem &item = g_layout[index];
        SendMessageW(item.handle, WM_SETFONT, (WPARAM)(item.title ? g_fontTitle : g_font), FALSE);
        SetWindowPos(item.handle, NULL, S(item.x), S(item.y), S(item.width), S(item.height),
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    for (int col = 0; col < 4; ++col) ListView_SetColumnWidth(hLv, col, S(WEIGHT_WIDTHS[col]));
    if (Header_GetItemCount(ListView_GetHeader(hTtGrid)) > 0) {
        ListView_SetColumnWidth(hTtGrid, 0, S(64));
        for (int col = 1; col <= 7; ++col) ListView_SetColumnWidth(hTtGrid, col, S((470 - 64) / 7));
    }
    ListView_SetColumnWidth(hPrefLv, 0, S(520));
    if (hLv) InvalidateRect(hLv, NULL, TRUE);
    if (hPrefLv) InvalidateRect(hPrefLv, NULL, TRUE);
    ReleaseFonts(oldNormal, oldTitle);
}
void Admin_Zoom(int delta)
{
    if (!g_admin || !IsWindow(g_admin) || delta == 0) return;

    /* 滚轮一格 120 = 10%；一次滚多格按倍数走 */
    int notches = delta / 120;
    if (notches == 0) notches = (delta > 0 ? 1 : -1);

    float limit = FitScale(AdminWorkArea(g_admin)) / g_dpi;
    if (limit > ZOOM_MAX) limit = ZOOM_MAX;
    if (limit < ZOOM_MIN) limit = ZOOM_MIN;
    const float base = g_zoom < limit ? g_zoom : limit;
    float nz = base + 0.10f * (float)notches;
    if (nz < ZOOM_MIN) nz = ZOOM_MIN;
    if (nz > limit) nz = limit;
    if (fabsf(nz - base) < 0.001f) return;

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

static void ApplyZoomNow(HWND w)
{
    RECT current;
    if (IsIconic(w) || !GetWindowRect(w, &current)) return;
    const RECT work = AdminWorkArea(w);
    const float scale = AdminScale(work);
    const bool relayout = scale != g_sc;
    g_sc = scale;
    const RECT bounds = AdminBounds(work, &current);
    if (!relayout && EqualRect(&current, &bounds)) return;
    SendMessageW(w, WM_SETREDRAW, FALSE, 0);
    SetWindowPos(w, NULL, bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    if (relayout) ScaleControls();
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

    ClearSession();
    g_zoomApplyAt = 0;
    const RECT work = AdminWorkArea(owner);
    /* 公共控件（ListView 所在库） */
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    /* 字体与缩放：g_sc = 系统 DPI × 用户缩放（Ctrl+滚轮，记在注册表里） */
    {
        HDC dc = GetDC(owner);
        g_dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) / 96.0f : 1.0f;
        if (dc) ReleaseDC(owner, dc);
        if (g_dpi <= 0.0f) g_dpi = 1.0f;
        LoadZoom();
        g_sc = AdminScale(work);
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

    const RECT bounds = AdminBounds(work, NULL);
    g_admin = CreateWindowExW(ADMIN_EXSTYLE, CLS_ADMIN, L"抽学号浮窗 · 管理", ADMIN_STYLE,
                              bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
                              owner, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_admin) {
        ReleaseFonts(g_font, g_fontTitle);
        g_font = g_fontTitle = NULL;
        return;
    }

    g_adminOpen = true;
    ShowWindow(g_admin, SW_SHOW);
    SetForegroundWindow(g_admin);
}
