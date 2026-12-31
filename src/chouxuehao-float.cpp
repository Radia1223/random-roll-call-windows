/* =====================================================================
   抽学号 浮窗版 (Windows, 单 exe)
   基于 OTHER/抽学号！！！.cpp 修改：
     - 改造为置顶、可拖动、触摸友好的球形浮窗 + 滑出式结果面板
     - 按本机时间自动匹配课表科目，抽签按该科目下的「概率倍数」加权
     - 管理员 / 老师账号登录后可调加权；平时抽学号不需要登录
     - 数据存在 exe 同目录的 chouxuehao-data.txt，也能一键固化进 exe
   模块划分：
     chouxuehao-float.cpp  浮窗主窗口（绘制 / 抽签 / 交互）
     data.cpp              数据模型、文本持久化、加权抽签、课表匹配、固化导出
     admin.cpp             登录 + 管理界面
   ===================================================================== */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <time.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <string>
#include <vector>

#include "data.h"
#include "admin.h"


/* ---------------------------------------------------------------------
   TDM-GCC 4.8.1 自带的 MinGW-w64 头文件缺 DwmFlush 的声明
   （dwmapi.h 里只有注释提到，没真声明）。这里自己补上。
   C++ 里重复声明同原型的函数是合法的，换成新版 SDK 也不会冲突。
   注：SetProcessDPIAware 在这套工具链的 user32 导入库里**根本没有符号**，
      所以改用运行时 GetProcAddress，见下面 EnableDPIAwareness()。
   --------------------------------------------------------------------- */
extern "C" {
    HRESULT WINAPI DwmFlush(void);
}

using namespace Gdiplus;

/* ---------------------------------------------------------------------
   1) 学号表已移到 data.cpp（仅存档）；抽签基数完全来自数据文件的名单
      （无内置默认），再按当前科目的权重倍数抽取，见 data.cpp 的 DrawStudent()。
   --------------------------------------------------------------------- */

/* ---------------------------------------------------------------------
   2) 尺寸（逻辑像素，运行时按 DPI 缩放）
      L_TOP_H 是「球 + 面板」区域的高度，下面再挂一条常驻的科目状态条。
   --------------------------------------------------------------------- */
#define L_BALL      72
#define L_PANEL_W  240
#define L_PANEL_H  134
#define L_GAP        4      /* 球与面板之间的间隙（越小越贴近） */
#define L_TOP_H    148
#define L_STRIP_H   32
/* 球两侧的对称余量：状态条以球心为轴展开，不会被窗口边缘单侧推偏 */
#define L_BALL_PAD  36
/* 球贴上缘时面板需要整体下移，窗口要多留这段高度（透明区），否则面板底部被裁（兼顾双框模式） */
#define L_PANEL_PAD     64
#define L_PANEL_W_DUAL 204
#define L_PANEL_H_DUAL  82
#define L_DUAL_GAP       6
#define DUAL_ANIM_MS   180
#define L_W        (L_BALL_PAD * 2 + L_BALL + L_GAP + L_PANEL_W)
#define L_H        (L_TOP_H + L_STRIP_H)              /* 球 + 状态条的实际占用高度 */
#define L_HWIN     (L_H + L_PANEL_PAD)                /* 窗口高度（含面板避让余量） */

/* ---------------------------------------------------------------------
   3) 全局状态
   --------------------------------------------------------------------- */
static HWND        g_hwnd   = NULL;
static HDC         g_memDC  = NULL;
static HBITMAP     g_hbmp   = NULL;
static HBITMAP     g_oldBmp = NULL;   /* g_memDC 里被替换下来的原位图，换出来才能安全删除 */
static Bitmap     *g_bmp    = NULL;   /* PARGB 渲染位图 */
static void       *g_bits   = NULL;   /* DIB 像素内存 */
static int         g_W = 0, g_H = 0;
static float       g_scale  = 1.0f;

static double      g_progress = 0.0;      /* 0=收起 1=展开 */
static int         g_target   = 0;
static bool        g_drawing  = false;
static int         g_result   = -1;
static std::wstring g_resultSubject, g_resultCaption;
static int          g_resultDate = 0;
/* 双框模式：上次结果未自动收起时再点抽人，旧框上移且双框缩小同时显示 */
static int          g_prevResult     = -1;
static std::wstring g_prevSubject, g_prevCaption;
static int          g_prevDate       = 0;
static bool         g_dualPanel      = false;
static DWORD        g_dualAnimStart  = 0;
static bool         g_pressPrevWrong = false, g_pressPrevClose = false;
static float       g_spin      = 0.0f;
static DWORD       g_drawStart = 0;   /* 本次抽取开始时刻 */
static DWORD       g_resultTime= 0;   /* 结果显示时刻，用于自动收起 */
static DWORD       g_lastTop   = 0;   /* 上次重申置顶的时刻 */

/* 当前科目（每秒按本机时间重算一次） */
static std::wstring g_curSubject = L"通用";
static int          g_curPeriod  = 0;
static int          g_curDate = 0;
static DWORD        g_lastClock  = 0;
static std::wstring g_stripKey;       /* 状态条缓存的内容，变了才重绘 */

/* 特殊模式 / 抽奖模式 / 一课内不重复 */
static bool        g_specialActive = false;   /* 特殊模式是否激活（手动或周日下午） */
/* 「当堂科目」临时覆盖：只作用于当前这一节，进入下一节自动失效、恢复课表。
   纯内存，不写数据文件，重启即无。 */
static std::wstring g_tempSubject;
struct LessonBinding {
    int date, period, startMin, endMin, validFromMin;
};
static LessonBinding g_tempSlot = {};
static bool        g_lotteryMode   = false;   /* 抽奖模式开关 */
static int         g_lotteryAnim   = 0;       /* 0=关 1=进行中 */
static DWORD       g_lotteryStart  = 0;
static DWORD       g_lastFrame     = 0;       /* 粒子动画 dt 用 */
static bool        g_big           = false;   /* 是否处于抽奖大窗 */

/* V3.1.0 使用偏好：某些科目上课时把浮窗收成屏幕边缘的 ">" 把手。
   g_collapsed        当前是否处于收起态（只画把手）
   g_collapseForced   本节内用户点开过把手，强制保持展开，到下一节自动失效
   g_collapsePeriod   强制展开所绑定的节次（用它判断是否换节） */
static bool        g_collapsed       = false;
static bool        g_collapseForced  = false;
static int         g_collapsePeriod  = -1;
static int         g_collapseDate    = 0;
/* 用户在右键菜单里手动点了「收起浮窗」：跨节保持收起，直到手动展开或重启。
   优先级高于按科目的自动判定（自动判定见 RefreshCollapse）。 */
static bool        g_manualCollapsed = false;
struct BallPosition { int x, y; bool flip; };

/* 抽奖粒子 */
struct Confetti { float x, y, vx, vy, rot, vr, s; BYTE r, g, b; };
struct Burst   { float x, y, t0; BYTE r, g, b; };
static std::vector<Confetti> g_conf;
static std::vector<Burst>    g_bursts;

/* 抽签后焦点归还：记住点球前的前台窗口（PPT / 希沃等），抽完把焦点还给它。
   g_focusRestore 仅记录"外部程序窗口"，自身窗口/管理窗/输入框一律不记。
   g_lastExternalFg 是持续维护的"最近一次外部前台窗口"后备：万一某些 Windows
   版本在点球瞬间已把浮窗提为前台，点球时取不到外部窗口，就用这个后备。 */
static HWND        g_focusRestore   = NULL;
static HWND        g_lastExternalFg = NULL;

static int         g_winX = 0, g_winY = 0;
static int         g_winXSave = 0, g_winYSave = 0;   /* 抽奖大窗前的浮窗位置 */
static bool        g_mouseDown = false, g_dragging = false, g_downBall = false, g_downPanel = false;
static bool        g_pressWrong = false, g_pressClose = false;   /* 按下态（点击感） */
static POINT       g_ptDown = {0,0};
static POINT       g_dragBallStart = {0,0};

static Font       *g_fontBig = NULL;
static Font       *g_fontSmall = NULL;
static Font       *g_fontBall = NULL;
static Font       *g_fontTiny = NULL;
static Font       *g_fontName = NULL;     /* 抽中姓名：更大更醒目 */
static Font       *g_fontGiant = NULL;      /* 抽奖大窗：抽中学号 */
static Font       *g_fontGiantGlow = NULL;  /* 抽奖大窗：学号光晕（更大更淡） */
static Font       *g_fontDualNum  = NULL;   /* 双框：学号 */
static Font       *g_fontDualName = NULL;   /* 双框：姓名 */
static Font       *g_fontDualTiny = NULL;   /* 双框：顶部标题/按钮 */
static FontFamily *g_family = NULL;

#define SPIN_STEP     0.16f
#define DRAW_MS       1000      /* 对应原 sleep(1) */
#define AUTO_HIDE_MS  300000    /* 结果显示后自动收起的默认时长（5 分钟），可由右键菜单修改 */
#define TAP_SLOP      14        /* 判定为拖动的位移阈值（逻辑像素） */
#define TOPMOST_MS    500       /* 周期性重申置顶的间隔（毫秒） */
#define LOTTERY_SEC   5.0f      /* 抽奖动画总时长（秒） */
#define WRONG_STEP    1.0       /* 答错每次 + 权重 */
#define WRONG_CAP     8.0       /* 答错权重封顶（不能太高） */
static const float BIG_W = 560.0f, BIG_H = 460.0f;  /* 抽奖大窗逻辑尺寸 */

static DWORD       g_hideMs = AUTO_HIDE_MS;         /* 面板结果停留时长（0=不自动收起），右键菜单可改 */

/* 「面板停留时间」输入框（右键菜单弹出）的窗口/控件句柄。
   放在这里是因为 KeepOnTop() 要判断“输入框还开着就不要再抢置顶”。 */
static HWND        g_timeDlg  = NULL;
static HWND        g_timeEdit = NULL;

/* 逻辑像素 -> 物理像素。用 floorf(+0.5) 而不是 (int)(+0.5)：
   后者对负值是向零截断，S(-3.7f) 会得到 -3，与正值的四舍五入不对称。 */
static inline int S(float v) { return (int)floorf(v * g_scale + 0.5f); }
static inline double easeOut(double p) { double q = 1.0 - p; return 1.0 - q*q*q; }

/* ---------------------------------------------------------------------
   面板滑动动画：时间驱动（不是每帧固定步进）
   原来 g_progress += STEP 是「按帧」推进，帧率一抖动画节奏就乱、还会拖长；
   改成按真实经过时间算进度，弹出/收起固定 190ms，帧率高低都不影响手感。
   --------------------------------------------------------------------- */
#define PANEL_ANIM_MS 190
static DWORD  g_animStart = 0;      /* 动画起始时刻 */
static double g_animFrom  = 0.0;    /* 起始进度 */
static int    g_animDur   = 0;      /* 时长（毫秒），0 = 没有动画在跑 */
static bool   g_syncFrame = false;  /* 下一帧强制等 DWM 合成（动画收尾用） */

static void SetPanelTarget(int t)
{
    if (g_target == t && (g_animDur > 0 || g_progress == (double)t)) return;   /* 方向没变且已在跑/已到位 */
    g_target    = t;
    g_animFrom  = g_progress;
    g_animStart = GetTickCount();
    g_animDur   = PANEL_ANIM_MS;
}

/* 提高系统定时器精度到 1ms：否则 MsgWaitForMultipleObjects(16) 会被系统时钟
   粒度（默认 15.6ms）拉长到 ~31ms，动画只有一半帧率、肉眼可见地一顿一顿。
   winmm 用动态加载，省得改构建脚本的链接参数。 */
static HMODULE g_winmm = NULL;
static void TimerPrecision(bool on)
{
    if (!g_winmm) g_winmm = LoadLibraryW(L"winmm.dll");
    if (!g_winmm) return;
    typedef UINT (WINAPI *PFNPERIOD)(UINT);
    PFNPERIOD f = (PFNPERIOD)GetProcAddress(g_winmm, on ? "timeBeginPeriod" : "timeEndPeriod");
    if (f) f(1);
    /* 关掉精度请求时顺手把模块卸了，别留一个只加载不释放的句柄 */
    if (!on) { FreeLibrary(g_winmm); g_winmm = NULL; }
}

/* ---------------------------------------------------------------------
   4) 绘制
   --------------------------------------------------------------------- */
static void GetRoundRect(GraphicsPath &path, const RectF &r, float radius)
{
    float d = radius * 2.0f;
    if (d > r.Width)  d = r.Width;
    if (d > r.Height) d = r.Height;
    path.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    path.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
    path.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
    path.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

/* 球的竖直中心：贴向下方状态条，缩小球与状态条之间的空隙 */
static inline float BallCY() { return (float)L_TOP_H - (float)L_BALL / 2.0f - 10.0f; }

/* ---------------------------------------------------------------------
   面板滑出方向（g_flip）：
     false = 面板在球右侧（球贴窗口左缘）—— 球在屏幕左半边时用
     true  = 面板在球左侧（球贴窗口右缘）—— 球在屏幕右半边时用
   换向时把窗口平移 (L_PANEL_W + L_GAP)，球在屏幕上原地不动。
   点「抽」或拖动时，按球心所在显示器的工作区决定方向；透明余量允许越界。
   --------------------------------------------------------------------- */
static bool g_flip = false;

static inline float BallCX()
{
    return g_flip ? (float)(L_W) - (float)(L_BALL_PAD + L_BALL / 2)
                  : (float)(L_BALL_PAD + L_BALL / 2);
}

static void ClampPos();

static POINT BallScreenPoint()
{
    const int originX = g_big ? g_winXSave : g_winX;
    const int originY = g_big ? g_winYSave : g_winY;
    const int offsetX = S(BallCX()), offsetY = S(BallCY());
    POINT point = { originX > LONG_MAX - offsetX ? LONG_MAX : originX + offsetX,
                    originY > LONG_MAX - offsetY ? LONG_MAX : originY + offsetY };
    return point;
}

static RECT WorkAreaAt(POINT point)
{
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &info))
        return IsRectEmpty(&info.rcWork) ? info.rcMonitor : info.rcWork;
    RECT primary;
    if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &primary, 0)) return primary;
    RECT screen = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    return screen;
}

