// 回归测试：多框叠放（1~4 张、第 5 张淘汰最旧）+ 关闭第 3 框上方两框下落补位 + 独立计时过期 + 无裁切
#define WinMain FloatStackTestWinMain
#include "chouxuehao-float.cpp"
#undef WinMain
#include "test_scratch.h"
#include <math.h>
#include <stdio.h>

static int g_fail = 0;
static void Expect(bool ok, const char *what)
{
    printf("%s  %s\n", ok ? "PASS " : "FAIL ", what);
    if (!ok) ++g_fail;
}

static void CheckCloseThirdDropsUpperTwo(const RECT &work, bool atTop)
{
    ClosePanel();
    g_progress = 1.0;
    g_animDur = 0;
    g_winY = atTop ? (work.top + S((float)(L_BALL / 2 + 4)) - S(BallCY()))
                   : (work.top + (work.bottom - work.top) / 2 - S(BallCY()));

    int sids[4] = {0};
    for (int i = 0; i < 4; ++i) {
        StartDraw();
        g_progress = 1.0;
        g_animDur = 0;
        FinishDraw();
        sids[i] = g_result;
        g_stackAnimStart = 0;
    }

    float x0, y0, w0, h0, x1, y1, w1, h1, x3, y3, w3, h3;
    CardTargetRect(0, 4, x0, y0, w0, h0);
    CardTargetRect(1, 4, x1, y1, w1, h1);
    CardTargetRect(3, 4, x3, y3, w3, h3);
    const float botBefore = y3 + h3;

    /* 关掉从上往下数的第 3 个框（index = 2） */
    RemoveCardAt(2);
    Expect(g_cards.size() == 3 &&
           g_cards[0].sid == sids[0] && g_cards[1].sid == sids[1] && g_cards[2].sid == sids[3],
           atTop ? "[top] removing 3rd card keeps cards 1, 2, 4 in order"
                 : "[mid] removing 3rd card keeps cards 1, 2, 4 in order");
    Expect(g_stackAnimStart != 0, "removing 3rd card starts smooth drop-down transition");

    float nx0, ny0, nw0, nh0, nx1, ny1, nw1, nh1, nx2, ny2, nw2, nh2;
    CardTargetRect(0, 3, nx0, ny0, nw0, nh0);
    CardTargetRect(1, 3, nx1, ny1, nw1, nh1);
    CardTargetRect(2, 3, nx2, ny2, nw2, nh2);

    /* 核心断言：上面两张卡片（原第 1、第 2 框）必须向下移动补齐空位，底部第 4 框底边锚定不动 */
    Expect(ny0 > y0 + 10.0f && (ny0 + nh0 * 0.5f) > (y0 + h0 * 0.5f) + 10.0f,
           atTop ? "[top] 1st card drops downward to fill gap" : "[mid] 1st card drops downward to fill gap");
    Expect(ny1 > y1 + 10.0f && (ny1 + nh1 * 0.5f) > (y1 + h1 * 0.5f) + 10.0f,
           atTop ? "[top] 2nd card drops downward to fill gap" : "[mid] 2nd card drops downward to fill gap");
    Expect(fabsf((ny2 + nh2) - botBefore) < 0.5f,
           atTop ? "[top] 4th card stays bottom-anchored" : "[mid] 4th card stays bottom-anchored");
    Expect(ny0 + nh0 < ny1 && ny1 + nh1 < ny2, "remaining 3 cards do not overlap");
    Expect(ny2 + nh2 <= (float)g_H + 0.5f, "remaining 3 cards stay inside window bounds");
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

    /* 1) 4 框关掉第 3 框：在屏幕中部和屏幕最顶端均验证上面两框下落补齐空位 */
    CheckCloseThirdDropsUpperTwo(work, false);
    CheckCloseThirdDropsUpperTwo(work, true);

    /* 2) 连续抽取 5 次：第 5 张淘汰最旧卡片，同时历史速览保留全部 */
    ClosePanel();
    g_history.clear();
    g_winY = work.top + (work.bottom - work.top) / 2 - S(BallCY());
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
    Expect(g_cards.size() == 4 &&
           g_cards[0].sid == drawnIds[1] && g_cards[1].sid == drawnIds[2] &&
           g_cards[2].sid == drawnIds[3] && g_cards[3].sid == drawnIds[4],
           "5th draw evicts oldest card and keeps newest 4 in order");
    Expect(g_history.size() == 5, "evicted 1st draw is still preserved in history quick-view");

    /* 3) 独立计时验证：给 4 张卡片错开 finishTime，仅移除已到期卡片，余下卡片计时不变 */
    const DWORD now = GetTickCount();
    g_cards[0].finishTime = now - 12000; /* 已到期 */
    g_cards[1].finishTime = now - 6000;  /* 剩余 4s */
    g_cards[2].finishTime = now - 11000; /* 已到期 */
    g_cards[3].finishTime = now - 2000;  /* 剩余 8s */
    const DWORD keep1 = g_cards[1].finishTime;
    const DWORD keep3 = g_cards[3].finishTime;
    const int sid1 = g_cards[1].sid, sid3 = g_cards[3].sid;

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

    if (g_fail == 0) printf("STACK_CARDS_ALL_PASS\n");
    else printf("STACK_CARDS_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
