// 单测：旧「1 基节次」数据加载时一次性迁移为「0 基（period 0 = 早读）」。
// 流程：备份 exe 目录下现有数据文件 -> 写入 1 基样本 -> Data_Bootstrap 加载+迁移+落盘
// -> 断言 slots[0].period==0 且 原 period1 的科目落到 period0 -> 还原现场。
#include "admin.h"
#include "data.h"
#include <windows.h>
#include <commctrl.h>
#include <string>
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
    std::wstring dir = ExeDirOf();
    std::wstring path = dir + L"\\chouxuehao-data.txt";
    std::wstring bak  = dir + L"\\chouxuehao-data-migtest.bak";

    bool hadFile = FileExists(path);
    if (hadFile) CopyFileW(path.c_str(), bak.c_str(), FALSE);

    std::wstring sample =
        L"# 迁移测试样本（1 基）\n"
        L"[super]\nadmin admin888\n\n"
        L"[students]\n1 2 3\n\n"
        L"[subjects]\n语文\n数学\n英语\n\n"
        L"[slots]\n1 08:00 08:45\n2 08:55 09:40\n3 10:00 10:45\n\n"
        L"[timetable]\n"
        L"1 早读课 数学 英语\n"
        L"2 语文 物理 化学\n"
        L"3 - - -\n\n"
        L"[weights]\n\n[roster]\n\n"
        L"[state]\nlocked -\nlast -\nspecial 0\n";
    if (!WriteSample(path, sample)) { printf("FAIL: cannot write sample\n"); return 2; }

    Data_Bootstrap();   /* 加载 + 迁移 + 落盘 */

    Expect(g_data.slots.size() == 4, L"slots 由 3 节变为 4 节（额外新增早读）");
    Expect(!g_data.slots.empty() && g_data.slots[0].period == 0, L"slots[0].period == 0（早读排最前）");
    Expect(!g_data.slots.empty() && g_data.slots[0].endMin == 480
           && g_data.slots[0].startMin == 450, L"早读时间 07:30-08:00（紧贴原第1节之前）");
    Expect(PeriodLabel(0)  == L"早读",   L"PeriodLabel(0) == 早读");
    Expect(PeriodLabel(10) == L"晚自习", L"PeriodLabel(10) == 晚自习");
    Expect(PeriodLabel(1)  == L"第1节",  L"PeriodLabel(1) == 第1节");
    /* 关键：插入而非平移——原有节次保持原编号不动 */
    Expect(g_data.timetable[1][1] == L"早读课", L"周一 period1 仍是原第1节「早读课」（未被平移）");
    Expect(g_data.timetable[1][2] == L"数学",   L"周一 period2 = 数学");
    Expect(g_data.timetable[1][3] == L"英语",   L"周一 period3 = 英语");
    Expect(g_data.timetable[2][1] == L"语文",   L"周二 period1 = 语文");
    Expect(g_data.timetable[1].count(0) == 0,   L"周一 period0（早读）为空待填");

    /* 还原现场 */
    DeleteFileW(path.c_str());
    if (hadFile) CopyFileW(bak.c_str(), path.c_str(), FALSE);
    DeleteFileW(bak.c_str());

    if (g_fail == 0) printf("MIGRATE_0BASED_PASS\n");
    else printf("MIGRATE_0BASED_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
