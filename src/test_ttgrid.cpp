// UI 冒烟测试：课表网格「转置布局 + 点格子填科目 / 擦除」全链路回归。
// 新布局：横行 = 课次（行 0 = 早读），竖列 = 星期（col1=周一..col7=周日）。
// 复现方式：登录 -> 切课表 tab -> 点科目块 -> 向 admin 窗口发 NM_CLICK
//（携带 ptAction=目标格中心）-> 断言格子文本 / 行标签 / 列标题。
#include "admin.h"
#include "test_scratch.h"
#include <windows.h>
#include <commctrl.h>
#include <algorithm>
#include <string>
#include <vector>
#include <stdio.h>

static void PrintW(const std::wstring &s)
{
    char buf[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, buf, (int)sizeof(buf), NULL, NULL);
    if (n > 0) printf("%s", buf);
    printf("\n");
}

static std::wstring CellText(HWND g, int item, int sub)
{
    wchar_t buf[64]; buf[0] = 0;
    ListView_GetItemText(g, item, sub, buf, 64);
    return buf;
}

/* 合成一次网格单击：坐标 = 目标列水平中心 + 目标行垂直中心（网格客户区坐标） */
static bool ClickCell(HWND aw, HWND g, int item, int sub)
{
    RECT rr;
    if (!ListView_GetItemRect(g, item, &rr, LVIR_BOUNDS)) return false;
    LONG x = 0;
    for (int c = 0; c <= sub; ++c) x += ListView_GetColumnWidth(g, c);
    x -= ListView_GetColumnWidth(g, sub) / 2;
    POINT pt; pt.x = x; pt.y = (rr.top + rr.bottom) / 2;

    NMLISTVIEW nv; ZeroMemory(&nv, sizeof(nv));
    nv.hdr.hwndFrom = g; nv.hdr.idFrom = 1080; nv.hdr.code = NM_CLICK;
    nv.iItem = item; nv.iSubItem = sub; nv.ptAction = pt;
    SendMessageW(aw, WM_NOTIFY, 1080, (LPARAM)&nv);
    return true;
}

static int g_fail = 0;
static void Expect(bool ok, const std::wstring &what)
{
    PrintW((ok ? L"  PASS  " : L"  FAIL  ") + what);
    if (!ok) ++g_fail;
}

