/* =====================================================================
   test_data.cpp —— 数据层自测（控制台，不参与正式构建）
   编译: g++ -std=c++11 -O2 test_data.cpp data.cpp -o test_data.exe
   ===================================================================== */
#include "test_scratch.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

static int g_fail = 0;
static int g_pass = 0;

static void CHECK(bool cond, const char *msg)
{
    if (cond) { ++g_pass; printf("  [ ok ] %s\n", msg); }
    else      { ++g_fail; printf("  [FAIL] %s\n", msg); }
}

static bool w_eq(const std::wstring &a, const char *asciiExpect)
{
    /* 只用于纯 ASCII 期望值 */
    return a == std::wstring(asciiExpect, asciiExpect + strlen(asciiExpect));
}

int main()
{
    SetConsoleOutputCP(CP_UTF8);

    printf("=== 抽学号浮窗 数据层自测 ===\n\n");

    /* ---------------- 1. 预置数据 ---------------- */
    printf("[1] 预置数据\n");
    TestScratch scratch;
    if (!scratch.bootstrap()) return 2;
    CHECK(g_data.students.empty(), "no built-in default roster (students empty)");
    /* 抽签逻辑测试需要名单：显式填 1~52（模拟用户导入），再统一 Normalize 一次 */
    for (int i = 1; i <= 52; ++i) g_data.students.push_back(i);
    Data_Normalize();
    CHECK(g_data.students.size() == 52, "students count == 52");
    CHECK(g_data.subjects.size() == 11, "subjects count == 11 (含自习/通用)");
    CHECK(g_data.teachers.size() == 9, "teachers count == 9");
    CHECK(g_data.slots.size() == 9, "slots count == 9 (早读 + 8 正课)");
    CHECK(g_data.timetable.size() == 5, "timetable has 5 weekdays");
    CHECK(g_data.superUser == L"admin", "super user == admin");

    /* ---------------- 2. 节次文本 ---------------- */
    printf("\n[2] 节次时间\n");
    CHECK(w_eq(SlotTimeText(1), "08:00-08:45"), "slot1 == 08:00-08:45");
    CHECK(w_eq(SlotTimeText(8), "16:45-17:30"), "slot8 == 16:45-17:30");
    CHECK(w_eq(SlotTimeText(99), ""), "slot99 == empty");

    /* ---------------- 3. 默认权重（每人 1.0） ---------------- */
    printf("\n[3] 默认权重\n");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 1.0) < 1e-9, "default weight == 1.0");
    CHECK(fabs(SubjectTotalWeight(L"语文") - 52.0) < 1e-9, "default total == 52");
    CHECK(fabs(StudentProb(L"语文", 1) - 1.0 / 52.0) < 1e-12, "default prob == 1/52");

    /* ---------------- 4. 节读写 ---------------- */
    printf("\n[4] 分节读写\n");
    std::wstring st = Data_SectionBody(L"students");
    CHECK(st.size() > 100, "section [students] non-empty");
    CHECK(st.find(L"52") != std::wstring::npos, "section contains 52");

    CHECK(!Data_UpdateSection(L"weights", L"语文 7 0.5"), "weight < 1.0 rejected");
    CHECK(!Data_UpdateSection(L"weights", L"语文 7 0"), "weight == 0 rejected");
    CHECK(Data_UpdateSection(L"weights", L"语文 36 3\r\n语文 7 1.5"),
          "Data_UpdateSection(weights) ok");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 3.0) < 1e-9, "语文/36 weight == 3");
    CHECK(fabs(SubjectWeight(L"语文", 7) - 1.5) < 1e-9, "语文/7 weight == 1.5");
    CHECK(fabs(SubjectWeight(L"语文", 1) - 1.0) < 1e-9, "语文/1 weight == 1 (default)");
    /* 50 人 x1 + 3 + 1.5 = 54.5 */
    CHECK(fabs(SubjectTotalWeight(L"语文") - 54.5) < 1e-9, "语文 total == 54.5");
    CHECK(fabs(StudentProb(L"语文", 36) - 3.0 / 54.5) < 1e-12, "语文/36 prob == 3/54.5");

    /* Data_UpdateSection 是「整节替换」语义：调用方必须提供完整内容。
       管理界面改单科权重走的是「改 g_data.weights + Data_Save()」，
       所以不会误伤其它科目 —— 见下面的 [4b]。 */
    CHECK(Data_UpdateSection(L"weights", L"数学 36 8"),
          "Data_UpdateSection(weights) 2nd ok");
    const std::vector<std::wstring> fields = SplitW(Data_SectionBody(L"weights"), L" \t\r\n");
    double parsed = 0;
    CHECK(fields.size() == 3 && fields[0] == L"数学" && fields[1] == L"36" &&
          Data_ParseWeight(fields[2], parsed) && parsed == 8.0, "整节替换后只剩数学/36 = 8");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 1.0) < 1e-9,
          "语文 被整节替换清掉（符合『整节替换』语义）");
    CHECK(fabs(SubjectWeight(L"数学", 36) - 8.0) < 1e-9, "数学/36 == 8");
    CHECK(fabs(SubjectWeight(L"数学", 1) - 1.0) < 1e-9, "数学/1 == 1");

    /* [4b] 管理界面真实保存路径：改内存里的单科权重，再整体落盘 */
    printf("\n[4b] 单科改权重（管理界面真实路径）\n");
    g_data.weights[L"语文"][36] = 3.0;
    g_data.weights[L"数学"][7]  = 1.5;
    CHECK(Data_Save(), "Data_Save ok");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 3.0) < 1e-9, "语文/36 == 3");
    CHECK(fabs(SubjectWeight(L"数学", 7) - 1.5) < 1e-9, "数学/7 == 1.5");
    CHECK(fabs(SubjectWeight(L"数学", 36) - 8.0) < 1e-9,
          "改 语文/数学 时其它已有权重没被清掉");

    /* ---------------- 5. 加权抽签（权值不得低于 1.0） ---------------- */
    printf("\n[5] 加权抽签\n");
    CHECK(Data_UpdateSection(L"weights", L"物理 36 2.5"), "set 物理/36 = 2.5");
    {
        std::set<int> eligible(g_data.students.begin(), g_data.students.end());
        for (int round = 0; round < 2; ++round) {
            std::set<int> seen;
            for (size_t pick = 0; pick < eligible.size(); ++pick) seen.insert(DrawStudent(L"物理"));
            CHECK(seen == eligible, "物理每轮恰好覆盖所有学号");
        }
        CHECK(fabs(SubjectTotalWeight(L"物理") - 53.5) < 1e-9, "物理 total == 53.5");
    }
    CHECK(Data_UpdateSection(L"weights", L"化学 36 4"), "set 化学/36 = 4");
    CHECK(fabs(StudentProb(L"化学", 36) - 4 * StudentProb(L"化学", 1)) < 1e-12,
          "化学/36 的初始抽取概率为化学/1 的四倍");

    /* ---------------- 6. 花名册 ---------------- */
    printf("\n[6] 花名册\n");
    CHECK(Data_UpdateSection(L"roster", L"36 张三\r\n7 李四"), "set roster");
    CHECK(StudentName(36) == L"张三", "name(36) == 张三");
    CHECK(StudentName(99).empty(), "name(99) empty");
    CHECK(StudentLabel(36) == L"36 张三", "label(36) == '36 张三'");
    CHECK(w_eq(StudentLabel(99), "99"), "label(99) == '99'");

    /* 逗号分隔（直接粘 CSV / Excel）也要能认；表头行自动忽略 */
    CHECK(Data_UpdateSection(L"roster", L"学号,姓名\r\n36,张三\r\n7,李四"),
          "set roster as CSV");
    CHECK(StudentName(36) == L"张三", "CSV roster: 36 -> 张三");
    CHECK(StudentName(7) == L"李四", "CSV roster: 7 -> 李四");
    CHECK(g_data.roster.size() == 2, "CSV header line ignored");

    printf("\n[7] 空课表格\n");
    g_data.slots.assign(1, TimeSlot{3, 0, 24 * 60});
    g_data.timetable.clear();
    int period = -1;
    CHECK(CurrentSubject(&period) == L"通用" && period == 3, "空格使用通用科目，但保留节次");

    /* ---------------- 7b. 节次不连续时的课表对齐 ---------------- */
    printf("\n[7b] 节次不连续时的课表对齐\n");
    CHECK(Data_UpdateSection(L"slots", L"1 08:00 08:45\r\n3 10:00 10:45"), "slots = 1,3");
    CHECK(Data_UpdateSection(L"timetable", L"1 语文 数学"), "tt tokens = 语文 数学");
    CHECK(g_data.timetable[1][1] == L"语文", "第1个 token -> period 1");
    CHECK(g_data.timetable[1][3] == L"数学", "第2个 token -> period 3（跟着节次表走，不错位）");
    CHECK(g_data.timetable[1].find(2) == g_data.timetable[1].end(),
          "period 2 不存在，没被误填");

    /* ---------------- 8. 落盘往返 ---------------- */
    printf("\n[8] 文件往返\n");
    g_data.weights[L"语文"][36] = 3.0;
    g_data.weights[L"数学"][7]  = 1.5;
    CHECK(Data_Save(), "Data_Save ok");
    {
        size_t nStu = g_data.students.size();
        std::wstring s36 = StudentName(36);
        /* 内存里清空再读回 */
        g_data.students.clear();
        g_data.roster.clear();
        g_data.weights.clear();
        CHECK(Data_Load(), "Data_Load ok");
        CHECK(g_data.students.size() == nStu, "students survived round-trip");
        CHECK(StudentName(36) == s36 && s36 == L"张三", "roster survived round-trip");
        CHECK(fabs(SubjectWeight(L"语文", 36) - 3.0) < 1e-9, "语文/36 survived round-trip");
        CHECK(fabs(SubjectWeight(L"数学", 7) - 1.5) < 1e-9, "数学/7 survived round-trip");
    }

    /* GBK 编码兜底 */
    {
        const char *g = "[super]\r\nadmin admin888\r\n\r\n[subjects]\r\n"
                        "\xce\xef\xc0\xed\r\n\xbb\xaf\xd1\xa7\r\n\xcd\xa8\xd3\xc3\r\n";
        g_dataPath = scratch.file(L"legacy-gbk.txt");
        if (!TestWriteBytes(g_dataPath, g)) return 2;
        CHECK(Data_Load(), "Data_Load(GBK) ok");
        CHECK(g_data.subjects == std::vector<std::wstring>{L"物理", L"化学", L"通用"},
              "GBK 科目及顺序均正确");
    }

    /* ---------------- 9. 固化导出 ---------------- */
    printf("\n[9] 固化导出\n");
    {
        std::wstring err;
        bool ok = Embed_ExportWithData(scratch.file(L"embedded.exe"), err, false);
        if (!ok) printf("       导出固化版失败: errlen=%d\n", (int)err.size());
        CHECK(ok, "Embed_ExportWithData(固化版) ok");
        bool okLocked = Embed_ExportWithData(scratch.file(L"fixed.exe"), err, true);
        if (!okLocked) printf("       导出固定版失败: errlen=%d\n", (int)err.size());
        CHECK(okLocked, "Embed_ExportWithData(固定版) ok");
    }

    /* ---------------- 汇总 ---------------- */
    printf("\n=============================\n");
    printf("通过 %d / 失败 %d\n", g_pass, g_fail);
    printf("=============================\n");
    return g_fail == 0 ? 0 : 1;
}
