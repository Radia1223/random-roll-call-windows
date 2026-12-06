// 单测：科目列表的来源与同步
// A) 默认种子必须含「自习」
// B) 老师账号里分配的科目，加载后自动并入 g_data.subjects
//    （这样在「老师账号」页加科目 -> 科目块 / 选择科目菜单 / 当堂科目菜单同步）
#include "admin.h"
#include "data.h"
#include <windows.h>
#include <commctrl.h>
#include <string>
#include <vector>
#include <stdio.h>

static bool WriteSample(const std::wstring &path, const std::wstring &content)
{
    std::string u = "\xEF\xBB\xBF" + WToUtf8(content);
    FILE *f = _wfopen(path.c_str(), L"wb");
    if (!f) return false;
    fwrite(u.data(), 1, u.size(), f);
    fclose(f);
    return true;
}

static std::wstring ExeDirOf()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2 - 1);
    buf[n] = 0;
    std::wstring p = buf;
    size_t pos = p.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : p.substr(0, pos);
}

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
    std::wstring dir  = ExeDirOf();
    std::wstring path = dir + L"\\chouxuehao-data.txt";
    std::wstring bak  = dir + L"\\chouxuehao-data-subjtest.bak";
    bool hadFile = FileExists(path);
    if (hadFile) CopyFileW(path.c_str(), bak.c_str(), FALSE);

    /* ---- A) 默认种子 ---- */
    DeleteFileW(path.c_str());
    Data_Bootstrap();                       /* 无数据文件 -> 用预置默认 */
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
    WriteSample(path, sample);
    Data_Bootstrap();                       /* 加载 + Normalize */
    Expect(HasSubj(L"自习课"), L"老师账号里的「自习课」自动进入科目表");
    Expect(HasSubj(L"语文"),   L"原有科目「语文」保留");
    Expect(HasSubj(L"通用"),   L"「通用」始终存在");

    /* 还原现场 */
    DeleteFileW(path.c_str());
    if (hadFile) CopyFileW(bak.c_str(), path.c_str(), FALSE);
    DeleteFileW(bak.c_str());

    if (g_fail == 0) printf("SUBJECTS_SYNC_PASS\n");
    else printf("SUBJECTS_SYNC_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