static bool OnRightHalf(int centerX, const RECT &work)
{
    return centerX > work.left + (work.right - work.left) / 2;
}

static int FitCenter(int center, int low, int high, int before, int after)
{
    if (high - low < before + after) return low + (high - low) / 2;
    if (center < low + before) return low + before;
    if (center > high - after) return high - after;
    return center;
}

static void UpdateFlip()
{
    if (!g_collapsed && !g_big) {
        const POINT ball = BallScreenPoint();
        g_flip = OnRightHalf(ball.x, WorkAreaAt(ball));
        g_winX = ball.x - S(BallCX());
    }
    ClampPos();
}

/* 收起态把手：以球心为中心的一个竖条药丸，贴着球那一侧的屏幕边缘。
   收起时只画这个把手，点它就把整颗球（本节）放出来。 */
#define L_HANDLE_W   30
#define L_HANDLE_H   84
static void HandleRect(float &x, float &y, float &w, float &h)
{
    float cx = (float)S(BallCX());
    float cy = S(BallCY());
    w = S((float)L_HANDLE_W);
    h = S((float)L_HANDLE_H);
    x = cx - w / 2.0f;
    y = cy - h / 2.0f;
}
static bool HitHandle(int x, int y)
{
    float hx, hy, hw, hh;
    HandleRect(hx, hy, hw, hh);
    return x >= hx - S(2) && x <= hx + hw + S(2) &&
           y >= hy - S(2) && y <= hy + hh + S(2);
}

/* 保存和展开都以拖动后的把手为准，只计算位置，不改变收起状态。
   与 ClampPos 一样取当前显示器的工作区，避免跨屏跳转。 */
static BallPosition ExpandedPositionFromEdge()
{
    const POINT handle = BallScreenPoint();
    const RECT work = WorkAreaAt(handle);
    const bool toRight = OnRightHalf(handle.x, work);
    const int edgeX = toRight ? work.right - g_W : work.left;
    return BallPosition{edgeX, g_winY, toRight};
}

/* 退出收起态：就近展开——球从把手当前贴的那一侧就地弹出，不再回到收起前的坐标。
   窗口整体贴回该侧边缘：贴右时球在窗口右缘、面板朝左（屏内），贴左反之。
   竖直方向保持把手当前高度（Y 不动），由 ClampPos 夹取到屏内。
   注意：调用方（RefreshCollapse / OpenCollapsedForThisPeriod）调用时 g_collapsed
   仍为 true，必须先置 false，否则 ClampPos 会走"把手贴边"分支把位置改回去。 */
static void RestoreBallFromEdge()
{
    const BallPosition position = ExpandedPositionFromEdge();
    g_collapsed = false;                  /* 让 ClampPos 按展开态夹取 */
    g_flip = position.flip;               /* 面板朝屏幕内侧 */
    g_winX = position.x;
    g_winY = position.y;
    ClampPos();
}

static bool HitBall(int x, int y)
{
    if (g_collapsed) return HitHandle(x, y);   /* 收起态：可点区域就是把手 */
    float cx = (float)S(BallCX());
    float cy = S(BallCY());
    float r  = S((float)L_BALL) / 2.0f - S(3.0f);
    float dx = x - cx, dy = y - cy;
    return dx*dx + dy*dy <= (r + S(3.0f)) * (r + S(3.0f));
}

static void PanelFullRect(float &x, float &y, float &w, float &h)
{
    /* 面板紧贴球：只留 L_GAP 的间隙（球另一侧的 L_BALL_PAD 是给状态条的，不算进间隙）；
       换向时整体镜像到球左侧。 */
    x = g_flip ? S((float)(L_W - L_BALL_PAD - L_BALL - L_GAP - L_PANEL_W))
               : S((float)(L_BALL_PAD + L_BALL + L_GAP));
    y = S((float)((L_TOP_H - L_PANEL_H) / 2));
    w = S((float)L_PANEL_W);
    h = S((float)L_PANEL_H);

    /* 球贴近屏幕上缘时窗口可能有一部分在屏幕外：
       面板改为「往下避让」，保证整块面板始终完整可见。 */
    const RECT work = WorkAreaAt(BallScreenPoint());
    float topLim = (float)(work.top - g_winY) + S(4.0f);
    float botLim = (float)(work.bottom - g_winY) - S(4.0f) - h;
    if (y < topLim) y = topLim;
    if (botLim > topLim && y > botLim) y = botLim;
}

/* 双框布局：上框为上次结果（平滑上移+缩小），下框为本次结果 */
static void DualPanelRects(float &ax, float &topY, float &botY, float &rw, float &subH)
{
    float sx, sy, sw, sh;
    PanelFullRect(sx, sy, sw, sh);

    float dp = 1.0f;
    if (g_dualAnimStart != 0) {
        DWORD e = GetTickCount() - g_dualAnimStart;
        float t = (float)e / (float)DUAL_ANIM_MS;
        dp = (t >= 1.0f) ? 1.0f : (float)easeOut(t);
    }

    float targetW = S((float)L_PANEL_W_DUAL);
    float targetH = S((float)L_PANEL_H_DUAL);
    float gap     = S((float)L_DUAL_GAP);
    float totalH  = targetH * 2.0f + gap;

    float fullW = sw + (targetW - sw) * dp;
    subH        = sh + (targetH - sh) * dp;

    float pe = (float)easeOut(g_progress);
    if (pe > 1.0f) pe = 1.0f;
    rw = fullW * pe;

    /* 贴近球体一侧对齐 */
    float anchorX = g_flip ? (sx + sw - fullW) : sx;
    ax = g_flip ? (anchorX + fullW - rw) : anchorX;

    /* 上框相对单框上移，并夹在工作区范围内防裁切 */
    float targetTopY = S(4.0f);
    const RECT work = WorkAreaAt(BallScreenPoint());
    float topLim = (float)(work.top - g_winY) + S(4.0f);
    float botLim = (float)(work.bottom - g_winY) - S(4.0f) - totalH;
    if (targetTopY < topLim) targetTopY = topLim;
    if (botLim > topLim && targetTopY > botLim) targetTopY = botLim;

    topY = sy + (targetTopY - sy) * dp;
    botY = topY + subH + gap;
}

static bool HitPanel(int x, int y)
{
    if (g_collapsed) return false;             /* 收起态没有面板 */
    if (g_progress <= 0.02) return false;
    if (g_dualPanel && g_prevResult > 0) {
        float ax, topY, botY, rw, subH;
        DualPanelRects(ax, topY, botY, rw, subH);
        bool inX = (x >= ax - S(2) && x <= ax + rw + S(2));
        bool inTop = (y >= topY && y <= topY + subH);
        bool inBot = (y >= botY && y <= botY + subH);
        return inX && (inTop || inBot);
    }
    float px, py, pw, ph;
    PanelFullRect(px, py, pw, ph);
    float rw = pw * (float)easeOut(g_progress);
    float left = g_flip ? (px + pw - rw) : px;   /* 换向后从右缘向左生长 */
    return x >= left - S(2) && x <= left + rw && y >= py && y <= py + ph;
}

static void DrawBall(Graphics &g)
{
    float cx = (float)S(BallCX());
    float cy = S(BallCY());
    float r  = S((float)L_BALL) / 2.0f - S(3.0f);
    RectF br(cx - r, cy - r, r * 2, r * 2);
    int cnt = 1;

    /* 柔和投影：整圆填充“中心深、边缘透明”的渐变，被球体遮住中间后只剩柔边 */
    {
        RectF sh = br;
        sh.Inflate(S(4.0f), S(4.0f));
        sh.Offset(0.0f, S(3.5f));
        GraphicsPath sp;
        sp.AddEllipse(sh);
        PathGradientBrush spb(&sp);
        spb.SetCenterColor(Color(95, 12, 20, 52));
        Color se[] = { Color(0, 12, 20, 52) };
        spb.SetSurroundColors(se, &cnt);
        g.FillPath(&spb, &sp);
    }

    /* 球体：干净的双色渐变，无高光 */
    GraphicsPath body;
    body.AddEllipse(br);
    PathGradientBrush pgb(&body);
    pgb.SetCenterPoint(PointF(cx - r * 0.22f, cy - r * 0.26f));
    pgb.SetCenterColor(Color(255, 118, 162, 255));
    Color sc[] = { Color(255, 56, 102, 214) };
    pgb.SetSurroundColors(sc, &cnt);
    g.FillPath(&pgb, &body);

    /* 细白描边，增加一点轮廓感（不是高光） */
    Pen rim(Color(60, 255, 255, 255), S(1.1f));
    g.DrawEllipse(&rim, br);

    /* 中央文字 */
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    SolidBrush wb(Color(255, 255, 255, 255));
    g.DrawString(L"抽", -1, g_fontBall, br, &sf, &wb);

    /* 抽取中的旋转弧 */
    if (g_drawing) {
        Pen sp(Color(240, 255, 255, 255), S(3.6f));
        sp.SetStartCap(LineCapRound);
        sp.SetEndCap(LineCapRound);
        float sr = r - S(6);
        RectF arcR(cx - sr, cy - sr, sr * 2, sr * 2);
        g.DrawArc(&sp, arcR, g_spin * 57.29578f, 96.0f);
    }
}

/* V3.1.0 收起态：屏幕边缘一枚细长药丸 + ">" 箭头，点它把整颗球放出来。
   颜色沿用球的蓝紫渐变，视觉上是「同一颗球缩到只剩一条边」。 */
static void DrawHandle(Graphics &g)
{
    float hx, hy, hw, hh;
    HandleRect(hx, hy, hw, hh);
    RectF r(hx, hy, hw, hh);
    int cnt = 1;

    /* 柔和投影 */
    GraphicsPath sp;
    RectF sh = r;
    sh.Inflate(S(3.0f), S(3.0f));
    sh.Offset(0.0f, S(2.5f));
    sp.AddRectangle(sh);
    PathGradientBrush spb(&sp);
    spb.SetCenterColor(Color(90, 12, 20, 52));
    Color se[] = { Color(0, 12, 20, 52) };
    spb.SetSurroundColors(se, &cnt);
    g.FillPath(&spb, &sp);

    /* 药丸主体：与球同款双色渐变 */
    GraphicsPath body;
    GetRoundRect(body, r, hw / 2.0f);
    PathGradientBrush pgb(&body);
    pgb.SetCenterPoint(PointF(g_flip ? r.GetRight() : r.GetLeft(),
                              r.GetTop() + hh / 2.0f));
    pgb.SetCenterColor(Color(255, 118, 162, 255));
    Color sc[] = { Color(255, 56, 102, 214) };
    pgb.SetSurroundColors(sc, &cnt);
    g.FillPath(&pgb, &body);

    Pen rim(Color(60, 255, 255, 255), S(1.0f));
    g.DrawPath(&rim, &body);

    /* 箭头：球在右侧(g_flip)则 "<" 朝屏内(左)，在左侧则 ">" 朝屏内(右)。
       含义都是「点我展开，球往屏幕中间来」。 */
    Pen arrow(Color(235, 255, 255, 255), S(3.2f));
    arrow.SetStartCap(LineCapRound);
    arrow.SetEndCap(LineCapRound);
    float mx = hx + hw / 2.0f, my = hy + hh / 2.0f;
    float tip = g_flip ? (mx - S(4.0f)) : (mx + S(4.0f));
    float tail = g_flip ? (mx + S(3.0f)) : (mx - S(3.0f));
    float arm = S(9.0f);
    g.DrawLine(&arrow, tail, my - arm, tip, my);
    g.DrawLine(&arrow, tail, my + arm, tip, my);
}

/* 面板右上角的「叉叉」关闭按钮 */
static void CloseBtnRect(float &x, float &y, float &w, float &h)
{
    float px, py, pw, ph;
    PanelFullRect(px, py, pw, ph);
    x = px + pw - S(24.0f);
    y = py + S(5.0f);
    w = S(18.0f);
    h = S(18.0f);
}

static void CardCloseBtnRect(float cx, float cy, float cw, float &x, float &y, float &w, float &h)
{
    w = S(16.0f); h = S(16.0f);
    x = cx + cw - S(21.0f);
    y = cy + S(4.0f);
}

static void CardWrongBtnRect(float cx, float cy, float cw, float ch, bool compact,
                             float &x, float &y, float &w, float &h)
{
    x = cx + cw * 0.05f;
    w = cw * 0.90f;
    h = compact ? S(19.0f) : S(22.0f);
    y = cy + ch - h - S(4.0f);
}

static bool HitRectPad(int px, int py, float x, float y, float w, float h, float pad)
{
    return px >= x - pad && px <= x + w + pad && py >= y - pad && py <= y + h + pad;
}

static bool HitPrevClose(int x, int y)
{
    if (!g_dualPanel || g_prevResult <= 0 || g_progress < 0.9) return false;
    float ax, topY, botY, rw, subH, bx, by, bw, bh;
    DualPanelRects(ax, topY, botY, rw, subH);
    CardCloseBtnRect(ax, topY, rw, bx, by, bw, bh);
    return HitRectPad(x, y, bx, by, bw, bh, S(3.0f));
}

static bool HitPrevWrong(int x, int y)
{
    if (!g_dualPanel || g_prevResult <= 0 || g_prevDate != g_curDate || g_lotteryAnim || !g_target) return false;
    if (g_progress < 0.9) return false;
    float ax, topY, botY, rw, subH, wx, wy, ww, wh;
    DualPanelRects(ax, topY, botY, rw, subH);
    CardWrongBtnRect(ax, topY, rw, subH, true, wx, wy, ww, wh);
    return HitRectPad(x, y, wx, wy, ww, wh, S(2.0f));
}

static bool HitClose(int x, int y)
{
    if (g_progress < 0.9) return false;          /* 面板未完全展开不响应 */
    float bx, by, bw, bh;
    if (g_dualPanel && g_prevResult > 0) {
        float ax, topY, botY, rw, subH;
        DualPanelRects(ax, topY, botY, rw, subH);
        CardCloseBtnRect(ax, botY, rw, bx, by, bw, bh);
    } else {
        CloseBtnRect(bx, by, bw, bh);
    }
    return HitRectPad(x, y, bx, by, bw, bh, S(3.0f));
}

