// V3.1.0 单测：使用偏好 [prefs] 段（按科目收起为边缘把手）
//  A) HiddenSubjectsApply 正确解析合法科目、忽略注释/空行
//  B) 非法科目名（含空格 / 制表 / 方括号，可能注入别的段）被过滤
//  C) HiddenSubjectsBody -> Apply 往返一致
//  D) 序列化文本里 [prefs] 段出现且包含已勾选科目；Data_Load 能读回
#include "admin.h"
#include "data.h"
#include <windows.h>
#include <string>
#include <stdio.h>

static int g_fail = 0;
static void Expect(bool ok, const wchar_t *what)
{
    char b[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, what, -1, b, sizeof(b), NULL, NULL);
    printf("%s  %s\n", ok ? "PASS " : "FAIL ", n > 0 ? b : "");
    if (!ok) ++g_fail;
}
static bool Has(const std::wstring &s)
{
    return g_data.hiddenSubjects.find(s) != g_data.hiddenSubjects.end();
}

int main()
{
    /* 用独立临时文件隔离，绝不碰真实 chouxuehao-data.txt */
    std::wstring dir = L"D:\\WorkBuddy\\Claw\\chouxuehao-float\\src";
    std::wstring tmp = dir + L"\\_test-prefs-data.txt";
    DeleteFileW(tmp.c_str());
    g_dataPath = tmp;

    /* ---- A) 合法科目 + 注释 + 空行 ---- */
    bool ok = HiddenSubjectsApply(L"数学\n语文\n# 这是注释\n英语\n\n物理\n");
    Expect(ok, L"应用合法偏好返回成功");
    Expect(g_data.hiddenSubjects.size() == 4, L"合法科目数=4（注释/空行忽略）");
    Expect(Has(L"数学") && Has(L"语文") && Has(L"英语") && Has(L"物理"),
           L"四个科目都被记住");

    /* ---- B) 非法科目名被过滤，防止注入其它段 ---- */
    ok = HiddenSubjectsApply(L"[super]\n数学\n坏 科目\n坏\t科目\n语文\n");
    Expect(ok, L"含非法项的应用仍返回成功");
    Expect(g_data.hiddenSubjects.size() == 2, L"非法项被过滤，只剩 数学+语文");
    Expect(!Has(L"[super]") && !Has(L"坏 科目") && !Has(L"坏\t科目"),
           L"段名/带空格/带Tab的项都未进入集合");

    /* ---- C) Body <-> Apply 往返 ---- */
    HiddenSubjectsApply(L"化学\n生物\n");
    std::wstring body = HiddenSubjectsBody();
    g_data.hiddenSubjects.clear();
    HiddenSubjectsApply(body);
    Expect(g_data.hiddenSubjects.size() == 2 && Has(L"化学") && Has(L"生物"),
           L"HiddenSubjectsBody -> Apply 往返一致");

    /* ---- D) 落盘后重新加载，[prefs] 段能读回 ---- */
    HiddenSubjectsApply(L"历史\n地理\n");
    Expect(Data_Load(), L"从临时文件重新加载成功");
    Expect(g_data.hiddenSubjects.size() == 2 && Has(L"历史") && Has(L"地理"),
           L"[prefs] 段落盘后 Data_Load 读回一致");

    DeleteFileW(tmp.c_str());
    DeleteFileW((tmp + L".bak").c_str());

    if (g_fail == 0) printf("PREFS_PASS\n");
    else printf("PREFS_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
