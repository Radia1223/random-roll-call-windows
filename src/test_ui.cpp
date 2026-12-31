/* =====================================================================
   test_ui.cpp —— 管理窗口 UI 冒烟测试（控制台，不参与正式构建）
   目的：真正把管理窗口创建出来，验证登录流程 / 页签切换 / 列表填充
         / 各控件是否存在，最后正常关闭。
   编译:
     g++ -std=c++11 -O2 ... -o test_ui.exe test_ui.cpp data.cpp admin.cpp \
         -lcomctl32 -lcomdlg32 -lshell32 -lole32 -lgdi32 -luser32
   ===================================================================== */
#include "test_scratch.h"
#include "admin.h"

#include <commctrl.h>
#include <stdio.h>
#include <math.h>

/* 与 admin.cpp 的枚举保持一致 */
enum {
    IDC_USER = 1001, IDC_PASS, IDC_LOGIN, IDC_CANCEL, IDC_LOGINMSG,
    IDC_WHO, IDC_SUBJECT, IDC_SAVEBTN, IDC_STATUS,
    IDC_TAB0 = 1020, IDC_TAB1, IDC_TAB2, IDC_TAB3, IDC_TAB4,
    IDC_LV = 1040, IDC_WEDIT, IDC_WAPPLY, IDC_WRESET, IDC_WZERO, IDC_TIP0,
    IDC_SLOTS = 1050, IDC_TT, IDC_TTAPPLY, IDC_TIP1,
    IDC_SU = 1055, IDC_SP, IDC_TEACH, IDC_TAPPLY, IDC_TIP2,
    IDC_ROSTER = 1060, IDC_RIMPORT, IDC_RAPPLY, IDC_TIP3,
    IDC_INFO = 1070, IDC_SAVENOW, IDC_RELOAD, IDC_EXPORT, IDC_OPENDIR, IDC_TIP4,
    IDC_TTGRID = 1080
};

static int g_fail = 0, g_pass = 0;

static void CHECK(bool c, const char *m)
{
    if (c) { ++g_pass; printf("  [ ok ] %s\n", m); }
    else   { ++g_fail; printf("  [FAIL] %s\n", m); }
}

static std::wstring WText(HWND h)
{
    int n = h ? GetWindowTextLengthW(h) : 0;
    if (n <= 0) return L"";
    std::vector<wchar_t> b(n + 1, 0);
    GetWindowTextW(h, &b[0], n + 1);
    return std::wstring(&b[0]);
}

/* printf("%ls") 在 C locale 下不转换中文，这里自己转 UTF-8 再打 */
static void P(const char *tag, const std::wstring &s)
{
    if (s.empty()) { printf("%s(空)\n", tag); return; }
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0, NULL, NULL);
    std::string a(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &a[0], n, NULL, NULL);
    printf("%s%s\n", tag, a.c_str());
}

static void Pump(int ms)
{
    DWORD t0 = GetTickCount();
    MSG msg;
    do {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    } while (GetTickCount() - t0 < (DWORD)ms);
}

static void Click(HWND w, int id)
{
    HWND c = GetDlgItem(w, id);
    SendMessageW(w, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)c);
}