static void WrongBtnRect(float &x, float &y, float &w, float &h)
{
    float px, py, pw, ph;
    PanelFullRect(px, py, pw, ph);
    x = px + pw * 0.04f;
    y = py + ph - S(26.0f);
    w = pw * 0.92f;
    h = S(22.0f);
}

static void DrawCompactCard(Graphics &g, float ax, float y, float rw, float h,
                            const std::wstring &caption, int sid, int dateKey,
                            bool drawing, bool isCurrent, bool pressClose, bool pressWrong)
{
    if (rw < S(2.0f) || h < S(2.0f)) return;
    float radius = S(14.0f);
    if (radius > rw * 0.5f) radius = rw * 0.5f;
    if (radius > h * 0.5f)  radius = h * 0.5f;
    RectF full(ax, y, rw, h);

    /* 柔和投影 */
    {
        float pad = S(4.0f);
        RectF sr(ax - pad, y - pad + S(2.0f), rw + pad * 2, h + pad * 2);
        GraphicsPath sp;
        GetRoundRect(sp, sr, radius + pad * 0.6f);
        int c = 1;
        PathGradientBrush spb(&sp);
        spb.SetCenterColor(Color(65, 8, 14, 40));
        Color se[] = { Color(0, 8, 14, 40) };
        spb.SetSurroundColors(se, &c);
        g.FillPath(&spb, &sp);
    }

    GraphicsPath path;
    GetRoundRect(path, full, radius);
    LinearGradientBrush lgb(PointF(ax, y), PointF(ax, y + h),
                            isCurrent ? Color(246, 46, 56, 82) : Color(230, 38, 46, 68),
                            isCurrent ? Color(246, 24, 30, 50) : Color(230, 20, 25, 42));
    g.FillPath(&lgb, &path);
    Pen bd(isCurrent ? Color(175, 130, 195, 255) : Color(110, 115, 165, 230), S(1.1f));
    g.DrawPath(&bd, &path);

    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);

    if (g_progress > 0.95) {
        float bx, by, bw, bh;
        CardCloseBtnRect(ax, y, rw, bx, by, bw, bh);
        GraphicsPath cp;
        GetRoundRect(cp, RectF(bx, by, bw, bh), S(5.0f));
        SolidBrush cbg(pressClose ? Color(240, 130, 70, 100) : Color(95, 255, 255, 255));
        g.FillPath(&cbg, &cp);
        SolidBrush cxt(Color(255, 235, 240, 255));
        g.DrawString(L"×", -1, g_fontDualTiny, RectF(bx, by + (pressClose ? S(1.0f) : 0.0f), bw, bh), &sf, &cxt);
    }

    SolidBrush capB(isCurrent ? Color(220, 168, 205, 255) : Color(185, 160, 190, 235));
    g.DrawString(caption.c_str(), -1, g_fontDualTiny,
                 RectF(ax + S(18.0f), y + S(3.0f), rw - S(40.0f), S(16.0f)), &sf, &capB);

    if (sid > 0 && !drawing) {
        std::wstring nm = StudentName(sid);
        std::wstring line = nm.empty() ? IntToW(sid) : (IntToW(sid) + L"  " + nm);
        SolidBrush nb(isCurrent ? Color(255, 255, 255, 255) : Color(235, 220, 232, 255));
        g.DrawString(line.c_str(), -1, nm.empty() ? g_fontDualNum : g_fontDualName,
                     RectF(ax + S(8.0f), y + S(20.0f), rw - S(16.0f), S(34.0f)), &sf, &nb);

        if (!g_lotteryAnim && dateKey == g_curDate) {
            float wx, wy, ww, wh;
            CardWrongBtnRect(ax, y, rw, h, true, wx, wy, ww, wh);
            GraphicsPath wp; GetRoundRect(wp, RectF(wx, wy, ww, wh), S(8.0f));
            SolidBrush wbb(pressWrong ? Color(255, 165, 45, 55)
                                      : (isCurrent ? Color(220, 210, 70, 80) : Color(175, 185, 65, 78)));
            g.FillPath(&wbb, &wp);
            Pen wbp(Color(pressWrong ? 255 : 170, 255, 180, 180), S(0.9f));
            g.DrawPath(&wbp, &wp);
            SolidBrush wbt(Color(255, 235, 215, 255));
            g.DrawString(L"× 答错加权", -1, g_fontDualTiny,
                         RectF(wx, wy + (pressWrong ? S(1.0f) : 0.0f), ww, wh), &sf, &wbt);
        } else if (!g_lotteryAnim) {
            float wx, wy, ww, wh;
            CardWrongBtnRect(ax, y, rw, h, true, wx, wy, ww, wh);
            SolidBrush note(Color(215, 205, 205, 215));
            g.DrawString(L"结果已跨日", -1, g_fontDualTiny, RectF(wx, wy, ww, wh), &sf, &note);
        }
    } else if (drawing) {
        SolidBrush nb(Color(220, 190, 220, 255));
        g.DrawString(L"正在抽取…", -1, g_fontDualName,
                     RectF(ax + S(8.0f), y + S(24.0f), rw - S(16.0f), S(36.0f)), &sf, &nb);
    } else if (sid == 0) {
        SolidBrush eb(Color(230, 255, 200, 200));
        g.DrawString(L"无可抽学生", -1, g_fontDualTiny,
                     RectF(ax + S(8.0f), y + S(28.0f), rw - S(16.0f), S(24.0f)), &sf, &eb);
    }
}

static void DrawPanel(Graphics &g)
{
    if (g_progress <= 0.001) return;

    if (g_dualPanel && g_prevResult > 0) {
        float ax, topY, botY, rw, subH;
        DualPanelRects(ax, topY, botY, rw, subH);
        DrawCompactCard(g, ax, topY, rw, subH, L"上次 · " + g_prevCaption,
                        g_prevResult, g_prevDate, false, false, g_pressPrevClose, g_pressPrevWrong);
        DrawCompactCard(g, ax, botY, rw, subH, g_drawing ? L"抽取中" : g_resultCaption,
                        g_result, g_resultDate, g_drawing, true, g_pressClose, g_pressWrong);
        return;
    }

    float x, y, w, h;
    PanelFullRect(x, y, w, h);

    /* 用"宽度随进度变化"来实现滑出/收起，不依赖 SetClip */
    float pe = (float)easeOut(g_progress);
    if (pe > 1.0f) pe = 1.0f;
    float rw = w * pe;
    if (rw < S(2.0f)) return;

    float radius = S(20.0f);
    if (radius > rw * 0.5f) radius = rw * 0.5f;
    float ax = g_flip ? (x + w - rw) : x;   /* 可见区域左缘：换向后锚定右缘、向左生长 */
    RectF full(ax, y, rw, h);

    /* 面板柔和投影 */
    {
        float pad = S(6.0f);
        RectF sr(ax - pad, y - pad + S(3.0f), rw + pad * 2, h + pad * 2);
        GraphicsPath sp;
        GetRoundRect(sp, sr, radius + pad * 0.7f);
        int c = 1;
        PathGradientBrush spb(&sp);
        spb.SetCenterColor(Color(75, 8, 14, 40));
        Color se[] = { Color(0, 8, 14, 40) };
        spb.SetSurroundColors(se, &c);
        g.FillPath(&spb, &sp);
    }

    /* 面板主体 */
    GraphicsPath path;
    GetRoundRect(path, full, radius);
    LinearGradientBrush lgb(PointF(ax, y), PointF(ax, y + h),
                            Color(246, 46, 56, 82), Color(246, 24, 30, 50));
    g.FillPath(&lgb, &path);
    Pen bd(Color(150, 120, 180, 255), S(1.2f));
    g.DrawPath(&bd, &path);

    /* 文字 */
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    /* 单行 + 超长省略号：顶部标题会拼「科目 · 第几节 · 特殊(周x) · 手动 · 本节(xx)」，
       科目名长一点就会冲出面板边缘，这里让它自己截断。 */
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);

    /* 右上角叉叉：面板基本展开后才显示 */
    if (pe > 0.95f) {
        float bx, by, bw, bh;
        CloseBtnRect(bx, by, bw, bh);
        GraphicsPath cp;
        GetRoundRect(cp, RectF(bx, by, bw, bh), S(6.0f));
        SolidBrush cbg(g_pressClose ? Color(240, 130, 70, 100)
                                    : Color(110, 255, 255, 255));
        g.FillPath(&cbg, &cp);
        RectF ctr(bx, by + (g_pressClose ? S(1.0f) : 0.0f), bw, bh);
        SolidBrush cxt(Color(255, 235, 240, 255));
        g.DrawString(L"×", -1, g_fontTiny, ctr, &sf, &cxt);
    }

    const wchar_t *cap = g_drawing ? L"抽取中" : g_resultCaption.c_str();
    RectF capR(ax, y + S(6.0f), rw, S(20.0f));
    SolidBrush capB(Color(215, 168, 205, 255));
    g.DrawString(cap, -1, g_fontSmall, capR, &sf, &capB);

    if (g_result > 0 && !g_drawing) {
        /* 中间大数字：学号（与姓名更均衡） */
        SolidBrush nb(Color(255, 255, 255, 255));
        RectF numR(ax, y + S(26.0f), rw, S(52.0f));
        g.DrawString(IntToW(g_result).c_str(), -1, g_fontBig, numR, &sf, &nb);

        /* 姓名：字号更大、更醒目 */
        std::wstring nm = StudentName(g_result);
        if (!nm.empty()) {
            SolidBrush nbb(Color(235, 205, 228, 255));
            RectF nmR(ax, y + S(80.0f), rw, S(28.0f));
            g.DrawString(nm.c_str(), -1, g_fontName, nmR, &sf, &nbb);
        }

        /* 「该生回答错误」加权按钮（仅正常模式显示） */
        if (!g_lotteryAnim && g_resultDate == g_curDate) {
            float wx, wy, ww, wh; WrongBtnRect(wx, wy, ww, wh);
            GraphicsPath wp; GetRoundRect(wp, RectF(wx, wy, ww, wh), S(10.0f));
            SolidBrush wbb(g_pressWrong ? Color(255, 165, 45, 55)
                                        : Color(225, 210, 70, 80));
            g.FillPath(&wbb, &wp);
            Pen wbp(Color(g_pressWrong ? 255 : 190, 255, 180, 180), S(1.0f));
            g.DrawPath(&wbp, &wp);
            SolidBrush wbt(Color(255, 225, 205, 255));
            RectF wtr(wx, wy + (g_pressWrong ? S(1.0f) : 0.0f), ww, wh);
            g.DrawString(L"× 答错加权", -1, g_fontTiny, wtr, &sf, &wbt);
        } else if (!g_lotteryAnim) {
            float wx, wy, ww, wh;
            WrongBtnRect(wx, wy, ww, wh);
            SolidBrush note(Color(215, 205, 205, 215));
            g.DrawString(L"结果已跨日", -1, g_fontTiny, RectF(wx, wy, ww, wh), &sf, &note);
        }
    } else if (!g_drawing && g_result == 0) {
        SolidBrush eb(Color(230, 255, 200, 200));
        RectF er(ax, y + S(48.0f), rw, S(30.0f));
        g.DrawString(L"无可抽学生 · 请检查名单和本科权重", -1, g_fontTiny, er, &sf, &eb);
    }
}

/* ---------------------------------------------------------------------
   常驻状态条：贴在球下方，显示 当前科目 · 第几节 · 时间
   面板收起时也能随时看到现在按哪一科加权。
   --------------------------------------------------------------------- */
static std::wstring LivePeriodLabel()
{
    if (g_curPeriod >= 0) return PeriodLabel(g_curPeriod);
    if (!g_tempSubject.empty()) return L"待上" + PeriodLabel(g_tempSlot.period);
    return L"无课";
}
static void DrawStrip(Graphics &g)
{
    if (!g_fontTiny) return;

    SYSTEMTIME st;
    GetLocalTime(&st);
    const std::wstring tm = ClockText(st.wHour, st.wMinute);

    std::wstring txt = g_curSubject;
    txt += L" · " + LivePeriodLabel();
    txt += L" · ";
    txt += tm;
    if (!g_tempSubject.empty()) txt += L" · 本节";         /* 临时覆盖，下一节自动恢复 */

    RectF meas;
    g.MeasureString(txt.c_str(), -1, g_fontTiny, PointF(0.0f, 0.0f), &meas);

    float maxW = (float)S((float)(L_BALL_PAD * 2 + L_BALL));   /* 与球同轴的最大宽度 */
    float pw = meas.Width + S(22.0f);
    float minW = S(96.0f);
    if (pw < minW) pw = minW;
    if (pw > maxW) pw = maxW;                 /* 超长则截断，绝不对称偏移 */
    float ph = S(24.0f);
    float cx = (float)S(BallCX());
    float px = cx - pw / 2.0f;                /* 严格以球心居中 */
    float py = S((float)L_TOP_H) + (S((float)L_STRIP_H) - ph) / 2.0f - S(2.0f);

    RectF pr(px, py, pw, ph);
    GraphicsPath path;
    GetRoundRect(path, pr, ph / 2.0f);
    SolidBrush bg(Color(198, 22, 28, 48));
    g.FillPath(&bg, &path);
    Pen bd(Color(130, 140, 190, 255), S(1.0f));
    g.DrawPath(&bd, &path);

    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);   /* 文本过长显示省略号，不换行 */
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    SolidBrush tb(Color(255, 235, 240, 255));
    g.DrawString(txt.c_str(), -1, g_fontTiny, pr, &sf, &tb);
}

/* ---------------------------------------------------------------------
   抽奖模式：扭蛋 + 烟花 + 彩屑（大窗动画）
   --------------------------------------------------------------------- */
