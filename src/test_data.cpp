/* =====================================================================
   test_data.cpp —— 数据层自测（控制台，不参与正式构建）
   编译: g++ -std=c++11 -O2 test_data.cpp data.cpp -o test_data.exe
   ===================================================================== */
#include "data.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <time.h>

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
    srand((unsigned)time(NULL));

    printf("=== 抽学号浮窗 数据层自测 ===\n\n");

    /* ---------------- 1. 预置数据 ---------------- */
    printf("[1] 预置数据\n");
    Data_SeedDefaults(g_data);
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

    CHECK(Data_UpdateSection(L"weights", L"语文 36 3\r\n语文 7 0.5"),
          "Data_UpdateSection(weights) ok");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 3.0) < 1e-9, "语文/36 weight == 3");
    CHECK(fabs(SubjectWeight(L"语文", 7) - 0.5) < 1e-9, "语文/7 weight == 0.5");
    CHECK(fabs(SubjectWeight(L"语文", 1) - 1.0) < 1e-9, "语文/1 weight == 1 (default)");
    /* 50 人 x1 + 3 + 0.5 = 53.5 */
    CHECK(fabs(SubjectTotalWeight(L"语文") - 53.5) < 1e-9, "语文 total == 53.5");
    CHECK(fabs(StudentProb(L"语文", 36) - 3.0 / 53.5) < 1e-12, "语文/36 prob == 3/53.5");

    /* Data_UpdateSection 是「整节替换」语义：调用方必须提供完整内容。
       管理界面改单科权重走的是「改 g_data.weights + Data_Save()」，
       所以不会误伤其它科目 —— 见下面的 [4b]。 */
    CHECK(Data_UpdateSection(L"weights", L"数学 36 8"),
          "Data_UpdateSection(weights) 2nd ok");
    CHECK(Data_SectionBody(L"weights") == L"数学 36 8.00",
          "整节替换后 [weights] 只剩这一行");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 1.0) < 1e-9,
          "语文 被整节替换清掉（符合『整节替换』语义）");
    CHECK(fabs(SubjectWeight(L"数学", 36) - 8.0) < 1e-9, "数学/36 == 8");
    CHECK(fabs(SubjectWeight(L"数学", 1) - 1.0) < 1e-9, "数学/1 == 1");

    /* [4b] 管理界面真实保存路径：改内存里的单科权重，再整体落盘 */
    printf("\n[4b] 单科改权重（管理界面真实路径）\n");
    g_dataPath = L"_test-weights.txt";
    g_data.weights[L"语文"][36] = 3.0;
    g_data.weights[L"数学"][7]  = 0.5;
    CHECK(Data_Save(), "Data_Save ok");
    CHECK(fabs(SubjectWeight(L"语文", 36) - 3.0) < 1e-9, "语文/36 == 3");
    CHECK(fabs(SubjectWeight(L"数学", 7) - 0.5) < 1e-9, "数学/7 == 0.5");
    CHECK(fabs(SubjectWeight(L"数学", 36) - 8.0) < 1e-9,
          "改 语文/数学 时其它已有权重没被清掉");

    /* ---------------- 5. 加权抽签：权重 0 永远不中 ---------------- */
    printf("\n[5] 加权抽签\n");
    CHECK(Data_UpdateSection(L"weights", L"物理 36 0"), "set 物理/36 = 0");
    {
        bool hit = false;
        for (int i = 0; i < 60000 && !hit; ++i)
            if (DrawStudent(L"物理") == 36) hit = true;
        CHECK(!hit, "weight 0 -> never drawn (60000 draws)");
        CHECK(fabs(SubjectTotalWeight(L"物理") - 51.0) < 1e-9, "物理 total == 51");
    }

    /* 公平袋语义：权重决定「本轮里谁先被抽到」（不再改变每轮 1 次的频率）。
       #36 权重 4、#1 权重 1 -> 36 的平均轮内位置应显著靠前。 */
    CHECK(Data_UpdateSection(L"weights", L"化学 36 4"), "set 化学/36 = 4");
    {
        const int CYCLES = 1500;
        long long pos36 = 0, pos1 = 0;
        int okCycles = 0;
        for (int c = 0; c < CYCLES; ++c) {
            std::set<int> seen;               /* 模拟一整轮：52 次抽完全班 */
            bool got36 = false, got1 = false;
            for (int k = 1; k <= 52; ++k) {
                int s = DrawStudent(L"化学", &seen);
                if (s <= 0) break;
                seen.insert(s);
                if (s == 36) { pos36 += k; got36 = true; }
                if (s == 1)  { pos1  += k; got1  = true; }
            }
            if (got36 && got1 && (int)seen.size() == 52) ++okCycles;
        }
        double a36 = okCycles ? (double)pos36 / okCycles : 0.0;
        double a1  = okCycles ? (double)pos1  / okCycles : 0.0;
        printf("       平均轮内位置  36(权重4)=%.1f  1(权重1)=%.1f  (完整轮 %d)\n",
               a36, a1, okCycles);
        CHECK(okCycles == CYCLES, "each cycle draws all 52 without repeat");
        CHECK(a36 < a1 - 3.0, "weight 4 student picked earlier than weight 1");
    }

    /* 全部权重为 0 -> 不卡死 */
    CHECK(Data_UpdateSection(L"subjects", L"全零\r\n通用"), "add 全零 subject");
    {
        std::wstring body;
        for (int i = 1; i <= 52; ++i) {
            body += L"全零 " + IntToW(i) + L" 0";
            if (i < 52) body += L"\r\n";
        }
        CHECK(Data_UpdateSection(L"weights", body), "set all 全零 = 0");
        /* 注意：上面这次更新会清掉之前的其他科目权重 */
        int v = DrawStudent(L"全零");
        CHECK(v >= 1 && v <= 52, "all-zero falls back to uniform, no hang");
    }

    /* ---------------- 6. 花名册 ---------------- */
    printf("\n[6] 花名册\n");
    CHECK(Data_UpdateSection(L"roster", L"36 张三\r\n7 李四"), "set roster");
    CHECK(StudentName(36) == L"张三", "name(36) == 张三");
    CHECK(StudentName(99).empty(), "name(99) empty");
    CHECK(StudentLabel(36) == L"36 张三", "label(36) == '36 张三'");
    CHECK(w_eq(StudentLabel(99), "99"), "label(99) == '99'");

    /* 逗号分隔（直接粘 CSV / Excel）也要能认；表头行自动忽略 */
    CHECK(Data_UpdateSection(L"roster", L"36,张三\r\n7,李四\r\n学号,姓名"),
          "set roster as CSV");
    CHECK(StudentName(36) == L"张三", "CSV roster: 36 -> 张三");
    CHECK(StudentName(7) == L"李四", "CSV roster: 7 -> 李四");
    CHECK(g_data.roster.size() == 2, "CSV header line ignored");

    /* ---------------- 7. 科目锁定 ---------------- */
    printf("\n[7] 科目锁定\n");
    CHECK(Data_UpdateSection(L"state", L"locked 数学\r\nlast 通用"), "lock 数学");
    CHECK(CurrentSubject(NULL) == L"数学", "CurrentSubject == 数学 when locked");
    CHECK(Data_UpdateSection(L"state", L"locked -\r\nlast 通用"), "unlock");
    {
        std::wstring cs = CurrentSubject(NULL);
        CHECK(!cs.empty(), "CurrentSubject non-empty when unlocked");
    }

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
    g_dataPath = L"_test-data.txt";
    g_data.weights[L"语文"][36] = 3.0;
    g_data.weights[L"数学"][7]  = 0.5;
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
        CHECK(fabs(SubjectWeight(L"数学", 7) - 0.5) < 1e-9, "数学/7 survived round-trip");
    }

    /* GBK 编码兜底 */
    {
        const char *g = "[super]\r\nadmin admin888\r\n\r\n[subjects]\r\n"
                        "\xce\xef\xc0\xed\r\n\xbb\xaf\xd1\xa7\r\n\xcd\xa8\xd3\xc3\r\n";
        FILE *fp = fopen("_test-gbk.txt", "wb");
        fwrite(g, 1, strlen(g), fp);
        fclose(fp);
        g_dataPath = L"_test-gbk.txt";
        CHECK(Data_Load(), "Data_Load(GBK) ok");
        CHECK(g_data.subjects.size() == 3, "GBK: 3 subjects");
        CHECK(g_data.subjects[0] == L"物理", "GBK decoded 物理");
        CHECK(g_data.subjects[1] == L"化学", "GBK decoded 化学");
        CHECK(g_data.subjects[2] == L"通用", "GBK decoded 通用");
    }

    /* ---------------- 9. 固化导出 ---------------- */
    printf("\n[9] 固化导出\n");
    {
        std::wstring err;
        bool ok = Embed_ExportWithData(L"_test-embedded.exe", err);
        if (!ok) printf("       导出失败: errlen=%d\n", (int)err.size());
        CHECK(ok, "Embed_ExportWithData ok");
    }

    /* ---------------- 汇总 ---------------- */
    printf("\n=============================\n");
    printf("通过 %d / 失败 %d\n", g_pass, g_fail);
    printf("=============================\n");
    return g_fail == 0 ? 0 : 1;
}