static bool ControlShown(HWND parent, int id)
{
    HWND child = GetDlgItem(parent, id);
    return child && (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
}
static bool LoginAs(HWND w, const wchar_t *u, const wchar_t *p)
{
    SetWindowTextW(GetDlgItem(w, IDC_USER), u);
    SetWindowTextW(GetDlgItem(w, IDC_PASS), p);
    Click(w, IDC_LOGIN);
    Pump(200);
    return ControlShown(w, IDC_WHO);
}

int main()
{
    SetConsoleOutputCP(CP_UTF8);
    printf("=== 管理窗口 UI 冒烟 ===\n\n");

    TestScratch scratch;
    TestUserHive hive;
    if (!hive.ready() || !scratch.bootstrap()) return 2;
    const std::wstring superUser = g_data.superUser, superPass = g_data.superPass;
    for (int i = 1; i <= 52; ++i) g_data.students.push_back(i);  // 显式导入 1~52
    Data_Normalize();
    if (!Data_Save()) return 2;

    /* ---------------- 打开窗口 ---------------- */
    printf("[1] 创建窗口\n");
    Admin_Open(NULL);
    HWND w = Admin_Hwnd();
    Pump(400);
    CHECK(w != NULL && IsWindow(w), "Admin_Open 创建了窗口");
    if (!IsWindow(w)) return 2;
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    GetStartupInfoW(&startup);
    if (!(startup.dwFlags & STARTF_USESHOWWINDOW) || startup.wShowWindow != SW_HIDE)
        CHECK(IsWindowVisible(w) != FALSE, "窗口可见");
    CHECK(g_adminOpen, "g_adminOpen = true（浮窗暂停抢置顶）");
    CHECK(WText(w) == L"抽学号浮窗 · 管理", "窗口标题正确");

    /* ---------------- 控件是否都建起来 ---------------- */
    printf("\n[2] 控件存在性\n");
    CHECK(GetDlgItem(w, IDC_USER)   != NULL, "登录：账号框");
    CHECK(GetDlgItem(w, IDC_PASS)   != NULL, "登录：密码框");
    CHECK(GetDlgItem(w, IDC_LOGIN)  != NULL, "登录：登录按钮");
    CHECK(GetDlgItem(w, IDC_CANCEL) != NULL, "登录：取消按钮");
    CHECK(GetDlgItem(w, IDC_LOGINMSG) != NULL, "登录：提示文本");
    CHECK(GetDlgItem(w, IDC_LV)     != NULL, "加权页：ListView");
    CHECK(GetDlgItem(w, IDC_SUBJECT)!= NULL, "顶部：科目下拉框");
    CHECK(GetDlgItem(w, IDC_SLOTS)  != NULL, "课表页：节次编辑框");
    CHECK(GetDlgItem(w, IDC_TTGRID) != NULL, "课表页：课表网格");
    CHECK(GetDlgItem(w, IDC_TEACH)  != NULL, "账号页：老师编辑框");
    CHECK(GetDlgItem(w, IDC_ROSTER) != NULL, "花名册页：编辑框");
    CHECK(GetDlgItem(w, IDC_EXPORT) != NULL, "数据页：导出固化按钮");

    printf("\n[3] 初始为登录视图\n");
    CHECK(ControlShown(w, IDC_USER), "账号框可见");
    CHECK(!ControlShown(w, IDC_LV), "ListView 隐藏");
    CHECK(!ControlShown(w, IDC_WHO), "顶部身份条隐藏");

    /* ---------------- 登录失败 ---------------- */
    printf("\n[4] 登录：错误密码 / 不存在账号\n");
    CHECK(!LoginAs(w, superUser.c_str(), (superPass + L"_wrong").c_str()), "错误密码不放行");
    CHECK(WText(GetDlgItem(w, IDC_LOGINMSG)) == L"密码不对", "给出「密码不对」提示");
    CHECK(!LoginAs(w, L"nobody", L"x"), "不存在账号不放行");
    CHECK(WText(GetDlgItem(w, IDC_LOGINMSG)) == L"没找到这个账号", "给出「没找到这个账号」");

    /* ---------------- 超管登录 ---------------- */
    printf("\n[5] 超级管理员登录\n");
    bool authenticated = LoginAs(w, superUser.c_str(), superPass.c_str()) && ControlShown(w, IDC_TAB2);
    CHECK(authenticated, "使用测试数据中的超级管理员账号登录");
    if (!authenticated) { DestroyWindow(w); return 1; }
    CHECK(ControlShown(w, IDC_LV), "进入管理视图（ListView 可见）");
    {
        std::wstring who = WText(GetDlgItem(w, IDC_WHO));
        CHECK(who.find(L"超级管理员") != std::wstring::npos, "身份条显示「超级管理员」");
    }
    CHECK(ControlShown(w, IDC_TAB1), "超管可见「课表」页签");
    CHECK(ControlShown(w, IDC_TAB4), "超管可见「数据」页签");
    {
        std::wstring st = WText(GetDlgItem(w, IDC_STATUS));
        P("       登录后状态栏 = ", st);
        CHECK(st.find(L"登录成功") != std::wstring::npos, "状态栏显示「登录成功」");
    }
    {
        HWND lv = GetDlgItem(w, IDC_LV);
        int n = ListView_GetItemCount(lv);
        printf("       ListView 行数 = %d\n", n);
        CHECK(n == (int)g_data.students.size(), "加权列表行数 == 学号个数");
        wchar_t buf[64] = {0};
        ListView_GetItemText(lv, 0, 0, buf, 63);
        CHECK(0 == wcsicmp(buf, L"1"), "第一行学号 == 1");
        wchar_t prob[64] = {0};
        ListView_GetItemText(lv, 0, 3, prob, 63);
        P("       第1行概率列 = ", prob);
        CHECK(wcslen(prob) > 0, "概率列已填充");
    }
    {
        HWND cb = GetDlgItem(w, IDC_SUBJECT);
        int n = (int)SendMessageW(cb, CB_GETCOUNT, 0, 0);
        printf("       科目下拉项数 = %d\n", n);
        CHECK(n == (int)g_data.subjects.size(), "科目下拉填满全部科目");
    }

    /* ---------------- 页签切换 ---------------- */
    printf("\n[6] 页签切换\n");
    Click(w, IDC_TAB1);
    Pump(150);
    CHECK(ControlShown(w, IDC_SLOTS), "课表页显示");
    CHECK(!ControlShown(w, IDC_LV), "加权页隐藏");
    CHECK(WText(GetDlgItem(w, IDC_SLOTS)).size() > 10, "节次框已填入内容");
    CHECK(ListView_GetItemCount(GetDlgItem(w, IDC_TTGRID)) == (int)g_data.slots.size(), "课表网格已填入各节次");
    P("       节次框首行 = ", WText(GetDlgItem(w, IDC_SLOTS)).substr(0, 40));

    Click(w, IDC_TAB2);
    Pump(150);
    CHECK(WText(GetDlgItem(w, IDC_SU)).size() > 0,   "超管账号框已填入");
    CHECK(WText(GetDlgItem(w, IDC_TEACH)).size() > 10, "老师账号框已填入");

    Click(w, IDC_TAB3);
    Pump(150);
    CHECK(ControlShown(w, IDC_ROSTER), "花名册页显示");

    Click(w, IDC_TAB4);
    Pump(150);
    {
        std::wstring info = WText(GetDlgItem(w, IDC_INFO));
        printf("       数据页信息长度 = %d\n", (int)info.size());
        CHECK(info.find(L"参与抽签的学号") != std::wstring::npos, "数据页显示统计信息");
    }

    Click(w, IDC_TAB0);
    Pump(150);
    CHECK(ControlShown(w, IDC_LV), "切回加权页");

    /* ---------------- 改权重并落盘 ---------------- */
    printf("\n[7] 改权重（模拟老师在界面上操作）\n");
    {
        HWND cb = GetDlgItem(w, IDC_SUBJECT);
        if (g_data.subjects.empty() || SendMessageW(cb, CB_SETCURSEL, 0, 0) == CB_ERR) {
            DestroyWindow(w); return 2;
        }
        const std::wstring subject = g_data.subjects.front();
        SendMessageW(w, WM_COMMAND, MAKEWPARAM(IDC_SUBJECT, CBN_SELCHANGE),
                     (LPARAM)cb);
        Pump(100);

        HWND lv = GetDlgItem(w, IDC_LV);
        /* 选中第 1 行（学号 1） */
        LVITEMW it;
        ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_STATE;
        it.state = LVIS_SELECTED;
        it.stateMask = LVIS_SELECTED;
        it.iItem = 0;
        ListView_SetItem(lv, &it);

        SetWindowTextW(GetDlgItem(w, IDC_WEDIT), L"2.5");
        Click(w, IDC_WAPPLY);
        Pump(200);
        P("       状态栏 = ", WText(GetDlgItem(w, IDC_STATUS)));

        wchar_t buf[64] = {0};
        ListView_GetItemText(lv, 0, 2, buf, 63);
        P("       第1行权重列 = ", buf);
        double displayed = -1;
        CHECK(Data_ParseWeight(buf, displayed) && fabs(displayed - 2.5) < 1e-9, "权重列刷新为 2.50");

        /* 重新读文件，确认真的写进去了 */
        g_data.weights.clear();
        CHECK(Data_Load(), "从磁盘重新加载");
        CHECK(fabs(SubjectWeight(subject, 1) - 2.5) < 1e-9,
              "学号1 的权重 2.5 已落盘");
    }

    /* ---------------- 关窗 ---------------- */
    printf("\n[8] 关闭窗口\n");
    SendMessageW(w, WM_CLOSE, 0, 0);
    Pump(300);
    CHECK(!IsWindow(w), "窗口已销毁");
    CHECK(!g_adminOpen, "g_adminOpen 复位为 false（浮窗恢复抢置顶）");
    CHECK(Admin_Hwnd() == NULL, "Admin_Hwnd() == NULL");

    printf("\n=============================\n");
    printf("通过 %d / 失败 %d\n", g_pass, g_fail);
    printf("=============================\n");
    return g_fail == 0 ? 0 : 1;
}