static bool AllocBuffers()
{
    /* 旧 DIB 还选在 g_memDC 里时 DeleteObject 会被 GDI 拒绝（静默失败 -> 泄漏），
       必须先把它换出来再删。抽奖大窗每次进出都会重建缓冲区，这一步很关键。 */
    if (g_hbmp) {
        if (g_oldBmp) { SelectObject(g_memDC, g_oldBmp); g_oldBmp = NULL; }
        DeleteObject(g_hbmp);
        g_hbmp = NULL;
    }
    if (g_bmp)  { delete g_bmp; g_bmp = NULL; }
    HDC screen = GetDC(NULL);
    BITMAPINFO bmi;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = g_W;
    bmi.bmiHeader.biHeight      = -g_H;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    g_hbmp = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &g_bits, NULL, 0);
    ReleaseDC(NULL, screen);
    /* 建 DIB 失败时 g_bits 为 NULL，后面 memcpy 会直接崩。
       这里拦下来，让 Render 看到空指针就跳过这一帧。 */
    if (!g_hbmp || !g_bits) {
        g_bits = NULL;
        if (g_hbmp) { DeleteObject(g_hbmp); g_hbmp = NULL; }
        return false;
    }
    g_oldBmp = (HBITMAP)SelectObject(g_memDC, g_hbmp);
    g_bmp = new Bitmap(g_W, g_H, PixelFormat32bppPARGB);
    if (!g_bmp || g_bmp->GetLastStatus() != Ok) {
        delete g_bmp;
        g_bmp = NULL;
        SelectObject(g_memDC, g_oldBmp);   /* 把 DIB 换出来才能删 */
        g_oldBmp = NULL;
        DeleteObject(g_hbmp);
        g_hbmp   = NULL;
        g_bits   = NULL;
        return false;
    }
    return true;
}

static void InitLotteryParticles()
{
    g_conf.clear(); g_bursts.clear();
    srand((unsigned)time(0) ^ (unsigned)(g_result * 2654435761u));
    for (int i = 0; i < 150; ++i) {
        Confetti c;
        c.x  = (float)(rand() % (int)g_W);
        c.y  = (float)(-rand() % (int)g_H);
        c.vx = ((float)(rand() % 100) / 100.0f - 0.5f) * 90.0f;
        c.vy = 120.0f + (float)(rand() % 180);
        c.rot = (float)(rand() % 360);
        c.vr = ((float)(rand() % 100) / 100.0f - 0.5f) * 360.0f;
        c.s  = 0.7f + (float)(rand() % 60) / 100.0f;   /* 大小随机，看着更有层次 */
        BYTE cols[][3] = { {255,90,120},{120,200,255},{255,210,90},{150,255,170},{220,150,255} };
        int k = rand() % 5;
        c.r = cols[k][0]; c.g = cols[k][1]; c.b = cols[k][2];
        g_conf.push_back(c);
    }
    static const float bt[3] = { 1.0f, 1.9f, 2.8f };
    BYTE fc[][3] = { {255,120,150},{130,210,255},{255,220,110} };
    for (int i = 0; i < 3; ++i) {
        Burst b;
        b.x  = (float)(g_W * (0.25f + 0.5f * (float)(rand() % 100) / 100.0f));
        b.y  = (float)(g_H * (0.22f + 0.30f * (float)(rand() % 100) / 100.0f));
        b.t0 = bt[i];
        b.r = fc[i][0]; b.g = fc[i][1]; b.b = fc[i][2];
        g_bursts.push_back(b);
    }
}

static void UpdateLotteryParticles(float dt)
{
    for (size_t i = 0; i < g_conf.size(); ++i) {
        Confetti &c = g_conf[i];
        c.x += c.vx * dt; c.y += c.vy * dt; c.rot += c.vr * dt;
        c.vy += 60.0f * dt;                       /* 轻微重力 */
        if (c.y > g_H + 20) { c.y = -20; c.x = (float)(rand() % (int)g_W); }
    }
}

static void EnterLottery()
{
    g_big = true;
    g_winXSave = g_winX;      /* 记住浮窗原位置，退出大窗后还原 */
    g_winYSave = g_winY;
    g_W = S(BIG_W); g_H = S(BIG_H);
    AllocBuffers();
    int nx = g_winX - (g_W - S((float)L_W)) / 2;
    int ny = g_winY - (g_H - S((float)L_HWIN)) / 2;
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (nx < vx) nx = vx; if (ny < vy) ny = vy;
    if (nx + g_W > vx + vw) nx = vx + vw - g_W;
    if (ny + g_H > vy + vh) ny = vy + vh - g_H;
    /* Render() 用 g_winX/g_winY 作为 UpdateLayeredWindow 的目标位置，
       必须同步写回，否则大窗会被画到浮窗原位、半个露出屏幕外。 */
    g_winX = nx;
    g_winY = ny;
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_winX, g_winY, g_W, g_H,
                 SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    g_lotteryAnim = 1;
    g_lotteryStart = GetTickCount();
    InitLotteryParticles();
}

static void ExitLottery()
{
    g_lotteryAnim = 0;
    g_big = false;
    g_W = S((float)L_W); g_H = S((float)L_HWIN);
    AllocBuffers();
    g_winX = g_winXSave;
    g_winY = g_winYSave;
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_winX, g_winY, g_W, g_H,
                 SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

/* ---- 抽奖界面小工具 ---- */
static inline Color AlphaC(const Color &c, int a)
{
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return Color((BYTE)a, c.GetR(), c.GetG(), c.GetB());
}
static inline float EaseOutBack(float p)
{
    const float c1 = 1.70158f, c3 = c1 + 1.0f;
    return 1.0f + c3 * powf(p - 1.0f, 3.0f) + c1 * powf(p - 1.0f, 2.0f);
}
static inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static void DrawLottery(Graphics &g)
{
    const float t  = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
    const float cw = (float)g_W, ch = (float)g_H;
    const float cx = cw * 0.5f;

    /* ---------- 1. 舞台：深靛蓝渐变 + 顶部聚光 + 细描边 ---------- */
    GraphicsPath stage;
    {
        RectF bg(0.0f, 0.0f, cw, ch);
        GetRoundRect(stage, bg, S(26.0f));
        LinearGradientBrush lgb(PointF(0, 0), PointF(0, ch),
                                Color(255, 30, 36, 72), Color(255, 11, 13, 30));
        g.FillPath(&lgb, &stage);

        GraphicsPath glow;
        glow.AddEllipse(cx - cw * 0.62f, -ch * 0.42f, cw * 1.24f, ch * 1.02f);
        PathGradientBrush gb(&glow);
        gb.SetCenterColor(Color(72, 120, 165, 255));
        Color se[] = { Color(0, 120, 165, 255) };
        int n = 1;
        gb.SetSurroundColors(se, &n);
        g.SetClip(&stage);
        g.FillPath(&gb, &glow);
        g.ResetClip();

        Pen bd(Color(80, 160, 195, 255), S(1.4f));
        g.DrawPath(&bd, &stage);
    }

    /* ---------- 2. 背景光斑：缓慢上浮 ---------- */
    for (int i = 0; i < 8; ++i) {
        float ph = i * 1.37f;
        float bx = cw * (0.08f + 0.118f * i) + sinf(t * 0.7f + ph) * S(10.0f);
        float by = ch * 1.08f - fmodf(t * S(16.0f) + ph * ch * 0.16f, ch * 1.18f);
        float br = S(15.0f) + (float)(i % 3) * S(9.0f);
        GraphicsPath bp;
        bp.AddEllipse(bx - br, by - br * 0.85f, br * 2.0f, br * 1.7f);
        PathGradientBrush bgb(&bp);
        bgb.SetCenterColor(Color(26, 130, 175, 255));
        Color bs[] = { Color(0, 130, 175, 255) };
        int nb = 1;
        bgb.SetSurroundColors(bs, &nb);
        g.FillPath(&bgb, &bp);
    }

    /* ---------- 3. 彩屑 ---------- */
    for (size_t i = 0; i < g_conf.size(); ++i) {
        const Confetti &c = g_conf[i];
        SolidBrush cb(Color(210, c.r, c.g, c.b));
        GraphicsState s = g.Save();
        g.TranslateTransform(c.x, c.y);
        g.RotateTransform(c.rot);
        g.FillRectangle(&cb, -4.0f * c.s, -9.0f * c.s, 8.0f * c.s, 18.0f * c.s);
        g.Restore(s);
    }

    /* ---------- 4. 烟花：光晕 + 亮核 ---------- */
    for (size_t i = 0; i < g_bursts.size(); ++i) {
        const Burst &b = g_bursts[i];
        float age = t - b.t0;
        if (age < 0.0f || age > 1.4f) continue;
        float p = age / 1.4f;
        int N = 22;
        for (int k = 0; k < N; ++k) {
            float ang = (float)k / N * 6.2831853f;
            float rad = easeOut(p) * ch * 0.30f;
            float px = b.x + cosf(ang) * rad;
            float py = b.y + sinf(ang) * rad;
            int a = (int)(210.0f * (1.0f - p));
            SolidBrush halo(Color(a / 4, b.r, b.g, b.b));
            g.FillEllipse(&halo, px - 7.0f, py - 7.0f, 14.0f, 14.0f);
            SolidBrush fb(Color(a, b.r, b.g, b.b));
            g.FillEllipse(&fb, px - 2.2f, py - 2.2f, 4.4f, 4.4f);
        }
    }

    /* ---------- 5. 扭蛋球 ---------- */
    const float R     = cw * 0.132f;
    float openP       = Clamp01((t - 0.55f) / 0.45f);          /* 0=未开 1=全开 */
    float fade        = 1.0f - openP * 0.85f;                  /* 开盖后淡出，给号码让位 */
    int   A           = (int)(255.0f * fade);
    float bob         = sinf(t * 2.8f) * S(3.0f);
    float shake       = (openP <= 0.0f) ? sinf(t * 42.0f) * S(3.0f) * Clamp01(1.0f - t / 0.55f) : 0.0f;
    float cy          = ch * 0.47f + bob - easeOut(openP) * ch * 0.10f;
    float ccx         = cx + shake;
    float sep         = easeOut(openP) * R * 1.35f;            /* 两半球分离距离 */

    /* 球下柔和投影 */
    {
        GraphicsPath shp;
        shp.AddEllipse(ccx - R * 0.95f, cy + R * 0.90f, R * 1.9f, R * 0.42f);
        PathGradientBrush shb(&shp);
        shb.SetCenterColor(Color((int)(110.0f * fade), 4, 6, 16));
        Color ss[] = { Color(0, 4, 6, 16) };
        int ns = 1;
        shb.SetSurroundColors(ss, &ns);
        g.FillPath(&shb, &shp);
    }

    /* 开盖光缝 */
    if (openP > 0.0f && openP < 0.75f) {
        float fp = openP / 0.75f;
        float fr = R * (0.5f + 2.6f * easeOut(fp));
        GraphicsPath fgp;
        fgp.AddEllipse(ccx - fr, cy - fr * 0.55f, fr * 2.0f, fr * 1.1f);
        PathGradientBrush fgb(&fgp);
        fgb.SetCenterColor(Color((int)(200.0f * (1.0f - fp)), 255, 240, 205));
        Color fs[] = { Color(0, 255, 240, 205) };
        int nf = 1;
        fgb.SetSurroundColors(fs, &nf);
        g.FillPath(&fgb, &fgp);
    }

    /* 下半球 */
    {
        GraphicsPath bp;
        bp.AddArc(ccx - R, cy - R + sep * 0.55f, R * 2.0f, R * 2.0f, 0.0f, 180.0f);
        bp.CloseFigure();
        LinearGradientBrush bgb(PointF(ccx, cy), PointF(ccx, cy + R + sep * 0.55f),
                                Color(A, 132, 172, 255), Color(A, 52, 92, 214));
        g.FillPath(&bgb, &bp);
        Pen rim(AlphaC(Color(255, 255, 255, 255), (int)(A * 0.45f)), S(1.2f));
        g.DrawPath(&rim, &bp);
    }

    /* 上半球（开盖：上移 + 倾斜） */
    {
        float ty   = cy - sep * 1.15f;
        float tilt = -openP * 14.0f;
        GraphicsState st = g.Save();
        g.TranslateTransform(ccx, ty);
        g.RotateTransform(tilt);
        g.TranslateTransform(-ccx, -ty);

        GraphicsPath tp;
        tp.AddArc(ccx - R, ty - R, R * 2.0f, R * 2.0f, 180.0f, 180.0f);
        tp.CloseFigure();
        LinearGradientBrush tbg(PointF(ccx, ty - R), PointF(ccx, ty),
                                Color(A, 255, 158, 176), Color(A, 232, 86, 122));
        g.FillPath(&tbg, &tp);
        Pen rimp(AlphaC(Color(255, 255, 255, 255), (int)(A * 0.50f)), S(1.2f));
        g.DrawPath(&rimp, &tp);
        SolidBrush hl(Color((int)(A * 0.30f), 255, 255, 255));
        g.FillEllipse(&hl, ccx - R * 0.58f, ty - R * 0.72f, R * 0.62f, R * 0.34f);

        g.Restore(st);
    }

    /* 接缝金环（未开盖时） */
    if (openP < 0.40f) {
        int a2 = (int)(230.0f * (1.0f - openP / 0.40f));
        GraphicsPath seal;
        seal.AddEllipse(ccx - R, cy - (float)S(5.0f), R * 2.0f, (float)S(10.0f));
        LinearGradientBrush sgb(PointF(ccx - R, 0.0f), PointF(ccx + R, 0.0f),
                                Color(a2, 255, 226, 158), Color(a2, 198, 146, 56));
        g.FillPath(&sgb, &seal);
    }

    /* ---------- 6. 结果：号码弹入 → 姓名 → 徽标 ---------- */
    if (t > 0.62f && g_result > 0) {
        float rp = Clamp01((t - 0.62f) / 0.42f);
        float sc = EaseOutBack(rp);
        if (sc > 1.25f) sc = 1.25f;
        float numY = ch * 0.47f;

        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);

        GraphicsState st = g.Save();
        g.TranslateTransform(cx, numY);
        g.ScaleTransform(sc, sc);
        g.TranslateTransform(-cx, -numY);

        SolidBrush halo(Color((int)(120.0f * rp), 150, 200, 255));
        RectF haloR(cx - cw * 0.45f, numY - ch * 0.165f, cw * 0.9f, ch * 0.33f);
        g.DrawString(IntToW(g_result).c_str(), -1, g_fontGiantGlow, haloR, &sf, &halo);
        SolidBrush nb(Color(255, 255, 255, 255));
        RectF numR(cx - cw * 0.45f, numY - ch * 0.14f, cw * 0.9f, ch * 0.28f);
        g.DrawString(IntToW(g_result).c_str(), -1, g_fontGiant, numR, &sf, &nb);
        g.Restore(st);

        float np = Clamp01((t - 0.80f) / 0.35f);
        std::wstring nm = StudentName(g_result);
        if (np > 0.0f && !nm.empty()) {
            SolidBrush nmb(Color((int)(240.0f * np), 255, 226, 180));
            RectF nmR(0.0f, ch * 0.615f, cw, ch * 0.10f);
            g.DrawString(nm.c_str(), -1, g_fontName, nmR, &sf, &nmb);
        }

        float bp2 = Clamp01((t - 0.95f) / 0.30f);
        if (bp2 > 0.0f) {
            float bw = cw * 0.40f, bh = S(36.0f);
            RectF br2(cx - bw / 2.0f, ch * 0.755f, bw, bh);
            GraphicsPath bpath;
            GetRoundRect(bpath, br2, bh / 2.0f);
            LinearGradientBrush bgb2(PointF(0.0f, br2.Y), PointF(0.0f, br2.Y + bh),
                                     Color((int)(70.0f * bp2), 255, 214, 140),
                                     Color((int)(28.0f * bp2), 255, 214, 140));
            g.FillPath(&bgb2, &bpath);
            Pen bpen(Color((int)(205.0f * bp2), 255, 220, 150), S(1.2f));
            g.DrawPath(&bpen, &bpath);
            SolidBrush btb(Color((int)(240.0f * bp2), 255, 236, 200));
            g.DrawString(L"★  抽 中 啦  ★", -1, g_fontSmall, br2, &sf, &btb);
        }
    }

    /* ---------- 7. 顶部科目信息 ---------- */
    {
        StringFormat sf;
        sf.SetAlignment(StringAlignmentCenter);
        sf.SetLineAlignment(StringAlignmentCenter);
        const std::wstring top = g_resultCaption + L" · 抽奖";
        SolidBrush tb(Color(175, 160, 195, 235));
        RectF tr2(0.0f, ch * 0.055f, cw, S(24.0f));
        g.DrawString(top.c_str(), -1, g_fontSmall, tr2, &sf, &tb);
    }
}

