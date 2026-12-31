// 单测：抽奖模式独立权重、独立已抽轮次，以及 lottery 管理员登录与管理隔离
#include "admin.h"
#include "test_scratch.h"
#include <commctrl.h>
#include <math.h>
#include <set>
#include <stdio.h>

static int g_fail = 0;
static void Expect(bool ok, const char *what)
{
    printf("%s  %s\n", ok ? "PASS " : "FAIL ", what);
    if (!ok) ++g_fail;
}

int main()
{
    TestScratch scratch;
    TestUserHive hive;
    if (!hive.ready() || !scratch.bootstrap()) return 2;

    Expect(g_data.lotteryUser == L"lottery", "default lottery admin user == lottery");
    Expect(g_data.lotteryPass == L"LOTTERYmanagement", "default lottery admin pass == LOTTERYmanagement");
    Expect(Data_UpdateSection(L"students", L"1 2 3 4"), "set students 1..4");

    /* 课堂权重改动不应影响抽奖模式权重（默认全员 1.0），且权值不得低于 1.0 */
    Expect(!Data_UpdateSection(L"weights", L"数学 2 0.5"), "classroom weight < 1 rejected");
    Expect(!Data_UpdateSection(L"lottery_weights", L"4 0"), "lottery weight == 0 rejected");
    Expect(Data_UpdateSection(L"weights", L"数学 1 5\n数学 2 2"), "set classroom math weights");
    Expect(fabs(LotteryWeight(1) - 1.0) < 1e-9 && fabs(LotteryWeight(2) - 1.0) < 1e-9,
           "lottery weights remain 1.0 regardless of classroom weights");
    Expect(fabs(LotteryProb(1) - 0.25) < 1e-12, "lottery default prob == 1/4");

    /* 抽奖权重独立于课堂，每轮覆盖全部学生 */
    Expect(Data_UpdateSection(L"lottery_weights", L"1 4\n4 2"), "set lottery weights 1->4, 4->2");
    const std::set<int> eligible{1, 2, 3, 4};
    int mathFirst = DrawStudent(L"数学", NULL);
    Expect(mathFirst >= 1 && mathFirst <= 4, "classroom draw works");
    for (int round = 0; round < 2; ++round) {
        std::set<int> seen;
        for (size_t i = 0; i < eligible.size(); ++i) seen.insert(DrawLotteryStudent(NULL));
        Expect(seen == eligible, "lottery fair-bag covers all candidates");
    }

    /* 连抽 N 人：单批内无重复、跨轮衔接正常、超过可用人数时不重复 */
    Data_ResetDraws();
    {
        std::vector<int> b1 = DrawStudentsBatch(L"数学", 2, false);
        Expect(b1.size() == 2 && b1[0] != b1[1], "classroom batch draw of 2 returns 2 distinct students");
        std::vector<int> b2 = DrawStudentsBatch(L"数学", 2, false);
        Expect(b2.size() == 2 && b2[0] != b2[1], "second classroom batch draw returns 2 distinct students");
        std::vector<int> lb = DrawStudentsBatch(L"通用", 6, true);
        Expect(lb.size() == 4, "lottery batch draw caps at 4 students without duplicates");
        std::set<int> lset(lb.begin(), lb.end());
        Expect(lset == eligible, "lottery batch draw contains exact eligible set");
    }

    /* 落盘与重新加载往返 */
    Expect(Data_Save(), "Data_Save with lottery sections");
    g_data.lotteryWeights.clear();
    Expect(Data_Load(), "Data_Load round-trip");
    Expect(fabs(LotteryWeight(1) - 4.0) < 1e-9 && fabs(LotteryWeight(4) - 2.0) < 1e-9,
           "lottery weights survived Data_Save / Data_Load");

    /* UI 验证：lottery 账号登录仅开放抽奖加权，且隔离课堂页签 */
    Admin_Open(NULL);
    HWND w = Admin_Hwnd();
    if (!w) { printf("FAIL: admin window failed\n"); return 2; }
    SetWindowTextW(GetDlgItem(w, 1001), L"lottery");
    SetWindowTextW(GetDlgItem(w, 1002), L"LOTTERYmanagement");
    SendMessageW(w, WM_COMMAND, MAKEWPARAM(1003, BN_CLICKED), 0);
    Expect((GetWindowLongPtrW(GetDlgItem(w, 1040), GWL_STYLE) & WS_VISIBLE) != 0,
           "lottery login enters weight list view");
    Expect((GetWindowLongPtrW(GetDlgItem(w, 1021), GWL_STYLE) & WS_VISIBLE) == 0,
           "lottery admin cannot access classroom tabs");
    Expect((GetWindowLongPtrW(GetDlgItem(w, 1046), GWL_STYLE) & WS_VISIBLE) != 0,
           "lottery reset-draw button visible");
    DestroyWindow(w);

    if (g_fail == 0) printf("LOTTERY_ALL_PASS\n");
    else printf("LOTTERY_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