int main()
{
    TestScratch scratch;
    TestUserHive hive;
    if (!hive.ready() || !scratch.bootstrap()) return 2;
    Admin_Open(NULL);
    HWND aw = Admin_Hwnd();
    if (!aw) { printf("FAIL: admin window not opened\n"); return 2; }

    SetWindowTextW(GetDlgItem(aw, 1001), g_data.superUser.c_str());
    SetWindowTextW(GetDlgItem(aw, 1002), g_data.superPass.c_str());
    SendMessageW(aw, WM_COMMAND, MAKEWPARAM(1003, BN_CLICKED), 0);   /* 登录 */
    if (!(GetWindowLongPtrW(GetDlgItem(aw, 1021), GWL_STYLE) & WS_VISIBLE)) {
        printf("FAIL: 未进入超管视图\n"); DestroyWindow(aw); return 2;
    }
    SendMessageW(aw, WM_COMMAND, MAKEWPARAM(1021, BN_CLICKED), 0);   /* 课表 tab */
    HWND g = GetDlgItem(aw, 1080);
    if (!g) { printf("FAIL: timetable grid not found\n"); return 2; }

    int rows = ListView_GetItemCount(g);
    PrintW(L"网格行数(课次) = " + std::to_wstring(rows));
    if (rows < 2) { printf("FAIL: rows < 2\n"); return 2; }

    /* 转置正确性：列标题第 0 列应为「课次」，第 1 列应为「周一」 */
    {
        wchar_t col0[32] = {0}, col1[32] = {0};
        LVCOLUMNW cc; ZeroMemory(&cc, sizeof(cc));
        cc.mask = LVCF_TEXT; cc.pszText = col0; cc.cchTextMax = 32;
        ListView_GetColumn(g, 0, &cc);
        cc.pszText = col1;
        ListView_GetColumn(g, 1, &cc);
        Expect(std::wstring(col0) == L"课次", L"第 0 列标题 = 「" + std::wstring(col0) + L"」（期望 课次）");
        Expect(std::wstring(col1) == L"周一",  L"第 1 列标题 = 「" + std::wstring(col1) + L"」（期望 周一）");
    }
    /* 行 0 标签应为「早读」 */
    Expect(CellText(g, 0, 0) == L"早读", L"行 0 标签 = 「" + CellText(g, 0, 0) + L"」（期望 早读）");

    /* 用 g_data.slots 推出「课次 -> 行号」（与 BuildTimetableGrid 同排序），
       默认无 slots 时为 1..8。 */
    std::vector<int> periods;
    if (g_data.slots.empty())
        for (int p = 1; p <= 8; ++p) periods.push_back(p);
    else
        for (size_t i = 0; i < g_data.slots.size(); ++i) periods.push_back(g_data.slots[i].period);
    std::sort(periods.begin(), periods.end());
    auto rowOf = [&](int p) -> int {
        for (size_t r = 0; r < periods.size(); ++r) if (periods[r] == p) return (int)r;
        return -1;
    };

    /* 目标：行0(早读, period=periods[0]) × 周六(col6)、行1(第1课) × 周日(col7) */
    int aRow = rowOf(periods[0]); int aSub = 6;   /* 周六 */
    int bRow = rowOf(periods[1]); int bSub = 7;   /* 周日 */
    std::wstring a0 = CellText(g, aRow, aSub);
    std::wstring b0 = CellText(g, bRow, bSub);
    PrintW(L"原始格子 早读×周六=「" + a0 + L"」 第1课×周日=「" + b0 + L"」");
    if (a0 != L"—" || b0 != L"—") {
        printf("FAIL: 测试样本的周末目标格应为空\n");
        DestroyWindow(aw);
        return 1;
    }

    /* 1) 点科目块「语文」(palette 0) -> 点 早读×周六 */
    SendMessageW(aw, WM_COMMAND, MAKEWPARAM(1200, BN_CLICKED), 0);
    Expect(ClickCell(aw, g, aRow, aSub), L"ClickCell(早读,周六) 发送成功");
    std::wstring a1 = CellText(g, aRow, aSub);
    Expect(a1 == L"语文", L"点格子后 早读×周六=「" + a1 + L"」（期望 语文）");

    /* 2) 点科目块「英语」(palette 2) -> 点 第1课×周日 */
    SendMessageW(aw, WM_COMMAND, MAKEWPARAM(1200 + 2, BN_CLICKED), 0);
    Expect(ClickCell(aw, g, bRow, bSub), L"ClickCell(第1课,周日) 发送成功");
    std::wstring b1 = CellText(g, bRow, bSub);
    Expect(b1 == L"英语", L"点格子后 第1课×周日=「" + b1 + L"」（期望 英语）");

    /* 3) 擦除模式 -> 两格清空还原 */
    SendMessageW(aw, WM_COMMAND, MAKEWPARAM(1081, BN_CLICKED), 0);   /* IDC_TTERASE */
    Expect(ClickCell(aw, g, aRow, aSub), L"ClickCell 擦除 早读×周六");
    Expect(CellText(g, aRow, aSub) == L"—", L"擦除后 早读×周六 还原为 —");
    Expect(ClickCell(aw, g, bRow, bSub), L"ClickCell 擦除 第1课×周日");
    Expect(CellText(g, bRow, bSub) == L"—", L"擦除后 第1课×周日 还原为 —");
    DestroyWindow(aw);
    if (g_fail == 0) printf("TTGRID_TRANSPOSE_ALL_PASS\n");
    else printf("TTGRID_TRANSPOSE_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