static void Render()
{
    /* 缓冲区没建起来（DIB 或 GDI+ 位图失败）就跳过这一帧，别拿空指针去 LockBits/memcpy */
    if (!g_memDC || !g_hbmp || !g_bits || !g_bmp) return;

    /* Graphics 必须在 LockBits 之前销毁，否则可能崩溃/卡死 */
    {
        Graphics g(g_bmp);
        g.SetSmoothingMode(SmoothingModeAntiAlias);
        g.SetTextRenderingHint(TextRenderingHintAntiAlias);
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.Clear(Color(0, 0, 0, 0));

        if (g_lotteryAnim)      DrawLottery(g);
        else if (g_collapsed)   DrawHandle(g);      /* V3.1.0 收起态：只画边缘把手 */
        else                    { DrawBall(g); DrawPanel(g); DrawStrip(g); }
        g.Flush(FlushIntentionSync);
    }

    /* 把 PARGB 位图锁定位拷贝回 DIB 内存，保证 ULW 拿到的是最新像素 */
    BitmapData bd;
    Rect lockRect(0, 0, g_W, g_H);
    if (g_bmp->LockBits(&lockRect, ImageLockModeRead, PixelFormat32bppPARGB, &bd) == Ok) {
        int rowBytes = g_W * 4;
        BYTE *dst = (BYTE*)g_bits;
        BYTE *src = (BYTE*)bd.Scan0;
        if (bd.Stride == rowBytes) {
            memcpy(dst, src, (size_t)rowBytes * g_H);
        } else {
            for (int y = 0; y < g_H; ++y)
                memcpy(dst + (size_t)y * rowBytes, src + (size_t)y * bd.Stride, rowBytes);
        }
        g_bmp->UnlockBits(&bd);
    }

    HDC screen = GetDC(NULL);
    POINT ptDst = { g_winX, g_winY };
    SIZE  sz    = { g_W, g_H };
    POINT ptSrc = { 0, 0 };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(g_hwnd, screen, &ptDst, &sz, g_memDC, &ptSrc, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, screen);
    /* DwmFlush 会阻塞到 DWM 完成一次合成（实测 8ms+/帧，占整帧 70%）。
       面板动画期间不等，只在抽奖动画和动画收尾那一帧同步，帧率能翻倍。 */
    if (g_lotteryAnim || g_syncFrame) {
        g_syncFrame = false;
        DwmFlush();
    }
}

/* ---------------------------------------------------------------------
   5) 位置记忆
   --------------------------------------------------------------------- */
static const WCHAR *REG_PATH = L"Software\\ChouXuehao";
static void SaveDataWithFeedback()
{
    while (!Data_Save()) {
        if (MessageBoxW(g_hwnd, L"无法写入点名数据文件。请检查目录写权限、文件占用和剩余空间，然后重试。\n取消后，本次修改仍未写入数据文件。",
                        L"抽学号 · 保存失败", MB_ICONWARNING | MB_RETRYCANCEL) != IDRETRY) return;
    }
}

static bool ReadPositionDword(HKEY key, const wchar_t *name, DWORD &value)
{
    DWORD type = 0, size = sizeof(value);
    return RegQueryValueExW(key, name, NULL, &type, (BYTE*)&value, &size) == ERROR_SUCCESS &&
           type == REG_DWORD && size == sizeof(value);
}
static void LoadPos()
{
    const POINT primary = {0, 0};
    const RECT work = WorkAreaAt(primary);
    const int inset = S((float)(L_BALL_PAD + L_BALL / 2 + 24));
    g_flip = true;
    g_winX = FitCenter(work.right, work.left, work.right, inset, inset) - S(BallCX());
    g_winY = work.top + (work.bottom - work.top) * 3 / 5 - S(BallCY());

    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_PATH, 0, KEY_READ, &k) == ERROR_SUCCESS) {
        DWORD value = 0;
        if (ReadPositionDword(k, L"x", value)) g_winX = (int)value;
        if (ReadPositionDword(k, L"y", value)) g_winY = (int)value;
        if (ReadPositionDword(k, L"flip", value)) g_flip = value != 0;
        if (ReadPositionDword(k, L"hide_ms", value) && value <= (DWORD)INT_MAX) g_hideMs = value;
        RegCloseKey(k);
    }

    /* 优先使用数据文件里保存的位置和停留时间（放 D 盘/U 盘不怕 C 盘还原） */
    if (g_data.hasWinPos) {
        g_winX = g_data.winX;
        g_winY = g_data.winY;
        g_flip = g_data.winFlip;
    }
    if (g_data.hideMs >= 0) {
        g_hideMs = (DWORD)g_data.hideMs;
    } else {
        g_data.hideMs = (int)g_hideMs;
        g_dataDirty = true;
        Data_Save();
    }
}
static bool WritePositionDword(HKEY key, const wchar_t *name, DWORD value)
{
    return RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE*)&value, sizeof(value)) == ERROR_SUCCESS;
}

static BallPosition PositionToSave()
{
    if (g_collapsed) return ExpandedPositionFromEdge();
    return BallPosition{g_big ? g_winXSave : g_winX, g_big ? g_winYSave : g_winY, g_flip};
}

static void SavePos()
{
    const BallPosition position = PositionToSave();
    if (!g_data.hasWinPos || g_data.winX != position.x ||
        g_data.winY != position.y || g_data.winFlip != position.flip) {
        g_data.hasWinPos = true;
        g_data.winX = position.x;
        g_data.winY = position.y;
        g_data.winFlip = position.flip;
        g_dataDirty = true;
        Data_Save();
    }
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_PATH, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
        WritePositionDword(key, L"x", (DWORD)position.x);
        WritePositionDword(key, L"y", (DWORD)position.y);
        WritePositionDword(key, L"flip", position.flip ? 1 : 0);
        WritePositionDword(key, L"hide_ms", g_hideMs);
        RegCloseKey(key);
    }
}

static void ApplyHideMs(DWORD value)
{
    if (value > (DWORD)INT_MAX) {
        MessageBoxW(g_hwnd, L"停留时间过长，请输入较小的值。", L"面板停留时间", MB_ICONWARNING | MB_OK);
        return;
    }
    g_hideMs = value;
    g_resultTime = GetTickCount();
    g_data.hideMs = (int)value;
    g_dataDirty = true;
    SaveDataWithFeedback();
    SavePos();
    Render();
}
static void ClampPos()
{
    const POINT ball = BallScreenPoint();
    const RECT work = WorkAreaAt(ball);
    const int width = work.right - work.left, height = work.bottom - work.top;
    if (g_big) {
        g_winX = work.left + (width - g_W) / 2;
        g_winY = work.top + (height - g_H) / 2;
        return;
    }

    int centerX, centerY;
    if (g_collapsed) {
        g_flip = OnRightHalf(ball.x, work);
        const int insetX = (S((float)L_HANDLE_W) + 1) / 2 + S(2.0f);
        const int insetY = (S((float)L_HANDLE_H) + 1) / 2 + S(2.0f);
        centerX = FitCenter(g_flip ? work.right : work.left, work.left, work.right, insetX, insetX);
        centerY = FitCenter(ball.y, work.top, work.bottom, insetY, insetY);
    } else {
        const int radius = (S((float)L_BALL) + 1) / 2;
        const int stripSide = S((float)(L_BALL_PAD + L_BALL / 2));
        const int panelSide = S((float)(L_PANEL_W + L_GAP + L_BALL / 2));
        const bool roomForPanel = width >= stripSide + panelSide;
        centerX = FitCenter(ball.x, work.left, work.right,
                            roomForPanel ? (g_flip ? panelSide : stripSide) : radius,
                            roomForPanel ? (g_flip ? stripSide : panelSide) : radius);
        const int above = radius + S(4.0f), below = S((float)L_H) - S(BallCY());
        const bool roomForStrip = height >= above + below;
        centerY = FitCenter(ball.y, work.top, work.bottom,
                            roomForStrip ? above : radius, roomForStrip ? below : radius);
    }
    g_winX = centerX - S(BallCX());
    g_winY = centerY - S(BallCY());
}

static int ActiveSpecialDay(const SYSTEMTIME &now)
{
    const int day = g_data.specialDay;
    return day >= 1 && day <= 7 && g_data.specialDate == Data_LocalDateKey(now) ? day : 0;
}

static size_t CurrentOrNextSlot(int minute)
{
    size_t next = g_data.slots.size();
    for (size_t index = 0; index < g_data.slots.size(); ++index) {
        const auto &slot = g_data.slots[index];
        if (slot.period < 0 || slot.startMin >= slot.endMin || minute >= slot.endMin) continue;
        if (minute >= slot.startMin) return index;
        if (next == g_data.slots.size() || slot.startMin < g_data.slots[next].startMin) next = index;
    }
    return next;
}

static bool BindTempSubject(const std::wstring &subject)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    const int minute = now.wHour * 60 + now.wMinute;
    const size_t index = CurrentOrNextSlot(minute);
    if (index == g_data.slots.size()) {
        g_tempSubject.clear();
        return false;
    }
    const auto &slot = g_data.slots[index];
    g_tempSlot = LessonBinding{Data_LocalDateKey(now), slot.period, slot.startMin, slot.endMin,
                               minute < slot.startMin ? minute : slot.startMin};
    g_tempSubject = subject;
    return true;
}

static void RefreshSubject(const SYSTEMTIME &now)
{
    int period = -1;
    std::wstring subject = CurrentSubject(&period);
    g_curDate = Data_LocalDateKey(now);
    if (!g_tempSubject.empty()) {
        const int minute = now.wHour * 60 + now.wMinute;
        const size_t index = CurrentOrNextSlot(minute);
        if (g_curDate != g_tempSlot.date || minute < g_tempSlot.validFromMin || minute >= g_tempSlot.endMin ||
            index == g_data.slots.size() || g_data.slots[index].period != g_tempSlot.period ||
            g_data.slots[index].startMin != g_tempSlot.startMin || g_data.slots[index].endMin != g_tempSlot.endMin) {
            g_tempSubject.clear();
        } else {
            subject = g_tempSubject;
            if (minute >= g_tempSlot.startMin) g_tempSlot.validFromMin = g_tempSlot.startMin;
        }
    }
    g_curSubject = subject.empty() ? L"通用" : subject;
    g_curPeriod = period;
    g_specialActive = ActiveSpecialDay(now) != 0 || IsSundayAfternoon();
}

static void RefreshSubject()
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    RefreshSubject(now);
}

static void CaptureDrawContext(const SYSTEMTIME &now)
{
    RefreshSubject(now);
    g_resultDate = g_curDate;
    g_resultSubject = g_curSubject;
    const std::wstring clockText = ClockText(now.wHour, now.wMinute);
    g_resultCaption = g_resultSubject + L" · " + LivePeriodLabel() + L" · " + clockText;
    if (g_specialActive) {
        g_resultCaption += L" · 特殊";
        const int day = ActiveSpecialDay(now);
        if (day) g_resultCaption += L"(周" + IntToW(day) + L")";
    }
    if (!g_tempSubject.empty()) g_resultCaption += L" · 本节";
}

/* ---------------------------------------------------------------------
   点球抽签后的焦点归还
   背景：浮窗是 topmost + layered 的置顶工具窗，Windows 在点球/SetCapture 时
   仍可能把它提升为前台窗口，导致希沃白板退出书写/批注、PPT 放映失去键盘控制。
   做法：点球那一刻记下前台的"外部程序窗口"（PPT / 希沃等），用 PostMessage
   异步把焦点还给它。异步是为了避开鼠标消息处理期间 SetForegroundWindow 被系统
   忽略（前台锁定）；归还时用 AttachThreadInput 附加到前台线程，可靠切换。
   自己人（浮窗 / 管理窗 / 停留时间输入框）一律不作为归还目标。
   --------------------------------------------------------------------- */
#define WM_RESTORE_FOCUS (WM_APP + 0x51)

static bool IsOwnWindowForFocus(HWND h)
{
    if (!h) return true;
    if (h == g_hwnd || h == g_timeDlg) return true;
    HWND adm = Admin_Hwnd();
    if (adm && (h == adm || IsChild(adm, h))) return true;
    return false;
}

/* 持续记录"最近一次外部前台窗口"（OnFrame 每帧调用）。
   只在当前前台不是自己人时更新，这样点球瞬间浮窗即使被提为前台，
   这里仍保留着点球前那个 PPT / 希沃窗口。 */
