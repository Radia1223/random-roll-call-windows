#define WinMain FloatAppWinMain
#include "chouxuehao-float.cpp"
#undef WinMain

static bool CheckDrag(const RECT &work, bool right, int centerY)
{
    /* 手动收起不查询科目；再次刷新也应保持收起。 */
    if (!RefreshCollapse() || !g_collapsed) return false;
    if (RefreshCollapse() || !g_collapsed) return false;

    /* 与鼠标拖动时一样，先移动球心，再更新贴边方向。 */
    g_winX = (right ? work.right - 1 : work.left) - S(BallCX());
    g_winY = centerY - S(BallCY());
    UpdateFlip();
    if (!g_collapsed || g_flip != right) return false;
    const int handleX = g_winX, handleY = g_winY;

    const BallPosition saved = PositionToSave();
    if (!g_collapsed || g_flip != right || g_winX != handleX || g_winY != handleY) return false;
    if (saved.y != handleY || saved.flip != right) return false;
    if (right && saved.x + g_W != work.right) return false;
    if (!right && saved.x != work.left) return false;

    /* 直接展开与加载保存坐标后夹取，结果应一致。 */
    RestoreBallFromEdge();
    if (g_collapsed || g_flip != right) return false;
    const BallPosition opened = PositionToSave();
    if (opened.x != g_winX || opened.y != g_winY || opened.flip != right) return false;
    g_winX = saved.x;
    g_winY = saved.y;
    g_flip = saved.flip;
    ClampPos();
    return g_winX == opened.x && g_winY == opened.y && g_flip == opened.flip;
}

int main()
{
    g_scale = 1.0f;
    g_W = S((float)L_W);
    g_H = S((float)L_HWIN);
    const POINT origin = {0, 0};
    const RECT work = WorkAreaAt(origin);
    g_flip = false;
    g_winX = work.left;
    g_winY = work.top + (work.bottom - work.top) / 2 - S(BallCY());
    g_manualCollapsed = true;

    /* 同侧上下拖动、跨侧拖动，均在收起态取保存位置。 */
    if (!CheckDrag(work, false, work.bottom - 1)) return 1;
    if (!CheckDrag(work, true, work.top)) return 2;
    if (!CheckDrag(work, true, work.bottom - 1)) return 3;
    if (!CheckDrag(work, false, work.top)) return 4;

    /* 抽奖大窗仍保存进入大窗前的位置。 */
    g_big = true;
    g_winXSave = g_winX + 1;
    g_winYSave = g_winY - 1;
    const BallPosition big = PositionToSave();
    if (big.x != g_winXSave || big.y != g_winYSave || big.flip != g_flip) return 5;
    return 0;
}
