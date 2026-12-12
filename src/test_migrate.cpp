// 单测：旧「1 基节次」数据加载时一次性迁移为「0 基（period 0 = 早读）」。
// 在独立目录加载旧格式，插入早读并保留各节原编号。
#include "test_scratch.h"
#include <stdio.h>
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
    if (!scratch.ready()) return 2;
    const std::wstring path = scratch.file(L"chouxuehao-data.txt");

    std::wstring sample =
        L"# 迁移测试样本（1 基）\n"
        L"[super]\nadmin admin888\n\n"
        L"[students]\n1 2 3\n\n"
        L"[subjects]\n语文\n数学\n英语\n早读课\n物理\n化学\n\n"
        L"[slots]\n1 08:00 08:45\n2 08:55 09:40\n3 10:00 10:45\n\n"
        L"[timetable]\n"
        L"1 早读课 数学 英语\n"
        L"2 语文 物理 化学\n"
        L"3 - - -\n\n"
        L"[weights]\n\n[roster]\n\n"
        L"[state]\nlocked -\nlast -\nspecial 0\n";
    if (!TestWriteBytes(path, "\xEF\xBB\xBF" + WToUtf8(sample)) || !scratch.bootstrap()) return 2;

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

    Expect(Data_Load() && !g_data.slots.empty() && g_data.slots.front().period == 0 &&
           g_data.timetable[1][3] == L"英语", L"重新加载后保留早读和原第3节");

    if (g_fail == 0) printf("MIGRATE_0BASED_PASS\n");
    else printf("MIGRATE_0BASED_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