static void TrackExternalForeground()
{
    HWND fg = GetForegroundWindow();
    if (IsOwnWindowForFocus(fg)) return;
    if (IsWindow(fg)) g_lastExternalFg = fg;
}

/* 点球时记录当时的前台外部窗口；取不到则用后备缓存 */
static void CaptureFocusOnBallDown()
{
    HWND fg = GetForegroundWindow();
    if (!IsOwnWindowForFocus(fg) && IsWindow(fg)) {
        g_focusRestore = fg;
    } else if (IsWindow(g_lastExternalFg)) {
        g_focusRestore = g_lastExternalFg;
    }
}

/* 把焦点还给它。不改变 z-order（浮窗仍是 topmost，结果照常显示在其上） */
static void RestoreFocusAfterDraw()
{
    HWND h = g_focusRestore;
    g_focusRestore = NULL;
    if (!h || !IsWindow(h) || IsIconic(h)) h = g_lastExternalFg;
    if (!h || !IsWindow(h) || IsIconic(h)) return;
    HWND fg = GetForegroundWindow();
    if (fg == h) return;                       /* 焦点本就在它上面，不必动 */

    DWORD curTid = GetCurrentThreadId();
    DWORD fgTid  = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
    DWORD dstTid = GetWindowThreadProcessId(h, NULL);
    bool attFg = false, attDst = false;
    if (fgTid && fgTid != curTid)
        attFg = (AttachThreadInput(curTid, fgTid, TRUE) != FALSE);
    if (dstTid && dstTid != curTid && dstTid != fgTid)
        attDst = (AttachThreadInput(curTid, dstTid, TRUE) != FALSE);

    SetForegroundWindow(h);
    if (GetForegroundWindow() != h) {
        /* 仅发送单次 Alt 抬起以绕过后台前台锁，不触发菜单或翻页副作用 */
        INPUT ip = {};
        ip.type = INPUT_KEYBOARD;
        ip.ki.wVk = VK_MENU;
        ip.ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(1, &ip, sizeof(INPUT));
        SetForegroundWindow(h);
    }

    if (attDst) AttachThreadInput(curTid, dstTid, FALSE);
    if (attFg)  AttachThreadInput(curTid, fgTid, FALSE);
}

/* V3.1.0 使用偏好：按科目决定浮窗收起为边缘把手，还是自动展开整颗球。
   规则（已与用户确认）：
     - 按科目命中隐藏名单 → 收起；否则正常展开；
     - 本节内手动点开把手 → 强制展开，到下一节自动失效、重新判定；
     - 抽奖大窗期间不自动收起（动画自己管窗口）。
   返回 true 表示状态变化、调用方需要 Render。 */
static bool RefreshCollapse()
{
    if (g_lotteryAnim || g_big) return false;

    /* 换节：本节手动展开的强制标记作废，下一节按偏好重新判定。
       （手动收起 g_manualCollapsed 不随换节失效，直到手动展开或重启。） */
    if (g_collapseDate != g_curDate || g_collapsePeriod != g_curPeriod) {
        g_collapseDate = g_curDate;
        g_collapsePeriod = g_curPeriod;
        g_collapseForced = false;
    }

    bool want = g_manualCollapsed ||
                (SubjectIsHidden(g_curSubject) && !g_collapseForced);
    if (want == g_collapsed) return false;

    if (want) {
        /* 收起：把手吸附到就近屏幕边缘；结果面板一并撤掉 */
        g_collapsed = true;
        ClampPos();     /* 与拖动把手一样，按当前显示器的工作区贴边 */
        g_drawing       = false;
        g_result        = -1;
        g_prevResult    = -1;
        g_dualPanel     = false;
        g_dualAnimStart = 0;
        g_target        = 0;
        g_progress      = 0.0;
        g_animDur       = 0;
    } else {
        /* 展开：从把手当前所在的屏幕侧就近展开 */
        RestoreBallFromEdge();
    }
    return true;
}

/* 点把手 / 右键菜单抽签：本节强制把整颗球放出来 */
static void OpenCollapsedForThisPeriod()
{
    RefreshSubject();
    if (g_collapsed) RestoreBallFromEdge();
    g_collapseForced = true;
    g_collapseDate = g_curDate;
    g_collapsePeriod = g_curPeriod;
    g_manualCollapsed = false;     /* 手动展开 = 取消手动收起 */
}

static void StartDraw()
{
    if (g_drawing || g_lotteryAnim) return;
    if (g_collapsed) OpenCollapsedForThisPeriod();   /* 收起态下抽签先展开整颗球 */
    UpdateFlip();                  /* 按球当前位置确定面板往哪边弹 */

    /* 上一次结果框尚未自动收起时再点抽人：旧框上移并双框缩小显示 */
    if (!g_lotteryMode && g_target == 1 && g_progress > 0.2 && g_result > 0) {
        const bool wasDual = (g_dualPanel && g_prevResult > 0);
        g_prevResult    = g_result;
        g_prevSubject   = g_resultSubject;
        g_prevCaption   = g_resultCaption;
        g_prevDate      = g_resultDate;
        g_dualPanel     = true;
        g_dualAnimStart = wasDual ? 0 : GetTickCount();
    } else {
        g_prevResult    = -1;
        g_dualPanel     = false;
        g_dualAnimStart = 0;
    }

    SYSTEMTIME now;
    GetLocalTime(&now);
    CaptureDrawContext(now);
    g_drawing   = true;
    g_result    = -1;
    SetPanelTarget(1);
    g_drawStart = GetTickCount();
    /* 异步归还焦点给点球前的前台程序（PPT / 希沃），让自己不再占着焦点。 */
    PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
}

static void FinishDraw()
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (Data_LocalDateKey(now) != g_resultDate) CaptureDrawContext(now);
    const int sid = DrawStudent(g_resultSubject, NULL);
    g_result = sid > 0 ? sid : 0;
    g_drawing    = false;
    SetPanelTarget(1);
    g_resultTime = GetTickCount();
    if (g_lotteryMode && g_result > 0) {
        EnterLottery();
        if (g_big) ClampPos();
    }
    PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
}

static void ClosePanel()
{
    g_drawing       = false;
    g_result        = -1;
    g_prevResult    = -1;
    g_dualPanel     = false;
    g_dualAnimStart = 0;
    SetPanelTarget(0);
}

/* ---------------------------------------------------------------------
   6.2) 周期性重申置顶
   背景：希沃白板等教学软件在全屏授课时自己也会 SetWindowPos(HWND_TOPMOST)，
        置顶窗口处于同一层级时，谁最后被激活谁在上面 —— 于是会把浮窗盖住。
        这里每隔 TOPMOST_MS 把窗口重新提到置顶层最上面一次，把置顶抢回来。
        用 SWP_NOACTIVATE 保证不抢前台焦点，SWP_NOMOVE|SWP_NOSIZE 保证
        不干扰 UpdateLayeredWindow 自己管理的位置。
   --------------------------------------------------------------------- */
static void KeepOnTop()
{
    /* 管理窗口开着的时候不要抢，否则浮窗会盖在教学窗口的管理界面上 */
    if (g_adminOpen) return;
    /* 输入框开着时更不能抢：它靠“浮窗垫在下面”才能露出来（见 AskHideMs） */
    if (g_timeDlg) return;
    /* 面板滑动中不重排 z-order：SetWindowPos 会触发一次 DWM 重合成，动画里就是一次卡顿 */
    if (g_animDur > 0) return;

    DWORD now = GetTickCount();
    if (now - g_lastTop < TOPMOST_MS) return;
    g_lastTop = now;
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
}

/* ---------------------------------------------------------------------
   6.5) 每帧推进（由消息循环超时驱动，不依赖 WM_TIMER）
   --------------------------------------------------------------------- */
static void OnFrame()
{
    TrackExternalForeground();   /* 维护"最近外部前台窗口"，供抽签后焦点归还兜底 */
    KeepOnTop();          /* 先重申一次置顶，防止被希沃等置顶窗口盖住 */
    Admin_Tick();         /* 管理界面的「Ctrl+滚轮缩放」延迟合并，到点才重建 */

    bool changed = false;

    DWORD nowF = GetTickCount();
    float dt = (float)(nowF - g_lastFrame) / 1000.0f;
    if (dt < 0) dt = 0; if (dt > 0.1f) dt = 0.1f;
    g_lastFrame = nowF;

    /* 每秒重算当前科目 + 检测 TXT 外部热重载 + 刷新底部状态条 */
    if (GetTickCount() - g_lastClock >= 1000) {
        g_lastClock = GetTickCount();
        if (!g_drawing && !g_lotteryAnim && Data_ReloadIfChanged()) {
            if (g_data.hideMs >= 0) g_hideMs = (DWORD)g_data.hideMs;
            changed = true;
        }
        std::wstring oldSub = g_curSubject;
        int          oldPer = g_curPeriod;
        SYSTEMTIME st;
        GetLocalTime(&st);
        RefreshSubject(st);
        std::wstring key = g_curSubject + L"|" + IntToW(g_curPeriod) + L"|" + IntToW(g_curDate)
                         + L"|" + IntToW(st.wHour * 60 + st.wMinute) + (g_tempSubject.empty() ? L"" : L"|本节");
        if (key != g_stripKey) { g_stripKey = key; changed = true; }
        if (oldSub != g_curSubject || oldPer != g_curPeriod) changed = true;
    }
    /* 使用偏好：偏好页改了隐藏科目、或跨了节次都会在这里被感知到并即时重绘 */
    if (RefreshCollapse()) changed = true;
    if (g_animDur > 0) {
        DWORD e = GetTickCount() - g_animStart;
        double t = (double)e / (double)g_animDur;
        if (t >= 1.0) {
            g_progress = (double)g_target;
            g_animDur  = 0;
            g_syncFrame = true;        /* 收尾帧等一次合成，末帧立即落地不糊 */
        } else {
            g_progress = g_animFrom + ((double)g_target - g_animFrom) * easeOut(t);
        }
        changed = true;
    }
    if (g_dualPanel && g_dualAnimStart != 0) {
        if (GetTickCount() - g_dualAnimStart >= DUAL_ANIM_MS) {
            g_dualAnimStart = 0;
            g_syncFrame = true;
        }
        changed = true;
    }
    if (g_drawing) {
        g_spin += SPIN_STEP;
        if (g_spin > 6.2831853f) g_spin -= 6.2831853f;
        changed = true;
        if (GetTickCount() - g_drawStart >= DRAW_MS) {   /* 原 sleep(1) */
            FinishDraw();
            changed = true;
        }
    }
    /* 抽奖动画进行中：推进粒子，到时退出大窗 */
    if (g_lotteryAnim) {
        UpdateLotteryParticles(dt);
        float lt = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
        if (lt > LOTTERY_SEC) { ExitLottery(); ClampPos(); ClosePanel(); PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0); }
        changed = true;
    }
    if (!g_lotteryAnim && !g_drawing && g_target == 1 &&
        g_hideMs > 0 && GetTickCount() - g_resultTime >= g_hideMs) {
        ClosePanel();
        changed = true;
    }
    if (changed) Render();
}

/* ---------------------------------------------------------------------
   7) 窗口过程
   --------------------------------------------------------------------- */
/* --- 面板停留时间：自由输入（右键菜单 → 面板停留时间…） -----------------
   不预设档位，用户直接填秒数；0 表示一直显示、不自动收起。
   用自建的小模态窗（不是 .rc 对话框模板），保证与主程序一样可单文件编译。 */
static std::wstring HideText(DWORD ms)
{
    if (ms == 0) return L"不自动收起";
    if (ms >= 60000 && ms % 60000 == 0) return IntToW(int(ms / 60000)) + L" 分钟";
    return IntToW(int(ms / 1000 + (ms % 1000 != 0))) + L" 秒";
}

static const wchar_t *kTimeCls = L"ChouXuehaoTimeDlg";
static bool  g_timeOk   = false;
static DWORD g_timeVal  = 0;

