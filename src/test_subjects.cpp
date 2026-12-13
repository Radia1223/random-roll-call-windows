// 单测：科目列表的来源与同步
// A) 默认种子必须含「自习」
// B) 老师账号里分配的科目，加载后自动并入 g_data.subjects
//    （这样在「老师账号」页加科目 -> 科目块 / 选择科目菜单 / 当堂科目菜单同步）
#include "test_scratch.h"
#include <stdio.h>
static bool HasSubj(const std::wstring &s)
{
    for (size_t i = 0; i < g_data.subjects.size(); ++i)
        if (g_data.subjects[i] == s) return true;
    return false;
}

static int g_fail = 0;
static void Expect(bool ok, const std::wstring &what)
{
    char b[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, what.c_str(), -1, b, sizeof(b), NULL, NULL);
    printf("%s  %s\n", ok ? "PASS " : "FAIL ", n > 0 ? b : "");
    if (!ok) ++g_fail;
}

int main()
{
    TestScratch scratch;
    if (!scratch.bootstrap()) return 2;
    Expect(HasSubj(L"自习"),   L"默认科目含「自习」");
    Expect(HasSubj(L"通用"),   L"默认科目含「通用」");
    Expect(HasSubj(L"语文"),   L"默认科目含「语文」");

    /* ---- B) 老师账号里的科目自动并入科目表 ---- */
    std::wstring sample =
        L"# 科目来源测试\n"
        L"[super]\nadmin admin888\n\n"
        L"[students]\n1 2 3\n\n"
        L"[subjects]\n语文\n数学\n\n"
        L"[teachers]\nzixi 123456 自习老师 自习课\n\n"
        L"[slots]\n0 07:30 08:00\n1 08:00 08:45\n\n"
        L"[timetable]\n1 - 数学\n\n"
        L"[weights]\n\n[roster]\n\n"
        L"[state]\nlocked -\nlast -\nspecial 0\n";
    if (!TestWriteBytes(scratch.file(L"chouxuehao-data.txt"), "\xEF\xBB\xBF" + WToUtf8(sample)) ||
        !scratch.bootstrap()) return 2;
    Expect(HasSubj(L"自习课"), L"老师账号里的「自习课」自动进入科目表");
    Expect(HasSubj(L"语文"),   L"原有科目「语文」保留");
    Expect(HasSubj(L"通用"),   L"「通用」始终存在");

    if (g_fail == 0) printf("SUBJECTS_SYNC_PASS\n");
    else printf("SUBJECTS_SYNC_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
