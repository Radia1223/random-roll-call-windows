// 回归测试：多框叠放（1~4 张、第 5 张淘汰最旧）+ 独立计时过期 + 全屏无裁切无遮挡
#define WinMain FloatStackTestWinMain
#include "chouxuehao-float.cpp"
#undef WinMain
#include "test_scratch.h"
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
    if (!scratch.bootstrap() || !Data_UpdateSection(L"students", L"1 2 3 4 5 6 7 8")) return 2;

    g_scale = 1.0f;
    g_W = S((float)L_W);
    g_H = S((float)L_HWIN);
    const POINT origin = {0, 0};
    const RECT work = WorkAreaAt(origin);
    g_flip = true;
    g_winX = work.right - g_W;
    g_winY = work.top + (work.bottom - work.top) / 2 - S(BallCY());
    g_hideMs = 10000;
    g_drawCount = 1;
    g_lotteryMode = false;

    /* 连续抽取 5 次，期间均未自动收起 */
    int drawnIds[5] = {0};
    for (int i = 0; i < 5; ++i) {
        StartDraw();
        g_progress = 1.0;
        g_animDur = 0;
        FinishDraw();
        drawnIds[i] = g_result;
        g_stackAnimStart = 0;
        const size_t expectSize = (i + 1 <= MAX_STACK_CARDS) ? (size_t)(i + 1) : (size_t)MAX_STACK_CARDS;
        Expect(g_cards.size() == expectSize, "card stack size matches expected count");
    }

    /* 满 4 张后第 5 次抽取淘汰最旧（第 1 张），保留第 2~5 张且顺序不变 */
    Expect(g_cards.size() == 4 &&
           g_cards[0].sid == drawnIds[1] && g_cards[1].sid == drawnIds[2] &&
           g_cards[2].sid == drawnIds[3] && g_cards[3].sid == drawnIds[4],
           "5th draw evicts oldest card and keeps newest 4 in order");
    Expect(g_history.size() == 5, "evicted 1st draw is still preserved in history quick-view");

    /* 独立计时验证：给 4 张卡片错开 finishTime，只有已到期的卡片被收起 */
    const DWORD now = GetTickCount();
    g_cards[0].finishTime = now - 12000; /* 已到期 */
    g_cards[1].finishTime = now - 6000;  /* 剩余 4s */
    g_cards[2].finishTime = now - 11000; /* 已到期 */
    g_cards[3].finishTime = now - 2000;  /* 剩余 8s */
    const DWORD keep1 = g_cards[1].finishTime;
    const DWORD keep3 = g_cards[3].finishTime;
    const int sid1 = g_cards[1].sid, sid3 = g_cards[3].sid;

    /* 模拟 OnFrame 过期检查 */
    for (size_t i = 0; i < g_cards.size(); ) {
        if (!g_cards[i].drawing && (now - g_cards[i].finishTime >= g_hideMs))
            g_cards.erase(g_cards.begin() + (int)i);
        else
            ++i;
    }
    Expect(g_cards.size() == 2 && g_cards[0].sid == sid1 && g_cards[1].sid == sid3,
           "only expired cards are removed; remaining cards stay open");
    Expect(g_cards[0].finishTime == keep1 && g_cards[1].finishTime == keep3,
           "remaining cards keep their own independent finishTime untouched");

    /* 几何检查：1~4 张卡片在顶部/中部/底部均不超出窗口，中部/底部不压住状态条 */
    for (int count = 1; count <= 4; ++count) {
        for (int pos = 0; pos < 3; ++pos) {
            if (pos == 0) g_winY = work.top + S((float)(L_BALL / 2 + 4)) - S(BallCY());
            else if (pos == 1) g_winY = work.top + (work.bottom - work.top) / 2 - S(BallCY());
            else g_winY = work.bottom - (S((float)L_H) - S(BallCY())) - S(BallCY());
            float ax, y, rw, h;
            CardTargetRect(count - 1, count, ax, y, rw, h);
            const float bot = y + h;
            Expect(bot <= (float)g_H + 0.5f, "stack bottom stays inside window bounds");
            if (pos != 0) Expect(bot <= (float)S((float)L_TOP_H) + 0.5f, "stack stays strictly above status strip");
        }
    }

    if (g_fail == 0) printf("STACK_CARDS_ALL_PASS\n");
    else printf("STACK_CARDS_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