static LRESULT CALLBACK TimeDlgProc(HWND h, UINT m, WPARAM wParam, LPARAM lParam)
{
    switch (m) {
    case WM_CREATE: {
        HINSTANCE hi = GetModuleHandleW(NULL);
        struct { const wchar_t *t; int x, y, w, h; } st[] = {
            { L"结果面板停留多久后自动收起？",           18, 16, 394, 22 },
            { L"秒（0 = 一直显示；300 = 5 分钟）",       136, 52, 276, 22 },
        };
        for (int i = 0; i < 2; ++i) {
            HWND c = CreateWindowExW(0, L"STATIC", st[i].t, WS_CHILD | WS_VISIBLE,
                                     S((float)st[i].x), S((float)st[i].y),
                                     S((float)st[i].w), S((float)st[i].h), h, NULL, hi, NULL);
            SendMessageW(c, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        }
        g_timeEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
                        S(18.0f), S(48.0f), S(110.0f), S(26.0f), h, (HMENU)100, hi, NULL);
        SendMessageW(g_timeEdit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        SendMessageW(g_timeEdit, EM_SETLIMITTEXT, 6, 0);

        HWND b1 = CreateWindowExW(0, L"BUTTON", L"确定",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                        S(250.0f), S(92.0f), S(76.0f), S(28.0f), h, (HMENU)1, hi, NULL);
        HWND b2 = CreateWindowExW(0, L"BUTTON", L"取消",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                        S(334.0f), S(92.0f), S(76.0f), S(28.0f), h, (HMENU)2, hi, NULL);
        SendMessageW(b1, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        SendMessageW(b2, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
        return 0;
    }
    case WM_COMMAND: {
        int id = (int)LOWORD(wParam);
        if (id == 1) {                                  /* 确定 */
            BOOL ok = FALSE;
            UINT v = GetDlgItemInt(h, 100, &ok, FALSE);
            if (!ok) v = 0;                             /* 空/非法输入按「一直显示」处理 */
            if (v > 604800) v = 604800;                 /* 上限 7 天，防止手误输入离谱值 */
            g_timeVal = (DWORD)v * 1000;
            g_timeOk  = true;
            DestroyWindow(h);
        } else if (id == 2) {                           /* 取消 / ESC */
            DestroyWindow(h);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_timeEdit = NULL;
        return 0;
    }
    return DefWindowProcW(h, m, wParam, lParam);
}

static bool RegisterTimeDlg()
{
    WNDCLASSEXW wc;
    if (GetClassInfoExW(GetModuleHandleW(NULL), kTimeCls, &wc)) return true;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = TimeDlgProc;
    wc.hInstance     = GetModuleHandleW(NULL);
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = kTimeCls;
    return RegisterClassExW(&wc) != 0;
}

/* 弹出输入框（模态，但内部用 PeekMessage + OnFrame 维持主界面动画不卡） */
static bool AskHideMs(DWORD cur, DWORD *out)
{
    if (!RegisterTimeDlg()) return false;
    g_timeOk  = false;
    g_timeVal = cur;

    const int cw = S(430.0f), ch = S(132.0f);
    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_TOPMOST;
    RECT rc = { 0, 0, cw, ch };
    AdjustWindowRectEx(&rc, st, FALSE, ex);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;

    /* 放在球旁边（不遮球），哪边都放不下就盖在球上居中；纵向对齐球心并夹到屏内 */
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int px, py;
    int bw = g_W, bh = S((float)L_H);
    px = g_winX + bw + S(8.0f);
    py = g_winY + S(BallCY()) - wh / 2;
    if (px + ww > vx + vw) px = g_winX - ww - S(8.0f);
    if (px < vx) { px = g_winX + (bw - ww) / 2; py = g_winY + (bh - wh) / 2; }
    if (py < vy) py = vy;
    if (py > vy + vh - wh) py = vy + vh - wh;

    g_timeDlg = CreateWindowExW(ex, kTimeCls, L"面板停留时间", st,
                                px, py, ww, wh, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_timeDlg) return false;

    const std::wstring seconds = IntToW(int(cur / 1000 + (cur % 1000 != 0)));
    SetWindowTextW(g_timeEdit, seconds.c_str());
    ShowWindow(g_timeDlg, SW_SHOW);
    UpdateWindow(g_timeDlg);
    /* 浮窗是 TOPMOST，会把普通置顶的输入框盖住：把浮窗垫到输入框下面。
       垫下去之后把输入框抢到前台，保证直接敲数字/回车就能用。 */
    SetWindowPos(g_hwnd, g_timeDlg, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(g_timeDlg);
    SetFocus(g_timeEdit);
    SendMessageW(g_timeEdit, EM_SETSEL, 0, -1);

    while (IsWindow(g_timeDlg)) {
        MSG msg;
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                /* 主窗口被关掉时从这里退出：先把输入框销毁，再让主循环跟着退，
                   否则 g_timeDlg 被置空、窗口却还在，句柄就漏了 */
                if (IsWindow(g_timeDlg)) DestroyWindow(g_timeDlg);
                PostQuitMessage(0);
                break;
            }
            if (!IsDialogMessageW(g_timeDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else {
            OnFrame();              /* 维持浮窗动画 / 自动收起逻辑 */
            Sleep(8);
        }
    }
    g_timeDlg = NULL;
    /* 输入框关掉后把浮窗提回置顶层：刚才为了不挡住输入框被垫到了它下面 */
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    if (g_timeOk && out) *out = g_timeVal;
    return g_timeOk;
}

static void ShowMenu()
{
    SYSTEMTIME menuTime;
    GetLocalTime(&menuTime);
    RefreshSubject(menuTime);
    const int specialDay = ActiveSpecialDay(menuTime);
    POINT pt;
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"再抽一次");
    AppendMenuW(menu, MF_STRING, 2, L"收起面板");
    /* V3.1.0 手动收起/展开：收起后浮窗变成屏幕边缘的「>」把手，
       点把手或再用本菜单即可展开。手动收起跨节保持，直到手动展开或重启。 */
    if (!g_collapsed) AppendMenuW(menu, MF_STRING, 330, L"收起浮窗（贴到屏幕边）");
    else              AppendMenuW(menu, MF_STRING, 331, L"展开浮窗");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);

    /* 面板停留时间：自由输入，无需登录，改完立即生效并记住 */
    {
        std::wstring hl = L"面板停留时间…（当前 ";
        hl += HideText(g_hideMs);
        hl += L"）";
        AppendMenuW(menu, MF_STRING, 320, hl.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);

    /* 「选择科目」子菜单已按需求移除：不再提供手动锁定科目，
       科目一律由课表/特殊模式自动决定（data 里的 locked 字段保留以兼容旧数据文件）。 */

    /* 特殊模式子菜单：
       ① 手动选课表（应对调休 / 单双周轮换）
       ② 当堂科目：直接指定「这一节上什么课」（可与①叠加：按某天课表走，但本节改成指定科目）
       两者都无需登录 */
    HMENU spm = CreatePopupMenu();
    static const wchar_t *kWd[] = { L"周一", L"周二", L"周三", L"周四", L"周五", L"周六", L"周日" };
    AppendMenuW(spm, MF_STRING | (specialDay == 0 ? MF_CHECKED : 0),
                210, L"跟随实际日期");
    AppendMenuW(spm, MF_SEPARATOR, 0, NULL);
    for (int d = 1; d <= 7; ++d) {
        UINT f = MF_STRING | (specialDay == d ? MF_CHECKED : 0);
        AppendMenuW(spm, f, 210 + (UINT)d, kWd[d - 1]);
    }
    AppendMenuW(spm, MF_SEPARATOR, 0, NULL);
    /* 「当堂科目」：不管课表和时间，直接指定这一节上什么课（仅本节，下节自动恢复） */
    HMENU cm = CreatePopupMenu();
    AppendMenuW(cm, MF_STRING | (g_tempSubject.empty() ? MF_CHECKED : 0),
                220, L"跟随课表（不指定）");
    AppendMenuW(cm, MF_SEPARATOR, 0, NULL);
    for (size_t i = 0; i < g_data.subjects.size(); ++i) {
        UINT f = MF_STRING;
        if (g_tempSubject == g_data.subjects[i]) f |= MF_CHECKED;
        /* 命令号从 400 起，上限 1000 个科目（原来用 221 起、只留了 19 个号，
           科目一多就会撞到别的命令号或直接被判为无效，点了没反应）。
           WM_COMMAND 的 wParam 只有低 16 位，1400 远在安全范围内。 */
        const UINT CM_SUBJECT_BASE = 400;
        if (i >= 1000) break;
        AppendMenuW(cm, f, CM_SUBJECT_BASE + (UINT)i, g_data.subjects[i].c_str());
    }
    AppendMenuW(spm, MF_POPUP, (UINT_PTR)cm, L"当堂科目（这节上什么）");
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)spm, L"特殊模式（手动课表·当堂科目）");

    AppendMenuW(menu, MF_STRING | (g_lotteryMode ? MF_CHECKED : 0), 5, L"抽奖模式");
    AppendMenuW(menu, MF_STRING, 6, L"重置所有科目的已抽记录");
    AppendMenuW(menu, MF_STRING | (Data_AutoStartIsOn() ? MF_CHECKED : 0), 7, L"开机自动启动");

    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 3, L"管理登录…");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, 4, L"退出");

    CaptureFocusOnBallDown();
    SetForegroundWindow(g_hwnd);
    PostMessage(g_hwnd, WM_NULL, 0, 0);
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, g_hwnd, NULL);
    DestroyMenu(menu);

    if (cmd == 1) {
        StartDraw();
    } else if (cmd == 2) {
        if (g_lotteryAnim) { ExitLottery(); ClampPos(); }
        ClosePanel();
    } else if (cmd == 330) {
        /* 手动收起：把手贴到就近屏幕边缘；跨节保持，直到手动展开或重启 */
        g_manualCollapsed = true;
        if (RefreshCollapse()) Render();
    } else if (cmd == 331) {
        /* 手动展开：球回到收起前的位置，本节内不再被自动收起 */
        g_manualCollapsed = false;
        OpenCollapsedForThisPeriod();
        Render();
    } else if (cmd == 3) {
        Admin_Open(g_hwnd);
    } else if (cmd == 4) {
        DestroyWindow(g_hwnd);
    } else if (cmd >= 210 && cmd <= 217) {
        Data_SetSpecialDay(cmd - 210);
        SaveDataWithFeedback();
        RefreshSubject();
        Render();
    } else if (cmd == 220) {
        g_tempSubject.clear();                  /* 当堂科目：取消临时覆盖，跟随课表 */
        RefreshSubject();
        Render();
    } else if (cmd >= 400 && cmd < 400 + 1000) {   /* 当堂科目（菜单里的命令号见 ShowMenu） */
        size_t idx = (size_t)(cmd - 400);           /* 临时指定这一节上什么课 */
        if (idx < g_data.subjects.size()) {
            if (!BindTempSubject(g_data.subjects[idx])) {
                MessageBoxW(g_hwnd, L"今天已没有正在上或即将开始的课，未指定当堂科目。",
                            L"当堂科目", MB_ICONINFORMATION | MB_OK);
            }
            RefreshSubject();
            Render();
        }
    } else if (cmd == 320) {
        DWORD got = g_hideMs;
        if (AskHideMs(g_hideMs, &got)) {
            ApplyHideMs(got);
        }
    } else if (cmd == 5) {
        g_lotteryMode = !g_lotteryMode;
        Render();
    } else if (cmd == 6) {
        Data_ResetDraws();
        Render();
    } else if (cmd == 7) {
        const bool enable = !Data_AutoStartIsOn();
        const bool changed = Data_AutoStartSet(enable) && Data_AutoStartIsOn() == enable;
        const wchar_t *message = changed ? (enable ? L"已启用开机自动启动。" : L"已关闭开机自动启动。")
                                         : L"未能更改开机自动启动。请检查当前用户的注册表权限和系统策略。";
        MessageBoxW(g_hwnd, message, L"开机自动启动", MB_OK | (changed ? MB_ICONINFORMATION : MB_ICONWARNING));
        Render();
    }
    if (cmd != 3 && cmd != 4 && cmd != 320) {
        PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
    }
}

static bool HitWrong(int x, int y)
{
    if (g_result <= 0 || g_resultDate != g_curDate || g_drawing || g_lotteryAnim || !g_target) return false;
    if (g_progress < 0.9) return false;          /* 面板未完全展开不响应 */
    float wx, wy, ww, wh;
    if (g_dualPanel && g_prevResult > 0) {
        float ax, topY, botY, rw, subH;
        DualPanelRects(ax, topY, botY, rw, subH);
        CardWrongBtnRect(ax, botY, rw, subH, true, wx, wy, ww, wh);
    } else {
        WrongBtnRect(wx, wy, ww, wh);
    }
    return HitRectPad(x, y, wx, wy, ww, wh, S(2.0f));
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    /* 「面板停留时间」输入框是自定义模态循环（见 AskHideMs），不是系统模态框，
       浮窗本身照样能收鼠标消息。不挡一道的话，用户点到球就会在对话框背后
       开始抽签，结果出现在被盖住的浮窗上，很莫名其妙。 */
    if (g_timeDlg) {
        switch (msg) {
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_RBUTTONDBLCLK:
        case WM_MOUSEMOVE:   case WM_SETCURSOR:
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        }
    }

    switch (msg) {
    /* 点球抽签后异步归还焦点：把前台还给 PPT / 希沃 */
    case WM_RESTORE_FOCUS:
        RestoreFocusAfterDraw();
        return 0;

    case WM_LBUTTONDOWN: {
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        if (g_lotteryAnim) { g_mouseDown = false; return 0; }  /* 抽奖动画中忽略点击 */
        g_mouseDown = true;
        g_dragging  = false;
        g_downBall  = HitBall(x, y);
        g_downPanel = HitPanel(x, y);
        g_pressWrong = g_downPanel && HitWrong(x, y);
        g_pressClose = g_downPanel && HitClose(x, y);
        g_pressPrevWrong = g_downPanel && HitPrevWrong(x, y);
        g_pressPrevClose = g_downPanel && HitPrevClose(x, y);
        if (g_pressWrong || g_pressClose || g_pressPrevWrong || g_pressPrevClose) Render();
        if (g_downBall || g_downPanel) CaptureFocusOnBallDown();
        GetCursorPos(&g_ptDown);
        g_dragBallStart = BallScreenPoint();
        if (g_downBall) SetCapture(hwnd);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (g_mouseDown && g_downBall && !g_dragging) {
            POINT p;
            GetCursorPos(&p);
            int dx = p.x - g_ptDown.x, dy = p.y - g_ptDown.y;
            if (abs(dx) > S(TAP_SLOP) || abs(dy) > S(TAP_SLOP)) g_dragging = true;
        }
        if (g_mouseDown && g_dragging) {
            POINT p;
            GetCursorPos(&p);
            g_winX = g_dragBallStart.x + (p.x - g_ptDown.x) - S(BallCX());
            g_winY = g_dragBallStart.y + (p.y - g_ptDown.y) - S(BallCY());
            UpdateFlip();
            Render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        if (g_mouseDown) {
            g_mouseDown = false;
            g_pressWrong = false;
            g_pressClose = false;
            g_pressPrevWrong = false;
            g_pressPrevClose = false;
            if (GetCapture() == hwnd) ReleaseCapture();
            bool click = !g_dragging;   /* 位移未超过阈值即视为点击 */
            if (click) {
                if (g_downBall) {
                    if (g_collapsed) {
                        /* 收起态把手：点它只把整颗球放出来（本节有效），不抽签 */
                        OpenCollapsedForThisPeriod();
                        Render();
                        PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
                    } else {
                        /* 球：始终只抽签。重复/抖动事件会被 g_drawing 挡掉，不会把面板关掉 */
                        StartDraw();
                    }
                } else if (g_downPanel) {
                    if (HitPrevClose(x, y)) {
                        g_dualPanel = false;
                        g_prevResult = -1;
                        g_dualAnimStart = 0;
                        Render();
                    } else if (HitPrevWrong(x, y)) {
                        SYSTEMTIME now;
                        GetLocalTime(&now);
                        if (Data_LocalDateKey(now) == g_prevDate) {
                            Data_BumpWrong(g_prevSubject, g_prevResult);
                            if (g_dataDirty) SaveDataWithFeedback();
                        } else {
                            RefreshSubject(now);
                            MessageBoxW(hwnd, L"该结果已跨日，未调整权重或今天的已抽记录。",
                                        L"答错加权", MB_ICONINFORMATION | MB_OK);
                        }
                        Render();
                    } else if (HitClose(x, y)) {
                        ClosePanel();    /* 右上角叉叉：关掉面板 */
                        Render();
                    } else if (HitWrong(x, y)) {
                        SYSTEMTIME now;
                        GetLocalTime(&now);
                        if (Data_LocalDateKey(now) == g_resultDate) {
                            Data_BumpWrong(g_resultSubject, g_result);
                            if (g_dataDirty) SaveDataWithFeedback();
                        } else {
                            RefreshSubject(now);
                            MessageBoxW(hwnd, L"结果已跨日，未调整权重或今天的已抽记录。",
                                        L"答错加权", MB_ICONINFORMATION | MB_OK);
                        }
                        Render();
                    } else {
                        ClosePanel();    /* 点面板空白处：收起 */
                        Render();
                    }
                    PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
                }
            } else {
                ClampPos();
                SavePos();
                Render();
                PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
            }
            g_dragging = false;
        }
        return 0;
    }
    case WM_RBUTTONUP:
        ShowMenu();
        return 0;

    /* 左键点击（抽签）不激活本窗口：否则会打断希沃白板的书写/批注模式。
       右键要弹菜单，必须让窗口成为前台，否则菜单点外面不消失，所以放行激活。
       注意 MA_NOACTIVATE 只影响激活，鼠标消息照常送达，抽签不受影响。 */
    case WM_MOUSEACTIVATE:
        if ((UINT)HIWORD(lParam) == WM_RBUTTONDOWN) return MA_ACTIVATE;
        return MA_NOACTIVATE;

    case WM_NCHITTEST: {
        POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &p);
        if (HitBall(p.x, p.y) || HitPanel(p.x, p.y)) return HTCLIENT;
        return HTTRANSPARENT;
    }
    case WM_SETCURSOR: {
        POINT p;
        GetCursorPos(&p);
        ScreenToClient(hwnd, &p);
        if (HitBall(p.x, p.y) || HitPanel(p.x, p.y)) {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }
        break;
    }
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (g_hwnd == hwnd && (msg == WM_DISPLAYCHANGE || wParam == SPI_SETWORKAREA)) {
            UpdateFlip();
            Render();
        }
        break;
    case WM_DESTROY:
        SavePos();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hwnd, msg, wParam, lParam);
}

/* ---------------------------------------------------------------------
   8) 入口
   --------------------------------------------------------------------- */
/* 这套老 MinGW 的 user32 导入库里没有 SetProcessDPIAware 符号，
   改成运行时从 user32.dll 里取函数地址：行为与原写法一致，
   且换成任何工具链都能编过。 */
static void EnableDPIAwareness()
{
    typedef BOOL (WINAPI *PFN_SetProcessDPIAware)(void);
    HMODULE h = GetModuleHandleW(L"user32.dll");
    if (!h) h = LoadLibraryW(L"user32.dll");
    if (!h) return;
    PFN_SetProcessDPIAware fn =
        (PFN_SetProcessDPIAware)GetProcAddress(h, "SetProcessDPIAware");
    if (fn) fn();
}

/* 浮窗字体：整套字体都创建成功才保留，否则换下一个字体族。 */
static void FreeFloatFonts()
{
    delete g_fontBig;       g_fontBig = NULL;
    delete g_fontSmall;     g_fontSmall = NULL;
    delete g_fontBall;      g_fontBall = NULL;
    delete g_fontTiny;      g_fontTiny = NULL;
    delete g_fontName;      g_fontName = NULL;
    delete g_fontGiant;     g_fontGiant = NULL;
    delete g_fontGiantGlow; g_fontGiantGlow = NULL;
    delete g_fontDualNum;   g_fontDualNum = NULL;
    delete g_fontDualName;  g_fontDualName = NULL;
    delete g_fontDualTiny;  g_fontDualTiny = NULL;
    delete g_family;        g_family = NULL;
}

static Font *MakeFloatFont(float size, bool bold = false)
{
    if (bold) {
        Font *font = new Font(g_family, S(size), FontStyleBold, UnitPixel);
        if (font && font->GetLastStatus() == Ok) return font;
        delete font;     /* 粗体创建失败，退回常规字形 */
    }
    Font *font = new Font(g_family, S(size), FontStyleRegular, UnitPixel);
    if (font && font->GetLastStatus() == Ok) return font;
    delete font;
    return NULL;
}

/* 接管传入的字体族，失败时一并释放。 */
static bool TryFloatFonts(FontFamily *family)
{
    if (!family || !family->IsAvailable()) {
        delete family;
        return false;
    }
    g_family = family;
    const bool bold = family->IsStyleAvailable(FontStyleBold) != FALSE;
    g_fontBig       = MakeFloatFont(38.0f, bold);
    g_fontSmall     = MakeFloatFont(15.0f);
    g_fontBall      = MakeFloatFont(24.0f, bold);
    g_fontTiny      = MakeFloatFont(13.0f);
    g_fontName      = MakeFloatFont(26.0f, bold);
    g_fontGiant     = MakeFloatFont(96.0f, bold);
    g_fontGiantGlow = MakeFloatFont(112.0f, bold);
    g_fontDualNum   = MakeFloatFont(24.0f, bold);
    g_fontDualName  = MakeFloatFont(18.0f, bold);
    g_fontDualTiny  = MakeFloatFont(11.0f);
    if (g_fontBig && g_fontSmall && g_fontBall && g_fontTiny && g_fontName &&
        g_fontGiant && g_fontGiantGlow && g_fontDualNum && g_fontDualName && g_fontDualTiny) return true;
    FreeFloatFonts();
    return false;
}

static bool InitFloatFonts()
{
    static const wchar_t *const names[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimSun",
        L"Noto Sans CJK SC", L"Noto Sans SC", L"Source Han Sans SC",
        L"SimHei", L"DengXian", L"WenQuanYi Micro Hei", L"Noto Serif CJK SC"
    };
    for (const wchar_t *name : names) {
        if (TryFloatFonts(new FontFamily(name))) return true;
    }

    /* 系统字体族由 GDI+ 管理，只接管克隆件。 */
    const FontFamily *const generic[] = {
        FontFamily::GenericSansSerif(), FontFamily::GenericSerif(), FontFamily::GenericMonospace()
    };
    for (const FontFamily *family : generic) {
        if (family && TryFloatFonts(family->Clone())) return true;
    }
    return false;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int)
{
    /* ---------------- 单实例保护 ----------------
       命名互斥量：已有一个浮窗在跑时，第二个实例只把旧浮窗提到置顶最上面
       然后直接退出，避免双击两次出现两个球叠在一起。
       互斥量句柄故意不释放（进程退出时操作系统自动回收），
       只要第一个实例活着，句柄就被占着。 */
    if (!wcsstr(GetCommandLineW(), L"--preview-")) {   /* 调试入口允许多开 */
        HANDLE mu = CreateMutexW(NULL, TRUE, L"ChouXuehao_SingleInstance");
        if (mu && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND prev = FindWindowW(L"ChouXuehaoBall", NULL);
            if (prev) {
                ShowWindow(prev, SW_SHOWNOACTIVATE);
                SetWindowPos(prev, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
            if (mu) CloseHandle(mu);
            return 0;
        }
        /* mu 为 NULL（极少见）：拿不到互斥量就按老行为放行，别拦着程序启动 */
    }

    EnableDPIAwareness();
    TimerPrecision(true);        /* 1ms 定时器精度：动画帧间隔才稳得住 */
    HDC screen = GetDC(NULL);
    g_scale = GetDeviceCaps(screen, LOGPIXELSX) / 96.0f;
    ReleaseDC(NULL, screen);

    g_W = S((float)L_W);
    g_H = S((float)L_HWIN);

    /* 加载数据：优先 exe 同目录的 chouxuehao-data.txt；
       没有就找 exe 里的固化快照；再没有就用预置示例数据并自动写出文件。 */
    if (!Data_Bootstrap()) {
        TimerPrecision(false);
        std::wstring msg = L"无法读取或初始化点名数据，程序未启动。\n请检查 chouxuehao-data.txt 和目录权限。如需恢复，请先保留原文件，再检查 .bak 备份。";
        if (!g_lastDataError.empty()) msg += L"\n\n详细原因：" + g_lastDataError;
        MessageBoxW(NULL, msg.c_str(), L"抽学号 · 数据加载失败", MB_ICONERROR | MB_OK);
        return 1;
    }

    GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    /* 启动失败就别往下走了：后面每一个 new Font / new Bitmap 都会失效，
       而且 GdiplusShutdown(0) 的行为没有定义 */
    if (GdiplusStartup(&token, &gsi, NULL) != Ok || token == 0) {
        TimerPrecision(false);
        MessageBoxW(NULL, L"GDI+ 初始化失败，程序无法启动。", L"抽学号", MB_ICONERROR | MB_OK);
        return 1;
    }

    if (!InitFloatFonts()) {
        GdiplusShutdown(token);
        TimerPrecision(false);
        MessageBoxW(NULL, L"无法创建浮窗字体，请检查系统字体。", L"抽学号", MB_ICONERROR | MB_OK);
        return 1;
    }

    LoadPos();
    ClampPos();

    WNDCLASSEXW wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursor(NULL, IDC_HAND);
    wc.hIcon         = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.hIconSm       = LoadIconW(hInstance, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"ChouXuehaoBall";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        L"ChouXuehaoBall", L"抽学号",
        WS_POPUP,
        g_winX, g_winY, g_W, g_H,
        NULL, NULL, hInstance, NULL);
    if (!g_hwnd) {
        FreeFloatFonts();
        GdiplusShutdown(token);
        TimerPrecision(false);
        return 1;
    }

    screen = GetDC(NULL);
    g_memDC = CreateCompatibleDC(screen);
    ReleaseDC(NULL, screen);
    /* 创建 DIB + PARGB 位图（抽奖大窗可重复调用）。内存/显存不足时会失败，
       此时窗口是空的，宁可明确告诉用户也不要留个看不见的窗口 */
    if (!g_memDC || !AllocBuffers()) {
        MessageBoxW(NULL, L"创建绘图缓冲区失败（内存不足？），程序无法启动。",
                    L"抽学号", MB_ICONERROR | MB_OK);
        DestroyWindow(g_hwnd);
        FreeFloatFonts();
        GdiplusShutdown(token);
        TimerPrecision(false);
        return 1;
    }

    RefreshSubject();          /* 先按本机时间定一次当前科目 */
    RefreshCollapse();         /* V3.1.0：启动时按偏好判定收起/展开 */
    g_lastFrame = GetTickCount();
    ShowWindow(g_hwnd, SW_SHOWNA);
    Render();

    const wchar_t *args = GetCommandLineW();
    const bool previewLottery = wcsstr(args, L"--preview-lottery") != NULL;
    const bool previewTop = wcsstr(args, L"--preview-top") != NULL;
    const bool previewRight = wcsstr(args, L"--preview-right") != NULL;
    const bool previewLeft = wcsstr(args, L"--preview-left") != NULL;
    if (previewLottery || previewTop || previewRight || previewLeft) {
        if (g_collapsed) OpenCollapsedForThisPeriod();
        const RECT work = WorkAreaAt(BallScreenPoint());
        if (previewRight || previewLeft) {
            g_flip = previewRight;
            g_winX = (previewRight ? work.right - 1 : work.left) - S(BallCX());
            g_winY = work.top + (work.bottom - work.top) / 2 - S(BallCY());
        }
        if (previewTop) g_winY = work.top - S(BallCY());
        const bool previousMode = g_lotteryMode;
        g_lotteryMode = previewLottery;
        StartDraw();
        g_progress = 1.0;
        g_animDur = 0;
        FinishDraw();
        g_lotteryMode = previousMode;
        Render();
    }

    /* 内部预览：--preview-hidems 启动即弹出「面板停留时间」输入框（调试/截图用）。
       确定后走与右键菜单(cmd 320)完全相同的保存链路，保证回归测试测到真路径。 */
    if (wcsstr(GetCommandLineW(), L"--preview-hidems")) {
        DWORD value = g_hideMs;
        if (AskHideMs(g_hideMs, &value)) ApplyHideMs(value);
    }

    /* 内部预览：--preview-admin 启动即打开管理界面（调试/截图用） */
    if (wcsstr(GetCommandLineW(), L"--preview-admin")) Admin_Open(g_hwnd);

    /* 消息 + 定帧循环：先处理完所有消息，再按 15ms 节流出一帧。
       原版只在「等待超时」时出一帧，鼠标一动消息不断，帧就被饿死（动画发涩）。 */
    MSG msg;
    DWORD lastFrame = GetTickCount();
    for (;;) {
        bool quit = false;
        while (PeekMessage(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quit = true; break; }
            /* 管理窗口交给对话框消息处理：Tab / 回车 / Esc 才能正常用 */
            HWND adm = Admin_Hwnd();
            if (adm && (msg.hwnd == adm || IsChild(adm, msg.hwnd))) {
                /* Ctrl + 滚轮 = 缩放管理界面，像浏览器那样。
                   必须在这里截：滚轮消息发给鼠标下/有焦点的子控件
                   （ListView、多行编辑框会自己吃掉），父窗口根本收不到。 */
                if (msg.message == WM_MOUSEWHEEL && (LOWORD(msg.wParam) & MK_CONTROL)) {
                    Admin_Zoom((int)(short)HIWORD(msg.wParam));
                    continue;
                }
                if (IsDialogMessageW(adm, &msg)) continue;
            }
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
        if (quit) break;

        DWORD now = GetTickCount();
        DWORD waited = now - lastFrame;
        if (waited >= 15) {
            lastFrame = now;
            OnFrame();
        } else {
            MsgWaitForMultipleObjects(0, NULL, FALSE, 15 - waited, QS_ALLINPUT);
        }
    }

    delete g_bmp;
    /* 位图还选在 g_memDC 里时 DeleteObject 会被 GDI 拒绝（静默失败）。
       和 AllocBuffers 里一样，先把原位图换回去再删。 */
    if (g_memDC && g_oldBmp) { SelectObject(g_memDC, g_oldBmp); g_oldBmp = NULL; }
    if (g_hbmp)  DeleteObject(g_hbmp);
    if (g_memDC) DeleteDC(g_memDC);
    g_bmp = NULL; g_hbmp = NULL; g_memDC = NULL; g_bits = NULL;
    FreeFloatFonts();
    GdiplusShutdown(token);
    TimerPrecision(false);
    return 0;
}

