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
#include <commctrl.h>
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
#define L_BALL       72
#define L_PANEL_W   240
#define L_PANEL_H   134
#define L_GAP         4     /* 球与面板之间的间隙（越小越贴近） */
/* 顶部预留 204 逻辑像素（透明区可鼠标穿透），使 1~4 张结果卡片向上叠放时全部位于状态条上方，互不遮挡 */
#define L_TOP_H     204
#define L_STRIP_H    32
/* 球两侧的对称余量：状态条以球心为轴展开，不会被窗口边缘单侧推偏 */
#define L_BALL_PAD   36
/* 球贴屏幕上缘时多框整体下移避让，预留 96 逻辑像素防止第 4 张卡片底部被裁 */
#define L_PANEL_PAD  96
#define MAX_STACK_CARDS 4
#define STACK_ANIM_MS  220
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
static int         g_result   = -1;       /* 最新一次抽中结果（抽奖动画兼容使用） */
static std::wstring g_resultSubject, g_resultCaption;
static int          g_resultDate = 0;

/* 连抽 N 人模式（1=单抽默认，2..10=一次连抽 N 人） */
static int          g_drawCount      = 1;
struct BatchItem {
    int  sid;
    bool wrongBumped;
    int  historyId;
};
static std::vector<BatchItem> g_batchResults;   /* 抽奖大窗多人展示用 */

/* 多框结果栈：未自动收起时继续点球抽人，旧框平滑上移并自动缩小，
   最多同时叠放 MAX_STACK_CARDS(4) 张；每张卡片拥有完全独立的 finishTime 倒计时。 */
struct ResultCard {
    int          sid;           /* -1=抽取中，0=无可抽，>0=学号 */
    std::wstring subject;
    std::wstring caption;
    int          dateKey;
    bool         drawing;
    DWORD        finishTime;    /* 独立自动收起计时起点（抽完时写入） */
    bool         wrongBumped;
    int          historyId;
    std::vector<BatchItem> batchItems; /* size>=2 时为连抽多人卡片 */
    /* 卡片布局平滑过渡用（逻辑->物理像素快照） */
    bool         hasAnimFrom;
    float        animX0, animY0, animW0, animH0;
};
static std::vector<ResultCard> g_cards;
static DWORD        g_stackAnimStart  = 0;
static bool         g_hasStackBottom  = false;  /* 多框底部基线锚定，关闭任意中/上框时上方卡片顺势下落补位 */
static float        g_stackBottomY    = 0.0f;
static int          g_pressCloseCard  = -1;

static inline DWORD NonZeroTick()
{
    DWORD t = GetTickCount();
    return t ? t : 1;
}
static int          g_pressWrongCard  = -1;
static int          g_pressBatchWrong = -1;

/* 点名历史速览（内存保留最近 60 条，最新在前） */
struct DrawRecord {
    int          id;
    int          sid;
    std::wstring subject;
    std::wstring periodLabel;
    std::wstring timeText;
    int          dateKey;
    bool         isLottery;
    bool         wrongBumped;
};
static std::vector<DrawRecord> g_history;
static int          g_nextHistoryId  = 1;
static HWND         g_histDlg        = NULL;
static HWND         g_histLv         = NULL;
static HWND         g_histBumpBtn    = NULL;
static HWND         g_histClearBtn   = NULL;
static HWND         g_histStatus     = NULL;
static HFONT        g_histFont       = NULL;
static void         RefreshHistoryList();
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

/* 抽奖动画：3D 翻滚彩屑 + 多层拖尾烟花 + 候选人滚动减速列表 */
struct Confetti {
    float x, y, vx, vy, rot, vr, flipPhase, flipSpeed, swayPhase, s, aspect;
    BYTE r, g, b;
};
struct Burst {
    float x, y, t0, maxR;
    int spokes;
    BYTE r, g, b;
};
static std::vector<Confetti> g_conf;
static std::vector<Burst>    g_bursts;
static std::vector<int>      g_lotteryRoll;      /* 揭晓前滚动的候选学号序列 */
static bool                  g_lotteryBurstDone = false;
static BYTE                  g_winAlpha = 255;   /* 窗口整体透明度（用于抽奖淡入淡出） */

/* 抽签后焦点归还：记住点球前的前台窗口（PPT / 希沃等），抽完把焦点还给它。
   g_focusRestore 仅记录"外部程序窗口"，自身窗口/管理窗/输入框一律不记。
   g_lastExternalFg 是持续维护的"最近一次外部前台窗口"后备：万一某些 Windows
   版本在点球瞬间已把浮窗提为前台，点球时取不到外部窗口，就用这个后备。 */
static HWND        g_focusRestore   = NULL;
static HWND        g_lastExternalFg = NULL;

static int         g_winX = 0, g_winY = 0;
static int         g_winXSave = 0, g_winYSave = 0;   /* 抽奖大窗前的浮窗位置 */
static bool        g_mouseDown = false, g_dragging = false, g_downBall = false, g_downPanel = false;
/* 按下态已由 g_pressCloseCard / g_pressWrongCard / g_pressBatchWrong 按卡片索引管理 */
static POINT       g_ptDown = {0,0};
static POINT       g_dragBallStart = {0,0};

static Font       *g_fontBig = NULL;
static Font       *g_fontSmall = NULL;
static Font       *g_fontBall = NULL;
static Font       *g_fontTiny = NULL;
static Font       *g_fontName = NULL;     /* 抽中姓名：更大更醒目 */
static Font       *g_fontGiant = NULL;      /* 抽奖大窗：揭晓学号 */
static Font       *g_fontGiantGlow = NULL;  /* 抽奖大窗：学号光晕（更大更淡） */
static Font       *g_fontRollNum = NULL;    /* 抽奖大窗：轮转期学号（防裁切） */
static Font       *g_fontDualNum  = NULL;   /* 多框：学号 */
static Font       *g_fontDualName = NULL;   /* 2~3框：姓名 */
static Font       *g_fontCompact  = NULL;   /* 4框：紧凑学号姓名 */
static Font       *g_fontDualTiny = NULL;   /* 多框：顶部标题/按钮 */
static FontFamily *g_family = NULL;

#define SPIN_STEP     0.16f
#define DRAW_MS       1000      /* 对应原 sleep(1) */
#define AUTO_HIDE_MS  300000    /* 结果显示后自动收起的默认时长（5 分钟），可由右键菜单修改 */
#define TAP_SLOP      14        /* 判定为拖动的位移阈值（逻辑像素） */
#define TOPMOST_MS    500       /* 周期性重申置顶的间隔（毫秒） */
#define LOTTERY_REVEAL      1.65f   /* 滚动减速结束、揭晓中奖者时刻（秒） */
#define LOTTERY_MIN_HOLD    10.0f   /* 揭晓后最短停留秒数（避免烟花未放完就关闭） */
#define WRONG_STEP     1.0      /* 答错每次 + 权重 */
#define WRONG_CAP      8.0      /* 答错权重封顶（不能太高） */
static const float BIG_W = 600.0f, BIG_H = 440.0f;  /* 抽奖大窗逻辑尺寸 */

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
    /* 面板紧贴球：只留 L_GAP 的间隙；竖直底边锚定在状态条上方（L_TOP_H - 6），与球视觉对齐。 */
    x = g_flip ? S((float)(L_W - L_BALL_PAD - L_BALL - L_GAP - L_PANEL_W))
               : S((float)(L_BALL_PAD + L_BALL + L_GAP));
    y = S((float)(L_TOP_H - 6 - L_PANEL_H));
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

/* 根据当前同时显示的卡片数量 n(1..4) 计算单张卡片目标尺寸、间距与底部锚定坐标。
   总高度始终 <= 196 逻辑像素（2 框 133、3 框 170、4 框 196），严格停在状态条（Y=206）上方；
   关闭或自动收起任意卡片时底部基线保持锚定，上方所有卡片严格向下滑落补齐空位。 */
static void StackMetrics(int n, float &cardW, float &cardH, float &gap)
{
    if (n <= 1)      { cardW = S((float)L_PANEL_W); cardH = S((float)L_PANEL_H); gap = 0.0f; }
    else if (n == 2) { cardW = S(206.0f);           cardH = S(64.0f);            gap = S(5.0f); }
    else if (n == 3) { cardW = S(206.0f);           cardH = S(54.0f);            gap = S(4.0f); }
    else             { cardW = S(206.0f);           cardH = S(46.0f);            gap = S(4.0f); }
}

static float ComputeStackBottomY(int count)
{
    if (count < 1) count = 1;
    float fullW, cardH, gap;
    StackMetrics(count, fullW, cardH, gap);
    const float totalH = cardH * (float)count + gap * (float)(count - 1);

    const RECT work = WorkAreaAt(BallScreenPoint());
    const float topLim = (float)(work.top - g_winY) + S(4.0f);
    const float workBotLim = (float)(work.bottom - g_winY) - S(4.0f);
    const float winBotLim  = (float)g_H - S(4.0f);
    const float botLim = (workBotLim < winBotLim) ? workBotLim : winBotLim;

    float bottom = g_hasStackBottom ? g_stackBottomY : S((float)(L_TOP_H - 6));
    if (bottom - totalH < topLim) bottom = topLim + totalH;
    if (bottom > botLim) bottom = botLim;
    if (bottom - totalH < topLim) bottom = topLim + totalH;
    return bottom;
}

static void SyncStackBottomAnchor(int count)
{
    g_stackBottomY   = ComputeStackBottomY(count);
    g_hasStackBottom = true;
}

static void CardTargetRect(int index, int count, float &ax, float &y, float &rw, float &h)
{
    if (count < 1) count = 1;
    float sx, sy, sw, sh;
    PanelFullRect(sx, sy, sw, sh);

    float fullW, cardH, gap;
    StackMetrics(count, fullW, cardH, gap);
    const float totalH = cardH * (float)count + gap * (float)(count - 1);

    float pe = (float)easeOut(g_progress);
    if (pe > 1.0f) pe = 1.0f;
    rw = fullW * pe;

    /* 贴近球体一侧对齐 */
    float anchorX = g_flip ? (sx + sw - fullW) : sx;
    ax = g_flip ? (anchorX + fullW - rw) : anchorX;

    /* 始终以底部基线为锚向上堆叠，确保删去任意卡片时上方卡片全部向下补齐空位 */
    const float stackBottomY = ComputeStackBottomY(count);
    const float stackTopY    = stackBottomY - totalH;

    y = stackTopY + (float)index * (cardH + gap);
    h = cardH;
}

static void CardCurrentRect(int index, float &ax, float &y, float &rw, float &h)
{
    const int count = (int)g_cards.size();
    CardTargetRect(index, count, ax, y, rw, h);
    if (g_stackAnimStart == 0 || index < 0 || index >= count) return;
    const ResultCard &card = g_cards[index];
    if (!card.hasAnimFrom) return;

    DWORD e = GetTickCount() - g_stackAnimStart;
    float t = (float)e / (float)STACK_ANIM_MS;
    if (t >= 1.0f) return;
    float dp = (float)easeOut(t);
    ax = card.animX0 + (ax - card.animX0) * dp;
    y  = card.animY0 + (y  - card.animY0) * dp;
    rw = card.animW0 + (rw - card.animW0) * dp;
    h  = card.animH0 + (h  - card.animH0) * dp;
}

/* 记录当前各张卡片的屏幕位置，供后续增删卡片时平滑过渡 */
static void SnapshotCardRects()
{
    for (int i = 0; i < (int)g_cards.size(); ++i) {
        float ax, y, rw, h;
        CardCurrentRect(i, ax, y, rw, h);
        g_cards[i].hasAnimFrom = true;
        g_cards[i].animX0 = ax;
        g_cards[i].animY0 = y;
        g_cards[i].animW0 = rw;
        g_cards[i].animH0 = h;
    }
}

static int HitCardIndex(int x, int y)
{
    if (g_collapsed || g_progress <= 0.02 || g_cards.empty()) return -1;
    for (int i = (int)g_cards.size() - 1; i >= 0; --i) {
        float ax, cy, rw, ch;
        CardCurrentRect(i, ax, cy, rw, ch);
        if (x >= ax - S(2) && x <= ax + rw + S(2) && y >= cy && y <= cy + ch) return i;
    }
    return -1;
}

static bool HitPanel(int x, int y)
{
    if (g_collapsed || g_progress <= 0.02) return false;
    if (!g_cards.empty()) return HitCardIndex(x, y) >= 0;
    float px, py, pw, ph;
    PanelFullRect(px, py, pw, ph);
    float rw = pw * (float)easeOut(g_progress);
    float left = g_flip ? (px + pw - rw) : px;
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

    /* 连抽模式角标（×N），提醒当前处于多人连抽状态 */
    if (g_drawCount > 1 && g_fontDualTiny) {
        float bw = S(26.0f), bh = S(16.0f);
        RectF badge(cx + r - bw + S(3.0f), cy + r - bh + S(2.0f), bw, bh);
        GraphicsPath bp;
        GetRoundRect(bp, badge, bh * 0.5f);
        SolidBrush bbg(Color(242, 235, 110, 72));
        g.FillPath(&bbg, &bp);
        Pen bbd(Color(220, 255, 245, 235), S(1.0f));
        g.DrawPath(&bbd, &bp);
        std::wstring btxt = L"×" + IntToW(g_drawCount);
        g.DrawString(btxt.c_str(), -1, g_fontDualTiny, badge, &sf, &wb);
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

/* 面板/卡片按钮几何与命中检测（统一支持 1~4 张叠放卡片与连抽多人卡片） */
static bool HitRectPad(int px, int py, float x, float y, float w, float h, float pad)
{
    return px >= x - pad && px <= x + w + pad && py >= y - pad && py <= y + h + pad;
}

static void CardCloseBtnRect(int count, float cx, float cy, float cw, float &x, float &y, float &w, float &h)
{
    if (count <= 1) {
        w = S(18.0f); h = S(18.0f);
        x = cx + cw - S(24.0f);
        y = cy + S(5.0f);
    } else if (count == 2) {
        w = S(15.0f); h = S(15.0f);
        x = cx + cw - S(19.0f);
        y = cy + S(3.0f);
    } else {
        w = S(14.0f); h = S(14.0f);
        x = cx + cw - S(17.5f);
        y = cy + S(2.5f);
    }
}

static void CardWrongBtnRect(int count, float cx, float cy, float cw, float ch,
                             float &x, float &y, float &w, float &h)
{
    if (count <= 1) {
        x = cx + cw * 0.04f;
        w = cw * 0.92f;
        h = S(22.0f);
        y = cy + ch - S(26.0f);
    } else if (count == 2) {
        x = cx + cw * 0.05f;
        w = cw * 0.90f;
        h = S(17.5f);
        y = cy + ch - h - S(3.5f);
    } else {
        /* 3~4 张紧凑卡：右侧横向药丸按钮，给左侧学号+姓名留足宽度 */
        w = (count == 3) ? S(56.0f) : S(48.0f);
        h = (count == 3) ? S(23.0f) : S(20.0f);
        float topOff = (count == 3) ? S(16.5f) : S(15.0f);
        float rowH   = ch - topOff - S(3.0f);
        if (h > rowH) h = rowH;
        x = cx + cw - w - S(6.0f);
        y = cy + topOff + (rowH - h) * 0.5f;
    }
}

/* 连抽多人面板（N >= 2）：在标准 240×134 面板内自适应 1 列（2~3 人）或 2 列（4~10 人）网格 */
static bool BatchCellRect(int index, int total, float ax, float y, float rw, float h,
                          RectF &cellR, RectF &wrongR)
{
    if (index < 0 || index >= total || total < 2) return false;
    const float padX = S(8.0f);
    const float bodyTop = y + S(27.0f);
    const float bodyW = rw - padX * 2.0f;
    const float bodyH = h - S(33.0f);
    if (bodyW < S(20.0f) || bodyH < S(20.0f)) return false;

    const int cols = (total <= 3) ? 1 : 2;
    const int rows = (total + cols - 1) / cols;
    const float gapX = S(5.0f);
    const float gapY = (rows >= 4) ? S(2.5f) : S(4.0f);
    const float cellW = (bodyW - gapX * (float)(cols - 1)) / (float)cols;
    const float cellH = (bodyH - gapY * (float)(rows - 1)) / (float)rows;

    const int col = index % cols;
    const int row = index / cols;
    const float cx = ax + padX + (float)col * (cellW + gapX);
    const float cy = bodyTop + (float)row * (cellH + gapY);
    cellR = RectF(cx, cy, cellW, cellH);

    const float btnW = (cols == 1) ? S(56.0f) : S(22.0f);
    const float btnH = (cellH > S(24.0f)) ? S(20.0f) : (cellH - S(3.0f));
    const float btnX = cx + cellW - btnW - S(4.0f);
    const float btnY = cy + (cellH - btnH) * 0.5f;
    wrongR = RectF(btnX, btnY, btnW, btnH);
    return true;
}

static int HitBatchWrong(int x, int y)
{
    if (g_lotteryAnim || !g_target || g_progress < 0.9 || g_cards.size() != 1) return -1;
    const ResultCard &card = g_cards[0];
    if (card.drawing || card.batchItems.size() < 2 || card.dateKey != g_curDate) return -1;
    float ax, cy, rw, ch;
    CardCurrentRect(0, ax, cy, rw, ch);
    const int total = (int)card.batchItems.size();
    for (int i = 0; i < total; ++i) {
        RectF cellR, wrongR;
        if (!BatchCellRect(i, total, ax, cy, rw, ch, cellR, wrongR)) continue;
        if (HitRectPad(x, y, wrongR.X, wrongR.Y, wrongR.Width, wrongR.Height, S(2.0f)))
            return i;
    }
    return -1;
}

static int HitCardClose(int x, int y)
{
    if (g_progress < 0.9 || g_cards.empty()) return -1;
    const int count = (int)g_cards.size();
    for (int i = count - 1; i >= 0; --i) {
        float ax, cy, rw, ch, bx, by, bw, bh;
        CardCurrentRect(i, ax, cy, rw, ch);
        CardCloseBtnRect(count, ax, cy, rw, bx, by, bw, bh);
        if (HitRectPad(x, y, bx, by, bw, bh, S(3.0f))) return i;
    }
    return -1;
}

static int HitCardWrong(int x, int y)
{
    if (g_lotteryAnim || !g_target || g_progress < 0.9 || g_cards.empty()) return -1;
    const int count = (int)g_cards.size();
    for (int i = count - 1; i >= 0; --i) {
        const ResultCard &card = g_cards[i];
        if (card.drawing || card.sid <= 0 || card.batchItems.size() >= 2 || card.dateKey != g_curDate) continue;
        float ax, cy, rw, ch, wx, wy, ww, wh;
        CardCurrentRect(i, ax, cy, rw, ch);
        CardWrongBtnRect(count, ax, cy, rw, ch, wx, wy, ww, wh);
        if (HitRectPad(x, y, wx, wy, ww, wh, S(2.0f))) return i;
    }
    return -1;
}

static void DrawBatchPanel(Graphics &g, const ResultCard &card, float ax, float y, float rw, float h, float pe, StringFormat &sf)
{
    const int total = (int)card.batchItems.size();
    const int cols = (total <= 3) ? 1 : 2;
    const bool canBump = (!g_lotteryAnim && card.dateKey == g_curDate);

    StringFormat sfLeft;
    sfLeft.SetAlignment(StringAlignmentNear);
    sfLeft.SetLineAlignment(StringAlignmentCenter);
    sfLeft.SetFormatFlags(StringFormatFlagsNoWrap);
    sfLeft.SetTrimming(StringTrimmingEllipsisCharacter);

    for (int i = 0; i < total; ++i) {
        RectF cellR, wrongR;
        if (!BatchCellRect(i, total, ax, y, rw, h, cellR, wrongR)) continue;
        const BatchItem &item = card.batchItems[i];

        GraphicsPath cp;
        GetRoundRect(cp, cellR, S(8.0f));
        SolidBrush cbgDark(Color(135, 18, 24, 44));
        g.FillPath(&cbgDark, &cp);
        Pen cbd(Color(70, 145, 190, 255), S(0.9f));
        g.DrawPath(&cbd, &cp);

        std::wstring nm = StudentName(item.sid);
        std::wstring txt = nm.empty() ? IntToW(item.sid) : (IntToW(item.sid) + L" " + nm);
        float textW = (canBump && pe > 0.90f) ? (wrongR.X - cellR.X - S(6.0f)) : (cellR.Width - S(10.0f));
        if (textW > S(8.0f)) {
            RectF tr(cellR.X + S(6.0f), cellR.Y, textW, cellR.Height);
            SolidBrush nb(Color(255, 245, 248, 255));
            Font *f = (cols == 1) ? g_fontDualName : (total <= 6 ? g_fontTiny : g_fontDualTiny);
            g.DrawString(txt.c_str(), -1, f, tr, &sfLeft, &nb);
        }

        if (canBump && pe > 0.92f) {
            GraphicsPath wp;
            GetRoundRect(wp, wrongR, S(6.0f));
            const bool pressed = (g_pressBatchWrong == i && !item.wrongBumped);
            if (item.wrongBumped) {
                SolidBrush wbb(Color(205, 48, 145, 95));
                g.FillPath(&wbb, &wp);
                Pen wbp(Color(180, 140, 235, 180), S(0.9f));
                g.DrawPath(&wbp, &wp);
                SolidBrush wbt(Color(255, 228, 255, 238));
                g.DrawString(cols == 1 ? L"✓ 已加权" : L"✓", -1, g_fontDualTiny, wrongR, &sf, &wbt);
            } else {
                SolidBrush wbb(pressed ? Color(255, 165, 45, 55) : Color(215, 208, 68, 80));
                g.FillPath(&wbb, &wp);
                Pen wbp(Color(pressed ? 255 : 175, 255, 180, 180), S(0.9f));
                g.DrawPath(&wbp, &wp);
                SolidBrush wbt(Color(255, 240, 220, 255));
                RectF wtr(wrongR.X, wrongR.Y + (pressed ? S(1.0f) : 0.0f), wrongR.Width, wrongR.Height);
                g.DrawString(cols == 1 ? L"答错" : L"×", -1, g_fontDualTiny, wtr, &sf, &wbt);
            }
        }
    }
}

static void DrawStackCard(Graphics &g, int index, int count, const ResultCard &card,
                          float ax, float y, float rw, float h, float pe)
{
    if (rw < S(4.0f) || h < S(8.0f)) return;
    const bool isNewest = (index == count - 1);
    float radius = (count <= 1) ? S(20.0f) : (count == 2 ? S(13.0f) : S(11.0f));
    if (radius > rw * 0.5f) radius = rw * 0.5f;
    if (radius > h * 0.5f)  radius = h * 0.5f;
    RectF full(ax, y, rw, h);

    /* 柔和投影 */
    {
        float pad = (count <= 1) ? S(6.0f) : S(3.5f);
        RectF sr(ax - pad, y - pad + S(2.0f), rw + pad * 2, h + pad * 2);
        GraphicsPath sp;
        GetRoundRect(sp, sr, radius + pad * 0.5f);
        int c = 1;
        PathGradientBrush spb(&sp);
        spb.SetCenterColor(Color(count <= 1 ? 75 : 58, 8, 14, 40));
        Color se[] = { Color(0, 8, 14, 40) };
        spb.SetSurroundColors(se, &c);
        g.FillPath(&spb, &sp);
    }

    /* 卡片主体：最新一张略亮，方便老师一眼锁定刚抽到的人 */
    GraphicsPath path;
    GetRoundRect(path, full, radius);
    LinearGradientBrush lgb(PointF(ax, y), PointF(ax, y + h),
                            isNewest ? Color(246, 46, 56, 82) : Color(230, 35, 43, 64),
                            isNewest ? Color(246, 24, 30, 50) : Color(230, 20, 25, 42));
    g.FillPath(&lgb, &path);
    Pen bd(isNewest ? Color(175, 130, 195, 255) : Color(108, 115, 165, 230),
           (count <= 1) ? S(1.2f) : S(1.05f));
    g.DrawPath(&bd, &path);

    if (h < S(30.0f) || rw < S(36.0f)) return;

    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);

    const bool pressClose = (g_pressCloseCard == index);
    const bool pressWrong = (g_pressWrongCard == index);

    /* 右上角关闭按钮 */
    if (pe > 0.95f) {
        float bx, by, bw, bh;
        CardCloseBtnRect(count, ax, y, rw, bx, by, bw, bh);
        GraphicsPath cp;
        GetRoundRect(cp, RectF(bx, by, bw, bh), (count <= 1) ? S(6.0f) : S(4.5f));
        SolidBrush cbg(pressClose ? Color(240, 130, 70, 100)
                                  : Color(count <= 1 ? 110 : 90, 255, 255, 255));
        g.FillPath(&cbg, &cp);
        SolidBrush cxt(Color(255, 235, 240, 255));
        g.DrawString(L"×", -1, (count <= 1) ? g_fontTiny : g_fontDualTiny,
                     RectF(bx, by + (pressClose ? S(1.0f) : 0.0f), bw, bh), &sf, &cxt);
    }

    const wchar_t *capText = card.drawing ? L"抽取中" : card.caption.c_str();
    SolidBrush capB(isNewest ? Color(218, 168, 205, 255) : Color(180, 158, 188, 232));

    /* ---------- 样式 A：单张大卡（1 张，含连抽多人网格） ---------- */
    if (count <= 1) {
        g.DrawString(capText, -1, g_fontSmall, RectF(ax + S(18.0f), y + S(6.0f), rw - S(44.0f), S(20.0f)), &sf, &capB);
        if (card.batchItems.size() >= 2 && !card.drawing) {
            DrawBatchPanel(g, card, ax, y, rw, h, pe, sf);
        } else if (card.sid > 0 && !card.drawing) {
            SolidBrush nb(Color(255, 255, 255, 255));
            g.DrawString(IntToW(card.sid).c_str(), -1, g_fontBig, RectF(ax, y + S(26.0f), rw, S(52.0f)), &sf, &nb);

            std::wstring nm = StudentName(card.sid);
            if (!nm.empty()) {
                SolidBrush nbb(Color(235, 205, 228, 255));
                g.DrawString(nm.c_str(), -1, g_fontName, RectF(ax, y + S(80.0f), rw, S(28.0f)), &sf, &nbb);
            }

            if (!g_lotteryAnim && card.dateKey == g_curDate) {
                float wx, wy, ww, wh;
                CardWrongBtnRect(1, ax, y, rw, h, wx, wy, ww, wh);
                GraphicsPath wp; GetRoundRect(wp, RectF(wx, wy, ww, wh), S(10.0f));
                if (card.wrongBumped) {
                    SolidBrush wbb(Color(210, 48, 145, 95));
                    g.FillPath(&wbb, &wp);
                    Pen wbp(Color(190, 140, 235, 180), S(1.0f));
                    g.DrawPath(&wbp, &wp);
                    SolidBrush wbt(Color(255, 228, 255, 238));
                    g.DrawString(L"✓ 已加权", -1, g_fontTiny, RectF(wx, wy, ww, wh), &sf, &wbt);
                } else {
                    SolidBrush wbb(pressWrong ? Color(255, 165, 45, 55) : Color(225, 210, 70, 80));
                    g.FillPath(&wbb, &wp);
                    Pen wbp(Color(pressWrong ? 255 : 190, 255, 180, 180), S(1.0f));
                    g.DrawPath(&wbp, &wp);
                    SolidBrush wbt(Color(255, 225, 205, 255));
                    g.DrawString(L"× 答错加权", -1, g_fontTiny,
                                 RectF(wx, wy + (pressWrong ? S(1.0f) : 0.0f), ww, wh), &sf, &wbt);
                }
            } else if (!g_lotteryAnim) {
                float wx, wy, ww, wh;
                CardWrongBtnRect(1, ax, y, rw, h, wx, wy, ww, wh);
                SolidBrush note(Color(215, 205, 205, 215));
                g.DrawString(L"结果已跨日", -1, g_fontTiny, RectF(wx, wy, ww, wh), &sf, &note);
            }
        } else if (!card.drawing && card.sid == 0) {
            SolidBrush eb(Color(230, 255, 200, 200));
            g.DrawString(L"无可抽学生 · 请先导入花名册或名单", -1, g_fontTiny,
                         RectF(ax, y + S(48.0f), rw, S(30.0f)), &sf, &eb);
        }
        return;
    }

    /* ---------- 样式 B：2 张紧凑卡（3 行纵向布局） ---------- */
    if (count == 2) {
        g.DrawString(capText, -1, g_fontDualTiny,
                     RectF(ax + S(16.0f), y + S(2.0f), rw - S(36.0f), S(13.5f)), &sf, &capB);
        if (card.sid > 0 && !card.drawing) {
            std::wstring nm = StudentName(card.sid);
            std::wstring line = nm.empty() ? IntToW(card.sid) : (IntToW(card.sid) + L"  " + nm);
            SolidBrush nb(isNewest ? Color(255, 255, 255, 255) : Color(235, 220, 232, 255));
            g.DrawString(line.c_str(), -1, nm.empty() ? g_fontDualNum : g_fontDualName,
                         RectF(ax + S(8.0f), y + S(16.0f), rw - S(16.0f), S(25.0f)), &sf, &nb);

            if (!g_lotteryAnim && card.dateKey == g_curDate) {
                float wx, wy, ww, wh;
                CardWrongBtnRect(2, ax, y, rw, h, wx, wy, ww, wh);
                GraphicsPath wp; GetRoundRect(wp, RectF(wx, wy, ww, wh), S(7.5f));
                if (card.wrongBumped) {
                    SolidBrush wbb(Color(200, 48, 145, 95));
                    g.FillPath(&wbb, &wp);
                    Pen wbp(Color(180, 140, 235, 180), S(0.9f));
                    g.DrawPath(&wbp, &wp);
                    SolidBrush wbt(Color(255, 225, 255, 235));
                    g.DrawString(L"✓ 已加权", -1, g_fontDualTiny, RectF(wx, wy, ww, wh), &sf, &wbt);
                } else {
                    SolidBrush wbb(pressWrong ? Color(255, 165, 45, 55)
                                              : (isNewest ? Color(220, 210, 70, 80) : Color(175, 185, 65, 78)));
                    g.FillPath(&wbb, &wp);
                    Pen wbp(Color(pressWrong ? 255 : 170, 255, 180, 180), S(0.9f));
                    g.DrawPath(&wbp, &wp);
                    SolidBrush wbt(Color(255, 235, 215, 255));
                    g.DrawString(L"× 答错加权", -1, g_fontDualTiny,
                                 RectF(wx, wy + (pressWrong ? S(1.0f) : 0.0f), ww, wh), &sf, &wbt);
                }
            } else if (!g_lotteryAnim) {
                float wx, wy, ww, wh;
                CardWrongBtnRect(2, ax, y, rw, h, wx, wy, ww, wh);
                SolidBrush note(Color(215, 205, 205, 215));
                g.DrawString(L"结果已跨日", -1, g_fontDualTiny, RectF(wx, wy, ww, wh), &sf, &note);
            }
        } else if (card.drawing) {
            SolidBrush nb(Color(220, 190, 220, 255));
            g.DrawString(L"正在抽取…", -1, g_fontDualName,
                         RectF(ax + S(8.0f), y + S(22.0f), rw - S(16.0f), S(34.0f)), &sf, &nb);
        } else if (card.sid == 0) {
            SolidBrush eb(Color(230, 255, 200, 200));
            g.DrawString(L"无可抽学生", -1, g_fontDualTiny,
                         RectF(ax + S(8.0f), y + S(26.0f), rw - S(16.0f), S(22.0f)), &sf, &eb);
        }
        return;
    }

    /* ---------- 样式 C：3~4 张叠放卡（顶部小标题 + 底部左侧姓名 / 右侧答错按钮） ---------- */
    StringFormat sfLeft;
    sfLeft.SetAlignment(StringAlignmentNear);
    sfLeft.SetLineAlignment(StringAlignmentCenter);
    sfLeft.SetFormatFlags(StringFormatFlagsNoWrap);
    sfLeft.SetTrimming(StringTrimmingEllipsisCharacter);

    float topH = (count == 3) ? S(15.0f) : S(13.5f);
    g.DrawString(capText, -1, g_fontDualTiny,
                 RectF(ax + S(8.0f), y + S(2.0f), rw - S(28.0f), topH), &sfLeft, &capB);

    float rowY = y + topH + S(1.5f);
    float rowH = h - topH - S(4.0f);
    if (card.sid > 0 && !card.drawing) {
        float wx, wy, ww, wh;
        CardWrongBtnRect(count, ax, y, rw, h, wx, wy, ww, wh);
        const bool showBtn = (!g_lotteryAnim && card.dateKey == g_curDate && pe > 0.92f);

        std::wstring nm = StudentName(card.sid);
        std::wstring line = nm.empty() ? IntToW(card.sid) : (IntToW(card.sid) + L"  " + nm);
        float textW = showBtn ? (wx - ax - S(12.0f)) : (rw - S(16.0f));
        if (textW > S(12.0f)) {
            SolidBrush nb(isNewest ? Color(255, 255, 255, 255) : Color(235, 222, 234, 255));
            Font *f = (count == 3) ? g_fontDualName : g_fontCompact;
            g.DrawString(line.c_str(), -1, f, RectF(ax + S(8.0f), rowY, textW, rowH), &sfLeft, &nb);
        }

        if (showBtn) {
            GraphicsPath wp; GetRoundRect(wp, RectF(wx, wy, ww, wh), S(6.5f));
            if (card.wrongBumped) {
                SolidBrush wbb(Color(200, 48, 145, 95));
                g.FillPath(&wbb, &wp);
                Pen wbp(Color(180, 140, 235, 180), S(0.9f));
                g.DrawPath(&wbp, &wp);
                SolidBrush wbt(Color(255, 225, 255, 235));
                g.DrawString(count == 3 ? L"✓ 已加权" : L"✓", -1, g_fontDualTiny, RectF(wx, wy, ww, wh), &sf, &wbt);
            } else {
                SolidBrush wbb(pressWrong ? Color(255, 165, 45, 55)
                                          : (isNewest ? Color(220, 210, 70, 80) : Color(175, 185, 65, 78)));
                g.FillPath(&wbb, &wp);
                Pen wbp(Color(pressWrong ? 255 : 170, 255, 180, 180), S(0.9f));
                g.DrawPath(&wbp, &wp);
                SolidBrush wbt(Color(255, 238, 220, 255));
                g.DrawString(L"答错", -1, g_fontDualTiny,
                             RectF(wx, wy + (pressWrong ? S(1.0f) : 0.0f), ww, wh), &sf, &wbt);
            }
        }
    } else if (card.drawing) {
        SolidBrush nb(Color(220, 190, 220, 255));
        g.DrawString(L"正在抽取…", -1, (count == 3) ? g_fontDualName : g_fontCompact,
                     RectF(ax + S(8.0f), rowY, rw - S(16.0f), rowH), &sfLeft, &nb);
    } else if (card.sid == 0) {
        SolidBrush eb(Color(230, 255, 200, 200));
        g.DrawString(L"无可抽学生", -1, g_fontDualTiny,
                     RectF(ax + S(8.0f), rowY, rw - S(16.0f), rowH), &sfLeft, &eb);
    }
}

static void DrawPanel(Graphics &g)
{
    if (g_progress <= 0.001) return;
    float pe = (float)easeOut(g_progress);
    if (pe > 1.0f) pe = 1.0f;

    if (!g_cards.empty()) {
        const int count = (int)g_cards.size();
        for (int i = 0; i < count; ++i) {
            float ax, cy, rw, ch;
            CardCurrentRect(i, ax, cy, rw, ch);
            DrawStackCard(g, i, count, g_cards[i], ax, cy, rw, ch, pe);
        }
        return;
    }

    /* 收起动画尾段（g_cards 已空、g_progress -> 0）：画空底板收回球内 */
    float x, y, w, h;
    PanelFullRect(x, y, w, h);
    float rw = w * pe;
    if (rw < S(2.0f)) return;
    float radius = S(20.0f);
    if (radius > rw * 0.5f) radius = rw * 0.5f;
    float ax = g_flip ? (x + w - rw) : x;
    GraphicsPath path;
    GetRoundRect(path, RectF(ax, y, rw, h), radius);
    LinearGradientBrush lgb(PointF(ax, y), PointF(ax, y + h),
                            Color(246, 46, 56, 82), Color(246, 24, 30, 50));
    g.FillPath(&lgb, &path);
    Pen bd(Color(150, 120, 180, 255), S(1.2f));
    g.DrawPath(&bd, &path);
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

static void SpawnLotteryCelebration()
{
    g_conf.clear();
    g_bursts.clear();
    srand((unsigned)GetTickCount() ^ (unsigned)(g_result * 2654435761u));

    /* 160 片 3D 翻滚彩带：从舞台左右下角斜向上喷射，受空气阻力与重力缓慢飘落 */
    static const BYTE kConfCols[][3] = {
        {255, 212,  96}, /* 鎏金 */
        {255, 108, 146}, /* 珊瑚粉 */
        { 96, 206, 255}, /* 冰川蓝 */
        {130, 245, 185}, /* 薄荷绿 */
        {214, 152, 255}, /* 丁香紫 */
        {255, 166,  86}  /* 琥珀橙 */
    };
    const float cw = (float)g_W, ch = (float)g_H;
    for (int i = 0; i < 160; ++i) {
        Confetti c;
        bool fromLeft = (i % 2 == 0);
        c.x = fromLeft ? cw * (0.04f + 0.14f * ((float)(rand() % 100) / 100.0f))
                       : cw * (0.82f + 0.14f * ((float)(rand() % 100) / 100.0f));
        c.y = ch * (0.78f + 0.20f * ((float)(rand() % 100) / 100.0f));
        float spd = (320.0f + (float)(rand() % 380)) * g_scale;
        float angDeg = fromLeft ? (-32.0f - (float)(rand() % 46))
                                : (-148.0f + (float)(rand() % 46));
        float ang = angDeg * 0.01745329f;
        c.vx = cosf(ang) * spd;
        c.vy = sinf(ang) * spd;
        c.rot = (float)(rand() % 360);
        c.vr  = ((float)(rand() % 200) - 100.0f) * 3.8f;
        c.flipPhase = (float)(rand() % 628) / 100.0f;
        c.flipSpeed = 5.0f + (float)(rand() % 80) / 10.0f;
        c.swayPhase = (float)(rand() % 628) / 100.0f;
        c.s      = (0.65f + (float)(rand() % 65) / 100.0f) * g_scale;
        c.aspect = 1.6f + (float)(rand() % 110) / 100.0f;
        int k = rand() % 6;
        c.r = kConfCols[k][0]; c.g = kConfCols[k][1]; c.b = kConfCols[k][2];
        g_conf.push_back(c);
    }

    /* 6 朵错峰绽放的放射拖尾烟花 */
    static const float kBx[6] = { 0.18f, 0.82f, 0.24f, 0.78f, 0.15f, 0.85f };
    static const float kBy[6] = { 0.25f, 0.24f, 0.62f, 0.60f, 0.42f, 0.40f };
    static const float kBt[6] = { 0.00f, 0.16f, 0.55f, 0.78f, 1.35f, 1.65f };
    static const BYTE  kFc[6][3] = {
        {255, 214, 102}, {110, 214, 255}, {255, 118, 162},
        {150, 250, 190}, {225, 160, 255}, {255, 178, 104}
    };
    for (int i = 0; i < 6; ++i) {
        Burst b;
        b.x = cw * (kBx[i] + ((float)(rand() % 20) - 10.0f) * 0.004f);
        b.y = ch * (kBy[i] + ((float)(rand() % 20) - 10.0f) * 0.004f);
        b.t0 = LOTTERY_REVEAL + kBt[i];
        b.maxR = ch * (0.20f + 0.07f * (float)(i % 3));
        b.spokes = 18 + (i % 3) * 4;
        b.r = kFc[i][0]; b.g = kFc[i][1]; b.b = kFc[i][2];
        g_bursts.push_back(b);
    }
}

static void InitLotteryParticles()
{
    g_conf.clear();
    g_bursts.clear();
    g_lotteryBurstDone = false;

    /* 构造揭晓前的候选滚动序列（28 帧，末尾精准落在中奖学号） */
    g_lotteryRoll.clear();
    std::vector<int> pool = Data_DrawPool();
    std::vector<int> eligible;
    for (size_t i = 0; i < pool.size(); ++i) {
        if (pool[i] > 0 && LotteryWeight(pool[i]) > 0.0) eligible.push_back(pool[i]);
    }
    if (eligible.empty() && g_result > 0) eligible.push_back(g_result);

    srand((unsigned)GetTickCount() ^ (unsigned)(g_result * 2654435761u));
    const int steps = 28;
    int lastPicked = -1;
    for (int i = 0; i < steps - 1; ++i) {
        int pick = g_result;
        if (!eligible.empty()) {
            for (int tries = 0; tries < 6; ++tries) {
                pick = eligible[rand() % eligible.size()];
                if (eligible.size() == 1) break;
                if (pick != lastPicked && (i < steps - 3 || pick != g_result)) break;
            }
        }
        g_lotteryRoll.push_back(pick);
        lastPicked = pick;
    }
    g_lotteryRoll.push_back(g_result);
}

static void UpdateLotteryParticles(float dt)
{
    const float t = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
    if (!g_lotteryBurstDone && t >= LOTTERY_REVEAL) {
        g_lotteryBurstDone = true;
        SpawnLotteryCelebration();
    }
    const float drag = powf(0.24f, dt);   /* 空气阻力，让彩带先爆发再轻盈飘落 */
    const float grav = 220.0f * g_scale;
    const float maxY = (float)g_H + S(40.0f);
    for (size_t i = 0; i < g_conf.size(); ++i) {
        Confetti &c = g_conf[i];
        if (c.y > maxY) continue;         /* 落出画面后停止积分，避免长停留时坐标溢出 */
        c.vx *= drag;
        c.vy = c.vy * powf(0.55f, dt) + grav * dt;
        c.flipPhase += c.flipSpeed * dt;
        c.swayPhase += 3.2f * dt;
        c.x += (c.vx + sinf(c.swayPhase) * 28.0f * g_scale) * dt;
        c.y += c.vy * dt;
        c.rot += c.vr * dt;
    }
}

static void EnterLottery()
{
    g_big = true;
    g_winXSave = g_winX;      /* 记住浮窗原位置，退出大窗后还原 */
    g_winYSave = g_winY;
    g_W = S(BIG_W); g_H = S(BIG_H);
    AllocBuffers();
    const RECT work = WorkAreaAt(BallScreenPoint());
    g_winX = work.left + (work.right - work.left - g_W) / 2;
    g_winY = work.top + (work.bottom - work.top - g_H) / 2;
    SetWindowPos(g_hwnd, HWND_TOPMOST, g_winX, g_winY, g_W, g_H,
                 SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    g_lotteryAnim = 1;
    g_lotteryStart = GetTickCount();
    g_winAlpha = 0;
    InitLotteryParticles();
}

static void ExitLottery()
{
    g_lotteryAnim = 0;
    g_big = false;
    g_winAlpha = 255;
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

/* 抽奖页面自动关闭总时长（秒）：
   g_hideMs == 0 时返回 0（永不自动关闭，直到点击关闭）；
   g_hideMs > 0 时按「面板停留时间」停留，且揭晓后至少停留 LOTTERY_MIN_HOLD 秒。 */
static float LotteryAutoCloseSec()
{
    if (g_hideMs == 0) return 0.0f;
    float holdSec = (float)g_hideMs / 1000.0f;
    if (holdSec < LOTTERY_MIN_HOLD) holdSec = LOTTERY_MIN_HOLD;
    return LOTTERY_REVEAL + holdSec;
}

static void DrawLottery(Graphics &g)
{
    const float t  = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
    const float cw = (float)g_W, ch = (float)g_H;
    const float cx = cw * 0.5f, cyCenter = ch * 0.49f;
    const float autoCloseSec = LotteryAutoCloseSec();

    /* 整体窗体淡入淡出（硬件合成级顺滑；不自动关闭时始终全不透明） */
    float winFade = 1.0f;
    if (t < 0.22f) winFade = (float)easeOut(Clamp01(t / 0.22f));
    else if (autoCloseSec > 0.0f && t > autoCloseSec - 0.35f)
        winFade = Clamp01((autoCloseSec - t) / 0.35f);
    g_winAlpha = (BYTE)(int)(255.0f * winFade);

    const bool revealed = (t >= LOTTERY_REVEAL);
    const float rt = revealed ? (t - LOTTERY_REVEAL) : 0.0f;

    /* ---------- 1. 深空舞台 + 边缘环境光 + 鎏金双边框 ---------- */
    const float pad = S(10.0f);
    RectF card(pad, pad, cw - pad * 2.0f, ch - pad * 2.0f);
    GraphicsPath stage;
    GetRoundRect(stage, card, S(24.0f));

    /* 外阴影 */
    {
        RectF sh = card;
        sh.Inflate(S(7.0f), S(7.0f));
        sh.Offset(0.0f, S(3.0f));
        GraphicsPath sp;
        GetRoundRect(sp, sh, S(30.0f));
        PathGradientBrush spb(&sp);
        spb.SetCenterColor(Color(140, 2, 4, 14));
        Color se[] = { Color(0, 2, 4, 14) };
        int n = 1;
        spb.SetSurroundColors(se, &n);
        g.FillPath(&spb, &sp);
    }

    /* 深海靛蓝底色 */
    {
        LinearGradientBrush lgb(PointF(card.X, card.Y), PointF(card.X, card.GetBottom()),
                                Color(252, 22, 28, 62), Color(252, 10, 12, 28));
        g.FillPath(&lgb, &stage);
    }

    /* 舞台内部全部裁切在圆角卡片内 */
    g.SetClip(&stage);

    /* 顶暖金 + 底冷蓝 双氛围晕光 */
    {
        GraphicsPath g1;
        g1.AddEllipse(cx - cw * 0.55f, -ch * 0.35f, cw * 1.10f, ch * 0.85f);
        PathGradientBrush b1(&g1);
        int a1 = revealed ? (int)(58.0f + 26.0f * (1.0f - Clamp01(rt / 1.2f))) : 42;
        b1.SetCenterColor(Color(a1, 255, 206, 118));
        Color s1[] = { Color(0, 255, 206, 118) };
        int n = 1;
        b1.SetSurroundColors(s1, &n);
        g.FillPath(&b1, &g1);

        GraphicsPath g2;
        g2.AddEllipse(cx - cw * 0.60f, ch * 0.52f, cw * 1.20f, ch * 0.80f);
        PathGradientBrush b2(&g2);
        b2.SetCenterColor(Color(52, 74, 138, 255));
        Color s2[] = { Color(0, 74, 138, 255) };
        b2.SetSurroundColors(s2, &n);
        g.FillPath(&b2, &g2);
    }

    /* ---------- 2. 旋转聚光放射束（Sunburst） ---------- */
    {
        const int rays = 12;
        const float rayR = cw * 0.72f;
        const float baseRot = t * (revealed ? 0.24f : 0.75f);
        const float rayAlpha = revealed ? (22.0f + 34.0f * Clamp01(rt / 0.35f) * (0.70f + 0.30f * sinf(rt * 2.5f)))
                                        : (10.0f + 12.0f * Clamp01(t / LOTTERY_REVEAL));
        for (int i = 0; i < rays; ++i) {
            float a0 = baseRot + (float)i * (6.2831853f / rays);
            float a1 = a0 + 0.19f;
            PointF tri[3] = {
                PointF(cx, cyCenter),
                PointF(cx + cosf(a0) * rayR, cyCenter + sinf(a0) * rayR),
                PointF(cx + cosf(a1) * rayR, cyCenter + sinf(a1) * rayR)
            };
            LinearGradientBrush rb(PointF(cx, cyCenter),
                                   PointF(cx + cosf((a0 + a1) * 0.5f) * rayR * 0.75f,
                                          cyCenter + sinf((a0 + a1) * 0.5f) * rayR * 0.75f),
                                   Color((int)rayAlpha, 255, 224, 148),
                                   Color(0, 255, 224, 148));
            g.FillPolygon(&rb, tri, 3);
        }
    }

    /* 细腻星尘微粒 */
    for (int i = 0; i < 18; ++i) {
        float ph = i * 1.91f;
        float sx = card.X + card.Width * fmodf(0.07f + 0.173f * i + 0.03f * sinf(t * 0.6f + ph), 0.92f);
        float sy = card.GetBottom() - fmodf(t * S(18.0f + (float)(i % 4) * 5.0f) + ph * ch * 0.19f, card.Height);
        float sr = S(1.4f + (float)(i % 3) * 0.8f);
        int sa = (int)(65.0f + 55.0f * sinf(t * 3.1f + ph));
        SolidBrush sb(Color(sa, 255, 236, 188));
        g.FillEllipse(&sb, sx - sr, sy - sr, sr * 2.0f, sr * 2.0f);
    }

    /* ---------- 3. 揭晓瞬间：双层冲击波 + 中心光晕爆发 ---------- */
    if (revealed && rt < 1.1f) {
        float p1 = Clamp01(rt / 0.75f);
        float r1 = S(36.0f) + (float)easeOut(p1) * cw * 0.44f;
        Pen ring1(Color((int)(210.0f * (1.0f - p1)), 255, 224, 138), S(3.2f * (1.0f - p1 * 0.6f)));
        g.DrawEllipse(&ring1, cx - r1, cyCenter - r1, r1 * 2.0f, r1 * 2.0f);

        if (rt > 0.08f) {
            float p2 = Clamp01((rt - 0.08f) / 0.85f);
            float r2 = S(24.0f) + (float)easeOut(p2) * cw * 0.36f;
            Pen ring2(Color((int)(160.0f * (1.0f - p2)), 125, 210, 255), S(2.0f * (1.0f - p2 * 0.5f)));
            g.DrawEllipse(&ring2, cx - r2, cyCenter - r2, r2 * 2.0f, r2 * 2.0f);
        }

        if (rt < 0.48f) {
            float fp = rt / 0.48f;
            float fr = S(160.0f) * (0.45f + 0.85f * (float)easeOut(fp));
            GraphicsPath fl;
            fl.AddEllipse(cx - fr, cyCenter - fr, fr * 2.0f, fr * 2.0f);
            PathGradientBrush fb(&fl);
            fb.SetCenterColor(Color((int)(195.0f * (1.0f - fp)), 255, 246, 215));
            Color fs[] = { Color(0, 255, 246, 215) };
            int nf = 1;
            fb.SetSurroundColors(fs, &nf);
            g.FillPath(&fb, &fl);
        }
    }

    /* ---------- 4. 放射拖尾烟花（带重力下坠 + 亮核闪烁） ---------- */
    for (size_t i = 0; i < g_bursts.size(); ++i) {
        const Burst &b = g_bursts[i];
        float age = t - b.t0;
        if (age < 0.0f || age > 1.35f) continue;
        float p = age / 1.35f;
        float rad = (float)easeOut(p) * b.maxR;
        float tailRad = (float)easeOut(Clamp01(p - 0.14f)) * b.maxR;
        float drop = p * p * S(26.0f);
        float tailDrop = Clamp01(p - 0.14f) * Clamp01(p - 0.14f) * S(26.0f);
        int a = (int)(230.0f * powf(1.0f - p, 1.35f));

        for (int k = 0; k < b.spokes; ++k) {
            float ang = (float)k / (float)b.spokes * 6.2831853f + (float)(i % 2) * 0.15f;
            float x1 = b.x + cosf(ang) * rad;
            float y1 = b.y + sinf(ang) * rad + drop;
            float x0 = b.x + cosf(ang) * tailRad;
            float y0 = b.y + sinf(ang) * tailRad + tailDrop;

            Pen trail(Color(a * 3 / 4, b.r, b.g, b.b), S(1.8f));
            trail.SetStartCap(LineCapRound);
            trail.SetEndCap(LineCapRound);
            g.DrawLine(&trail, x0, y0, x1, y1);

            SolidBrush core(Color(a, 255, 250, 235));
            float dr = S(2.1f * (1.0f - p * 0.4f));
            g.FillEllipse(&core, x1 - dr, y1 - dr, dr * 2.0f, dr * 2.0f);
        }
    }

    /* ---------- 5. 3D 翻滚彩带 ---------- */
    for (size_t i = 0; i < g_conf.size(); ++i) {
        const Confetti &c = g_conf[i];
        if (c.y > ch + S(24.0f)) continue;
        float wScale = 0.20f + 0.80f * fabsf(cosf(c.flipPhase));
        float rw = 4.2f * c.s * wScale;
        float rh = 4.2f * c.s * c.aspect;
        int alpha = (rt > 3.6f) ? (int)(225.0f * Clamp01((4.6f - rt) / 1.0f)) : 225;
        if (alpha <= 0) continue;
        SolidBrush cb(Color(alpha, c.r, c.g, c.b));
        GraphicsState s = g.Save();
        g.TranslateTransform(c.x, c.y);
        g.RotateTransform(c.rot);
        g.FillRectangle(&cb, -rw * 0.5f, -rh * 0.5f, rw, rh);
        g.Restore(s);
    }

    /* ---------- 6. 顶部「幸运抽奖」徽章 ---------- */
    StringFormat sf;
    sf.SetAlignment(StringAlignmentCenter);
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetFormatFlags(StringFormatFlagsNoWrap);
    sf.SetTrimming(StringTrimmingEllipsisCharacter);

    {
        float pw = S(178.0f), ph = S(28.0f);
        RectF hr(cx - pw * 0.5f, card.Y + S(18.0f), pw, ph);
        GraphicsPath hp;
        GetRoundRect(hp, hr, ph * 0.5f);
        SolidBrush hbg(Color(115, 255, 214, 128));
        g.FillPath(&hbg, &hp);
        Pen hbd(Color(185, 255, 226, 152), S(1.1f));
        g.DrawPath(&hbd, &hp);
        SolidBrush ht(Color(255, 255, 244, 214));
        std::wstring title = (g_batchResults.size() >= 2)
                             ? (L"✦ 幸运抽奖 · " + IntToW((int)g_batchResults.size()) + L" 名 ✦")
                             : std::wstring(L"✦  幸 运 抽 奖  ✦");
        g.DrawString(title.c_str(), -1, g_fontSmall, hr, &sf, &ht);
    }

    /* ---------- 7. 中央舞台：悬念减速滚动 → 锁定揭晓 ---------- */
    if (!revealed) {
        /* 阶段一：高速滚动减速（模拟抽奖机逐格刹车） */
        const float p = Clamp01(t / LOTTERY_REVEAL);
        const float eased = 1.0f - powf(1.0f - p, 3.0f);
        const int totalSteps = (int)g_lotteryRoll.size();
        int idx = (totalSteps > 1) ? (int)(eased * (float)(totalSteps - 1)) : 0;
        if (idx >= totalSteps - 1 && totalSteps > 1) idx = totalSteps - 2;
        const int shownSid = (totalSteps > 0) ? g_lotteryRoll[idx] : g_result;

        /* 双轨道能量环（适当放大半径，让轮转数字与姓名完全舒展无任何遮挡） */
        const float ringR = S(104.0f);
        RectF rr(cx - ringR, cyCenter - ringR, ringR * 2.0f, ringR * 2.0f);
        GraphicsPath orbBg;
        orbBg.AddEllipse(rr);
        PathGradientBrush ob(&orbBg);
        ob.SetCenterColor(Color(135, 38, 52, 108));
        Color ose[] = { Color(25, 22, 32, 72) };
        int on = 1;
        ob.SetSurroundColors(ose, &on);
        g.FillPath(&ob, &orbBg);

        Pen track(Color(65, 160, 195, 255), S(2.0f));
        g.DrawEllipse(&track, rr);

        /* 充能进度弧（鎏金） */
        Pen charge(Color(230, 255, 214, 118), S(4.2f));
        charge.SetStartCap(LineCapRound);
        charge.SetEndCap(LineCapRound);
        g.DrawArc(&charge, rr, -90.0f, 360.0f * p);

        /* 外圈逆向高速光弧 */
        const float outR = ringR + S(12.0f);
        RectF orr(cx - outR, cyCenter - outR, outR * 2.0f, outR * 2.0f);
        Pen arc1(Color(190, 115, 210, 255), S(2.4f));
        arc1.SetStartCap(LineCapRound);
        arc1.SetEndCap(LineCapRound);
        float spinDeg = t * (480.0f - 220.0f * p);
        g.DrawArc(&arc1, orr, spinDeg, 78.0f);
        g.DrawArc(&arc1, orr, spinDeg + 180.0f, 78.0f);

        /* 滚动中的学号 + 姓名（使用 62px 专用字号 + 84px 高度绘制框，杜绝上下边缘被裁切） */
        if (shownSid > 0) {
            std::wstring nm = StudentName(shownSid);
            SolidBrush nb(Color(245, 248, 252, 255));
            if (nm.empty()) {
                RectF nr(cx - S(130.0f), cyCenter - S(46.0f), S(260.0f), S(92.0f));
                g.DrawString(IntToW(shownSid).c_str(), -1, g_fontRollNum, nr, &sf, &nb);
            } else {
                RectF nr(cx - S(130.0f), cyCenter - S(62.0f), S(260.0f), S(84.0f));
                g.DrawString(IntToW(shownSid).c_str(), -1, g_fontRollNum, nr, &sf, &nb);
                SolidBrush nmb(Color(210, 206, 228, 255));
                g.DrawString(nm.c_str(), -1, g_fontName,
                             RectF(cx - S(130.0f), cyCenter + S(22.0f), S(260.0f), S(40.0f)), &sf, &nmb);
            }
        }

        SolidBrush hint(Color(180, 185, 210, 245));
        std::wstring waitTxt = (g_batchResults.size() >= 2)
                               ? (L"正在抽取 " + IntToW((int)g_batchResults.size()) + L" 位幸运儿…")
                               : std::wstring(L"正在随机抽取中…");
        g.DrawString(waitTxt.c_str(), -1, g_fontSmall,
                     RectF(card.X, card.GetBottom() - S(48.0f), card.Width, S(24.0f)), &sf, &hint);
    } else if (g_batchResults.size() >= 2) {
        /* 阶段二（多人连抽）：多卡片阶梯弹入展示所有中奖者 */
        const int total = (int)g_batchResults.size();
        const int cols = (total <= 4) ? 2 : (total <= 6 ? 3 : 2);
        const int rows = (total + cols - 1) / cols;
        const float areaX = card.X + S(32.0f);
        const float areaY = card.Y + S(64.0f);
        const float areaW = card.Width - S(64.0f);
        const float areaH = card.Height - S(156.0f);
        const float gapX = S(14.0f), gapY = S(12.0f);
        const float cellW = (areaW - gapX * (float)(cols - 1)) / (float)cols;
        const float cellH = (areaH - gapY * (float)(rows - 1)) / (float)rows;

        for (int i = 0; i < total; ++i) {
            const float delay = 0.06f * (float)i;
            const float rp = Clamp01((rt - delay) / 0.34f);
            if (rp <= 0.0f) continue;
            float sc = EaseOutBack(rp);
            if (sc > 1.12f) sc = 1.12f;

            const int row = i / cols;
            const int col = i % cols;
            const int rowCount = (row == rows - 1 && total % cols != 0) ? (total % cols) : cols;
            const float rowW = (float)rowCount * cellW + (float)(rowCount - 1) * gapX;
            const float startX = cx - rowW * 0.5f;
            const float bx = startX + (float)col * (cellW + gapX);
            const float by = areaY + (float)row * (cellH + gapY);
            const float bcx = bx + cellW * 0.5f, bcy = by + cellH * 0.5f;

            GraphicsState st = g.Save();
            g.TranslateTransform(bcx, bcy);
            g.ScaleTransform(sc, sc);
            g.TranslateTransform(-bcx, -bcy);

            RectF cr(bx, by, cellW, cellH);
            GraphicsPath cp;
            GetRoundRect(cp, cr, S(14.0f));
            LinearGradientBrush cbg(PointF(bx, by), PointF(bx, by + cellH),
                                    Color((int)(195.0f * rp), 34, 42, 86),
                                    Color((int)(205.0f * rp), 18, 22, 52));
            g.FillPath(&cbg, &cp);
            Pen cbd(Color((int)(190.0f * rp), 255, 218, 138), S(1.3f));
            g.DrawPath(&cbd, &cp);

            const int sid = g_batchResults[i].sid;
            const std::wstring nm = StudentName(sid);
            if (rows <= 3 && !nm.empty()) {
                SolidBrush nb(Color((int)(255.0f * rp), 255, 236, 178));
                g.DrawString(IntToW(sid).c_str(), -1, (total <= 4) ? g_fontBig : g_fontDualNum,
                             RectF(bx, by + cellH * 0.08f, cellW, cellH * 0.50f), &sf, &nb);
                SolidBrush nmb(Color((int)(245.0f * rp), 255, 248, 235));
                g.DrawString(nm.c_str(), -1, (total <= 4) ? g_fontName : g_fontDualName,
                             RectF(bx + S(6.0f), by + cellH * 0.56f, cellW - S(12.0f), cellH * 0.36f), &sf, &nmb);
            } else {
                std::wstring line = nm.empty() ? IntToW(sid) : (IntToW(sid) + L"  " + nm);
                SolidBrush nb(Color((int)(255.0f * rp), 255, 242, 204));
                g.DrawString(line.c_str(), -1, (rows <= 3) ? g_fontName : g_fontDualName,
                             RectF(bx + S(8.0f), by, cellW - S(16.0f), cellH), &sf, &nb);
            }
            g.Restore(st);
        }

        const float bp2 = Clamp01((rt - 0.25f) / 0.30f);
        if (bp2 > 0.0f) {
            float bw = S(246.0f), bh = S(32.0f);
            RectF br2(cx - bw * 0.5f, card.GetBottom() - S(72.0f), bw, bh);
            GraphicsPath bpath;
            GetRoundRect(bpath, br2, bh * 0.5f);
            LinearGradientBrush bgb2(PointF(br2.X, br2.Y), PointF(br2.GetRight(), br2.Y),
                                     Color((int)(95.0f * bp2), 255, 204, 102),
                                     Color((int)(95.0f * bp2), 255, 138, 118));
            g.FillPath(&bgb2, &bpath);
            Pen bpen(Color((int)(215.0f * bp2), 255, 224, 152), S(1.1f));
            g.DrawPath(&bpen, &bpath);
            SolidBrush btb(Color((int)(250.0f * bp2), 255, 244, 218));
            g.DrawString(L"★  恭 喜 以 上 同 学  ★", -1, g_fontSmall, br2, &sf, &btb);
        }

        if (rt > 0.35f) {
            float hp = Clamp01((rt - 0.35f) / 0.35f);
            SolidBrush hint(Color((int)(155.0f * hp), 195, 210, 238));
            g.DrawString(L"点击卡片任意处关闭", -1, g_fontTiny,
                         RectF(card.X, card.GetBottom() - S(30.0f), card.Width, S(18.0f)), &sf, &hint);
        }
    } else if (g_result > 0) {
        /* 阶段二：中奖号码弹入 + 鎏金高光 + 磨砂铭牌 */
        const float rp = Clamp01(rt / 0.42f);
        float sc = EaseOutBack(rp);
        if (sc > 1.20f) sc = 1.20f;
        const float numY = ch * 0.44f;

        /* 呼吸光圈背景 */
        {
            const float auraR = S(112.0f) * (0.96f + 0.04f * sinf(rt * 3.2f));
            GraphicsPath ap;
            ap.AddEllipse(cx - auraR, numY - auraR * 0.85f, auraR * 2.0f, auraR * 1.70f);
            PathGradientBrush ab(&ap);
            ab.SetCenterColor(Color((int)(85.0f * rp), 255, 208, 112));
            Color ase[] = { Color(0, 255, 208, 112) };
            int an = 1;
            ab.SetSurroundColors(ase, &an);
            g.FillPath(&ab, &ap);
        }

        const std::wstring sidStr = IntToW(g_result);
        GraphicsState st = g.Save();
        g.TranslateTransform(cx, numY);
        g.ScaleTransform(sc, sc);
        g.TranslateTransform(-cx, -numY);

        /* 柔光外晕 */
        SolidBrush halo(Color((int)(110.0f * rp), 255, 204, 108));
        RectF haloR(cx - cw * 0.44f, numY - ch * 0.18f, cw * 0.88f, ch * 0.36f);
        g.DrawString(sidStr.c_str(), -1, g_fontGiantGlow, haloR, &sf, &halo);

        /* 立体投影 */
        SolidBrush shb(Color((int)(150.0f * rp), 6, 8, 22));
        RectF shR(cx - cw * 0.44f, numY - ch * 0.16f + S(4.0f), cw * 0.88f, ch * 0.32f);
        g.DrawString(sidStr.c_str(), -1, g_fontGiant, shR, &sf, &shb);

        /* 纯白到香槟金渐变数字 */
        RectF numR(cx - cw * 0.44f, numY - ch * 0.16f, cw * 0.88f, ch * 0.32f);
        LinearGradientBrush nb(PointF(cx, numR.Y + S(12.0f)), PointF(cx, numR.GetBottom() - S(12.0f)),
                               Color(255, 255, 255, 255), Color(255, 255, 224, 152));
        g.DrawString(sidStr.c_str(), -1, g_fontGiant, numR, &sf, &nb);
        g.Restore(st);

        /* 姓名磨砂铭牌（平滑上浮入场） */
        const float np = Clamp01((rt - 0.14f) / 0.32f);
        const std::wstring nm = StudentName(g_result);
        if (np > 0.0f && !nm.empty()) {
            const float slide = (1.0f - (float)easeOut(np)) * S(16.0f);
            const float plateW = S(260.0f), plateH = S(44.0f);
            RectF pr(cx - plateW * 0.5f, ch * 0.605f + slide, plateW, plateH);
            GraphicsPath pp;
            GetRoundRect(pp, pr, plateH * 0.5f);
            SolidBrush pbg(Color((int)(115.0f * np), 18, 24, 52));
            g.FillPath(&pbg, &pp);
            Pen pbd(Color((int)(155.0f * np), 255, 218, 142), S(1.2f));
            g.DrawPath(&pbd, &pp);

            SolidBrush nmb(Color((int)(255.0f * np), 255, 240, 206));
            g.DrawString(nm.c_str(), -1, g_fontName, pr, &sf, &nmb);
        }

        /* 底部祝贺徽章 */
        const float bp2 = Clamp01((rt - 0.28f) / 0.30f);
        if (bp2 > 0.0f) {
            float bw = S(214.0f), bh = S(32.0f);
            RectF br2(cx - bw * 0.5f, ch * 0.745f, bw, bh);
            GraphicsPath bpath;
            GetRoundRect(bpath, br2, bh * 0.5f);
            LinearGradientBrush bgb2(PointF(br2.X, br2.Y), PointF(br2.GetRight(), br2.Y),
                                     Color((int)(95.0f * bp2), 255, 204, 102),
                                     Color((int)(95.0f * bp2), 255, 138, 118));
            g.FillPath(&bgb2, &bpath);
            Pen bpen(Color((int)(215.0f * bp2), 255, 224, 152), S(1.1f));
            g.DrawPath(&bpen, &bpath);
            SolidBrush btb(Color((int)(250.0f * bp2), 255, 244, 218));
            g.DrawString(L"★  恭 喜 抽 中  ★", -1, g_fontSmall, br2, &sf, &btb);
        }

        /* 揭晓后轻提示：点击卡片任意处关闭 */
        if (rt > 0.35f) {
            float hp = Clamp01((rt - 0.35f) / 0.35f);
            SolidBrush hint(Color((int)(155.0f * hp), 195, 210, 238));
            g.DrawString(L"点击卡片任意处关闭", -1, g_fontTiny,
                         RectF(card.X, card.GetBottom() - S(30.0f), card.Width, S(18.0f)), &sf, &hint);
        }
    }

    /* 揭晓后在卡片右上角显示关闭按钮 × */
    if (revealed && rt > 0.15f) {
        float cpAlpha = Clamp01((rt - 0.15f) / 0.25f);
        float csz = S(26.0f);
        RectF cr(card.GetRight() - csz - S(14.0f), card.Y + S(14.0f), csz, csz);
        GraphicsPath cp;
        GetRoundRect(cp, cr, csz * 0.5f);
        SolidBrush cbg(Color((int)(72.0f * cpAlpha), 255, 255, 255));
        g.FillPath(&cbg, &cp);
        Pen cbd(Color((int)(95.0f * cpAlpha), 255, 235, 195), S(1.0f));
        g.DrawPath(&cbd, &cp);
        SolidBrush cxt(Color((int)(235.0f * cpAlpha), 245, 248, 255));
        g.DrawString(L"×", -1, g_fontSmall, cr, &sf, &cxt);
    }

    g.ResetClip();

    /* 舞台外框鎏金高光描边 */
    {
        LinearGradientBrush bdBrush(PointF(card.X, card.Y), PointF(card.GetRight(), card.GetBottom()),
                                    Color(210, 255, 224, 150), Color(130, 128, 182, 255));
        Pen bd(&bdBrush, S(1.6f));
        g.DrawPath(&bd, &stage);

        RectF inner = card;
        inner.Inflate(-S(2.5f), -S(2.5f));
        GraphicsPath inPath;
        GetRoundRect(inPath, inner, S(21.5f));
        Pen inBd(Color(45, 255, 255, 255), S(1.0f));
        g.DrawPath(&inBd, &inPath);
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
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, g_lotteryAnim ? g_winAlpha : (BYTE)255, AC_SRC_ALPHA };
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
    if (g_histDlg && (h == g_histDlg || IsChild(g_histDlg, h))) return true;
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
        g_drawing         = false;
        g_result          = -1;
        g_cards.clear();
        g_batchResults.clear();
        g_stackAnimStart  = 0;
        g_hasStackBottom  = false;
        g_pressCloseCard  = -1;
        g_pressWrongCard  = -1;
        g_pressBatchWrong = -1;
        g_target          = 0;
        g_progress        = 0.0;
        g_animDur         = 0;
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

static int RecordDrawHistory(int sid, const std::wstring &subject, int dateKey,
                             bool isLottery, const SYSTEMTIME &now)
{
    if (sid <= 0) return 0;
    DrawRecord rec;
    rec.id          = g_nextHistoryId++;
    rec.sid         = sid;
    rec.subject     = isLottery ? L"抽奖" : subject;
    rec.periodLabel = LivePeriodLabel();
    rec.timeText    = ClockText(now.wHour, now.wMinute);
    rec.dateKey     = dateKey;
    rec.isLottery   = isLottery;
    rec.wrongBumped = false;
    g_history.insert(g_history.begin(), rec);
    if (g_history.size() > 60) g_history.resize(60);
    return rec.id;
}

static void MarkHistoryBumped(int historyId)
{
    if (historyId <= 0) return;
    for (size_t i = 0; i < g_history.size(); ++i) {
        if (g_history[i].id == historyId) {
            g_history[i].wrongBumped = true;
            break;
        }
    }
    for (size_t i = 0; i < g_cards.size(); ++i) {
        if (g_cards[i].historyId == historyId) g_cards[i].wrongBumped = true;
        for (size_t j = 0; j < g_cards[i].batchItems.size(); ++j) {
            if (g_cards[i].batchItems[j].historyId == historyId)
                g_cards[i].batchItems[j].wrongBumped = true;
        }
    }
    RefreshHistoryList();
}

static void ClosePanel()
{
    g_drawing         = false;
    g_result          = -1;
    g_cards.clear();
    g_batchResults.clear();
    g_stackAnimStart  = 0;
    g_hasStackBottom  = false;
    g_pressCloseCard  = -1;
    g_pressWrongCard  = -1;
    g_pressBatchWrong = -1;
    SetPanelTarget(0);
}

static void RemoveCardAt(int index)
{
    if (index < 0 || index >= (int)g_cards.size()) return;
    const bool wasDrawing = g_cards[index].drawing;
    if (g_cards.size() <= 1) {
        ClosePanel();
        return;
    }
    /* 先锁住当前卡片视觉坐标与底部基线，移除目标卡片后，上方卡片将向下平滑滑落补齐空位 */
    SyncStackBottomAnchor((int)g_cards.size());
    SnapshotCardRects();
    g_cards.erase(g_cards.begin() + index);
    SyncStackBottomAnchor((int)g_cards.size());
    if (wasDrawing) g_drawing = false;
    g_pressCloseCard  = -1;
    g_pressWrongCard  = -1;
    g_pressBatchWrong = -1;
    g_stackAnimStart  = NonZeroTick();
}

static void StartDraw()
{
    if (g_drawing || g_lotteryAnim) return;
    if (g_collapsed) OpenCollapsedForThisPeriod();   /* 收起态下抽签先展开整颗球 */
    UpdateFlip();                  /* 按球当前位置确定面板往哪边弹 */

    SYSTEMTIME now;
    GetLocalTime(&now);
    CaptureDrawContext(now);
    if (g_drawCount > 1) g_resultCaption += L" · 连抽" + IntToW(g_drawCount) + L"人";

    /* 是否将本次抽取叠加入多框结果栈：
       普通单人模式 + 当前已有尚未收起的单人结果卡 → 保留旧卡并上移（最多 4 张，超 4 张自动淘汰最旧的） */
    const bool hasStackable = (!g_lotteryMode && g_drawCount == 1 && g_target == 1 && g_progress > 0.2 &&
                               !g_cards.empty() && g_cards.back().batchItems.size() < 2 && g_cards.back().sid > 0);

    ResultCard card;
    card.sid         = -1;
    card.subject     = g_resultSubject;
    card.caption     = g_resultCaption;
    card.dateKey     = g_resultDate;
    card.drawing     = true;
    card.finishTime  = 0;
    card.wrongBumped = false;
    card.historyId   = 0;
    card.hasAnimFrom = false;
    card.animX0 = card.animY0 = card.animW0 = card.animH0 = 0.0f;

    if (hasStackable) {
        SyncStackBottomAnchor((int)g_cards.size());
        SnapshotCardRects();
        if ((int)g_cards.size() >= MAX_STACK_CARDS) {
            g_cards.erase(g_cards.begin()); /* 已满 4 张时自动淘汰最旧那张（仍在历史速览中保留） */
        }
        SyncStackBottomAnchor((int)g_cards.size() + 1);
        /* 新卡从底部位置平滑展开 */
        float tx, ty, tw, th;
        CardTargetRect((int)g_cards.size(), (int)g_cards.size() + 1, tx, ty, tw, th);
        card.hasAnimFrom = true;
        card.animX0 = tx;
        card.animY0 = ty + th - S(18.0f);
        card.animW0 = tw;
        card.animH0 = S(18.0f);
        g_cards.push_back(card);
        g_stackAnimStart = NonZeroTick();
    } else {
        g_hasStackBottom = false;
        g_cards.clear();
        g_cards.push_back(card);
        SyncStackBottomAnchor(1);
        g_stackAnimStart = 0;
    }

    g_drawing         = true;
    g_result          = -1;
    g_batchResults.clear();
    g_pressCloseCard  = -1;
    g_pressWrongCard  = -1;
    g_pressBatchWrong = -1;
    SetPanelTarget(1);
    g_drawStart       = GetTickCount();
    /* 异步归还焦点给点球前的前台程序（PPT / 希沃），让自己不再占着焦点。 */
    PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
}

static void FinishDraw()
{
    SYSTEMTIME now;
    GetLocalTime(&now);

    /* 找到正在旋转抽取的那张卡片（通常为最后一张，避免期间旧卡独立过期导致索引变化） */
    int drawIdx = -1;
    for (int i = (int)g_cards.size() - 1; i >= 0; --i) {
        if (g_cards[i].drawing) { drawIdx = i; break; }
    }
    if (drawIdx < 0) {
        ResultCard fallback;
        fallback.sid = -1; fallback.subject = g_resultSubject; fallback.caption = g_resultCaption;
        fallback.dateKey = g_resultDate; fallback.drawing = true; fallback.finishTime = 0;
        fallback.wrongBumped = false; fallback.historyId = 0; fallback.hasAnimFrom = false;
        g_cards.push_back(fallback);
        drawIdx = (int)g_cards.size() - 1;
    }

    ResultCard &card = g_cards[drawIdx];
    if (Data_LocalDateKey(now) != card.dateKey) {
        CaptureDrawContext(now);
        if (g_drawCount > 1) g_resultCaption += L" · 连抽" + IntToW(g_drawCount) + L"人";
        card.dateKey = g_resultDate;
        card.subject = g_resultSubject;
        card.caption = g_resultCaption;
    }

    g_batchResults.clear();
    g_pressBatchWrong = -1;
    card.batchItems.clear();

    if (g_drawCount > 1) {
        std::vector<int> picked = DrawStudentsBatch(card.subject, g_drawCount, g_lotteryMode);
        for (size_t i = 0; i < picked.size(); ++i) {
            int hid = RecordDrawHistory(picked[i], card.subject, card.dateKey, g_lotteryMode, now);
            BatchItem bi{picked[i], false, hid};
            card.batchItems.push_back(bi);
            g_batchResults.push_back(bi);
        }
        card.sid       = picked.empty() ? 0 : picked[0];
        card.historyId = card.batchItems.empty() ? 0 : card.batchItems[0].historyId;
    } else {
        /* 抽奖模式使用完全独立的权重与已抽轮次，平时上课走各科独立权重 */
        const int sid = g_lotteryMode ? DrawLotteryStudent(NULL) : DrawStudent(card.subject, NULL);
        card.sid       = sid > 0 ? sid : 0;
        card.historyId = RecordDrawHistory(card.sid, card.subject, card.dateKey, g_lotteryMode, now);
    }

    const DWORD finishTick = GetTickCount();
    card.drawing     = false;
    card.finishTime  = finishTick; /* 本卡独立计时起点，不影响其它已有卡片的倒计时 */
    g_result         = card.sid;
    g_resultTime     = finishTick;
    g_drawing        = false;
    RefreshHistoryList();
    SetPanelTarget(1);

    if (g_lotteryMode && g_result > 0) {
        EnterLottery();
        if (g_big) ClampPos();
    }
    PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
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
    /* 输入框或历史速览窗口开着时不要抢置顶 */
    if (g_timeDlg || g_histDlg) return;
    /* 面板滑动或卡片补位动画中不重排 z-order：SetWindowPos 会触发一次 DWM 重合成，动画里就是一次卡顿 */
    if (g_animDur > 0 || g_stackAnimStart != 0) return;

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
    if (g_stackAnimStart != 0) {
        if (GetTickCount() - g_stackAnimStart >= STACK_ANIM_MS) {
            g_stackAnimStart = 0;
            for (size_t i = 0; i < g_cards.size(); ++i) g_cards[i].hasAnimFrom = false;
            g_syncFrame = true;
        }
        changed = true;
    }
    if (g_drawing) {
        g_spin += SPIN_STEP;
        if (g_spin > 6.2831853f) g_spin -= 6.2831853f;
        changed = true;
        /* 抽奖大窗自带 1.65s 滚动减速动画，点球后直接弹出大窗，不再在侧边干等 1 秒 */
        const DWORD waitMs = g_lotteryMode ? 0u : (DWORD)DRAW_MS;
        if (GetTickCount() - g_drawStart >= waitMs) {
            FinishDraw();
            changed = true;
        }
    }
    /* 抽奖动画进行中：推进粒子，并按「面板停留时间」决定自动关闭（0=不自动关，点击随时关） */
    if (g_lotteryAnim) {
        UpdateLotteryParticles(dt);
        const float autoCloseSec = LotteryAutoCloseSec();
        const float lt = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
        if (autoCloseSec > 0.0f && lt > autoCloseSec) {
            ExitLottery();
            ClampPos();
            ClosePanel();
            PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
        }
        changed = true;
    }
    /* 各张卡片彼此独立计时：哪张先到 g_hideMs，就只自动收起哪一张，不影响其它卡片 */
    if (!g_lotteryAnim && g_target == 1 && g_hideMs > 0 && !g_cards.empty()) {
        const DWORD nowTick = GetTickCount();
        bool anyExpired = false;
        for (size_t i = 0; i < g_cards.size(); ++i) {
            if (!g_cards[i].drawing && (nowTick - g_cards[i].finishTime >= g_hideMs)) {
                anyExpired = true;
                break;
            }
        }
        if (anyExpired) {
            SyncStackBottomAnchor((int)g_cards.size());
            SnapshotCardRects();
            for (size_t i = 0; i < g_cards.size(); ) {
                if (!g_cards[i].drawing && (nowTick - g_cards[i].finishTime >= g_hideMs)) {
                    g_cards.erase(g_cards.begin() + (int)i);
                } else {
                    ++i;
                }
            }
            g_pressCloseCard  = -1;
            g_pressWrongCard  = -1;
            g_pressBatchWrong = -1;
            if (g_cards.empty()) {
                ClosePanel();
            } else {
                SyncStackBottomAnchor((int)g_cards.size());
                g_stackAnimStart = NonZeroTick();
            }
            changed = true;
        }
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


/* --- 自定义连抽人数输入框（右键菜单 → 连抽人数 → 自定义…） --- */
static bool AskDrawCount(int cur, int *out)
{
    if (!RegisterTimeDlg()) return false;
    g_timeOk  = false;
    g_timeVal = (DWORD)cur;

    const int cw = S(430.0f), ch = S(132.0f);
    DWORD st = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_TOPMOST;
    RECT rc = { 0, 0, cw, ch };
    AdjustWindowRectEx(&rc, st, FALSE, ex);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;

    const RECT work = WorkAreaAt(BallScreenPoint());
    int px = work.left + (work.right - work.left - ww) / 2;
    int py = work.top + (work.bottom - work.top - wh) / 2;

    g_timeDlg = CreateWindowExW(ex, kTimeCls, L"自定义连抽人数", st,
                                px, py, ww, wh, NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!g_timeDlg) return false;

    /* 复用小对话框，替换静态提示文字 */
    HWND child = GetWindow(g_timeDlg, GW_CHILD);
    int staticIdx = 0;
    while (child) {
        wchar_t cls[32] = {0};
        GetClassNameW(child, cls, 31);
        if (lstrcmpiW(cls, L"STATIC") == 0) {
            if (staticIdx == 0) SetWindowTextW(child, L"每次点击悬浮球同时抽取几名学生？");
            else if (staticIdx == 1) SetWindowTextW(child, L"人（1 = 默认单抽，最多 10 人）");
            ++staticIdx;
        }
        child = GetWindow(child, GW_HWNDNEXT);
    }
    SendMessageW(g_timeEdit, EM_SETLIMITTEXT, 2, 0);
    SetWindowTextW(g_timeEdit, IntToW(cur).c_str());
    ShowWindow(g_timeDlg, SW_SHOW);
    UpdateWindow(g_timeDlg);
    SetWindowPos(g_hwnd, g_timeDlg, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetForegroundWindow(g_timeDlg);
    SetFocus(g_timeEdit);
    SendMessageW(g_timeEdit, EM_SETSEL, 0, -1);

    while (IsWindow(g_timeDlg)) {
        MSG msg;
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                if (IsWindow(g_timeDlg)) DestroyWindow(g_timeDlg);
                PostQuitMessage(0);
                break;
            }
            if (!IsDialogMessageW(g_timeDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else {
            OnFrame();
            Sleep(8);
        }
    }
    g_timeDlg = NULL;
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    if (g_timeOk && out) {
        /* TimeDlgProc 会把值乘以 1000 存入 g_timeVal，这里还原为人数并夹取到 1..10 */
        int n = (int)(g_timeVal / 1000);
        if (n < 1) n = 1;
        if (n > 10) n = 10;
        *out = n;
        return true;
    }
    return false;
}

/* --- 点名历史速览窗口（非模态、置顶，支持直接对历史记录执行答错加权） --- */
static const wchar_t *kHistCls = L"ChouXuehaoHistDlg";
enum { IDC_HIST_LV = 2101, IDC_HIST_BUMP, IDC_HIST_CLEAR, IDC_HIST_CLOSE, IDC_HIST_STATUS };

static void RefreshHistoryList()
{
    if (!g_histLv || !IsWindow(g_histLv)) return;
    int selId = 0;
    int sel = ListView_GetNextItem(g_histLv, -1, LVNI_SELECTED);
    if (sel >= 0) {
        LVITEMW cur; ZeroMemory(&cur, sizeof(cur));
        cur.mask = LVIF_PARAM; cur.iItem = sel;
        if (ListView_GetItem(g_histLv, &cur)) selId = (int)cur.lParam;
    }

    SYSTEMTIME now;
    GetLocalTime(&now);
    const int today = Data_LocalDateKey(now);

    SendMessageW(g_histLv, WM_SETREDRAW, FALSE, 0);
    (void)ListView_DeleteAllItems(g_histLv);
    int restoreRow = -1;
    for (size_t i = 0; i < g_history.size(); ++i) {
        const DrawRecord &rec = g_history[i];
        LVITEMW it; ZeroMemory(&it, sizeof(it));
        it.mask = LVIF_TEXT | LVIF_PARAM;
        it.iItem = (int)i;
        it.lParam = rec.id;
        it.pszText = (LPWSTR)rec.timeText.c_str();
        int row = ListView_InsertItem(g_histLv, &it);
        if (row < 0) continue;
        if (rec.id == selId) restoreRow = row;

        ListView_SetItemText(g_histLv, row, 1, (LPWSTR)rec.subject.c_str());
        std::wstring sidTxt = IntToW(rec.sid);
        ListView_SetItemText(g_histLv, row, 2, (LPWSTR)sidTxt.c_str());
        std::wstring nm = StudentName(rec.sid);
        if (nm.empty()) nm = L"—";
        ListView_SetItemText(g_histLv, row, 3, (LPWSTR)nm.c_str());

        std::wstring st;
        if (rec.isLottery) st = L"抽奖结果";
        else if (rec.wrongBumped) st = L"✓ 已答错加权";
        else if (rec.dateKey != today) st = L"已跨日";
        else st = L"—";
        ListView_SetItemText(g_histLv, row, 4, (LPWSTR)st.c_str());
    }
    if (restoreRow >= 0) {
        ListView_SetItemState(g_histLv, restoreRow, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    } else if (!g_history.empty()) {
        ListView_SetItemState(g_histLv, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(g_histLv, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_histLv, NULL, TRUE);
}

static void BumpSelectedHistory()
{
    if (!g_histLv || !IsWindow(g_histLv)) return;
    int sel = ListView_GetNextItem(g_histLv, -1, LVNI_SELECTED);
    if (sel < 0) {
        if (g_histStatus) SetWindowTextW(g_histStatus, L"请先在上方选中一条点名记录。");
        return;
    }
    LVITEMW it; ZeroMemory(&it, sizeof(it));
    it.mask = LVIF_PARAM; it.iItem = sel;
    if (!ListView_GetItem(g_histLv, &it)) return;
    int id = (int)it.lParam;

    DrawRecord *target = NULL;
    for (size_t i = 0; i < g_history.size(); ++i) {
        if (g_history[i].id == id) { target = &g_history[i]; break; }
    }
    if (!target) return;

    if (target->isLottery) {
        if (g_histStatus) SetWindowTextW(g_histStatus, L"抽奖记录不参与课堂答错加权；如需调权重请用 lottery 账号登录管理。");
        return;
    }
    if (target->wrongBumped) {
        if (g_histStatus) SetWindowTextW(g_histStatus, L"该条点名记录已标记过答错加权。");
        return;
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    if (Data_LocalDateKey(now) != target->dateKey) {
        if (g_histStatus) SetWindowTextW(g_histStatus, L"该条记录已跨日，不再调整今日权重或已抽记录。");
        RefreshHistoryList();
        return;
    }

    Data_BumpWrong(target->subject, target->sid);
    MarkHistoryBumped(target->id);
    if (g_dataDirty) SaveDataWithFeedback();
    Render();

    std::wstring label = StudentLabel(target->sid);
    std::wstring msg = L"已为「" + target->subject + L"」" + label + L" 标记答错加权并保存。";
    if (g_histStatus) SetWindowTextW(g_histStatus, msg.c_str());
}

static LRESULT CALLBACK HistDlgProc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE: {
        HINSTANCE hi = GetModuleHandleW(NULL);
        int dpiY = (int)(96.0f * g_scale + 0.5f);
        g_histFont = CreateFontW(-MulDiv(9, dpiY, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                 L"Microsoft YaHei UI");
        HFONT f = g_histFont ? g_histFont : (HFONT)GetStockObject(DEFAULT_GUI_FONT);

        HWND tip = CreateWindowExW(0, L"STATIC",
            L"本次运行点名记录（最新在最前 · 选中或双击记录可直接答错加权）：",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            S(14.0f), S(10.0f), S(492.0f), S(22.0f), h, NULL, hi, NULL);
        SendMessageW(tip, WM_SETFONT, (WPARAM)f, TRUE);

        g_histLv = CreateWindowExW(0, L"SysListView32", L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
            S(14.0f), S(36.0f), S(492.0f), S(258.0f), h, (HMENU)(INT_PTR)IDC_HIST_LV, hi, NULL);
        SendMessageW(g_histLv, WM_SETFONT, (WPARAM)f, TRUE);
        (void)ListView_SetExtendedListViewStyle(g_histLv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);

        static const wchar_t *kCols[5] = { L"时间", L"科目", L"学号", L"姓名", L"状态" };
        static const int kW[5] = { 64, 78, 56, 118, 152 };
        for (int i = 0; i < 5; ++i) {
            LVCOLUMNW c; ZeroMemory(&c, sizeof(c));
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
            c.pszText = (LPWSTR)kCols[i];
            c.cx = S((float)kW[i]);
            c.iSubItem = i;
            (void)ListView_InsertColumn(g_histLv, i, &c);
        }

        g_histStatus = CreateWindowExW(0, L"STATIC", L"选中学生后点击「答错加权」即可立即生效。",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE,
            S(14.0f), S(300.0f), S(492.0f), S(22.0f), h, (HMENU)(INT_PTR)IDC_HIST_STATUS, hi, NULL);
        SendMessageW(g_histStatus, WM_SETFONT, (WPARAM)f, TRUE);

        g_histBumpBtn = CreateWindowExW(0, L"BUTTON", L"× 对选中学生答错加权",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            S(14.0f), S(328.0f), S(186.0f), S(32.0f), h, (HMENU)(INT_PTR)IDC_HIST_BUMP, hi, NULL);
        g_histClearBtn = CreateWindowExW(0, L"BUTTON", L"清空列表",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            S(212.0f), S(328.0f), S(96.0f), S(32.0f), h, (HMENU)(INT_PTR)IDC_HIST_CLEAR, hi, NULL);
        HWND closeBtn = CreateWindowExW(0, L"BUTTON", L"关闭",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
            S(410.0f), S(328.0f), S(96.0f), S(32.0f), h, (HMENU)(INT_PTR)IDC_HIST_CLOSE, hi, NULL);
        SendMessageW(g_histBumpBtn, WM_SETFONT, (WPARAM)f, TRUE);
        SendMessageW(g_histClearBtn, WM_SETFONT, (WPARAM)f, TRUE);
        SendMessageW(closeBtn, WM_SETFONT, (WPARAM)f, TRUE);
        RefreshHistoryList();
        return 0;
    }
    case WM_COMMAND: {
        int id = (int)LOWORD(wp), code = (int)HIWORD(wp);
        if (code == BN_CLICKED) {
            if (id == IDC_HIST_BUMP || id == IDOK) BumpSelectedHistory();
            else if (id == IDC_HIST_CLEAR) {
                g_history.clear();
                RefreshHistoryList();
                if (g_histStatus) SetWindowTextW(g_histStatus, L"已清空历史列表（不影响已抽轮次与权重）。");
            } else if (id == IDC_HIST_CLOSE || id == IDCANCEL) {
                DestroyWindow(h);
            }
        }
        return 0;
    }
    case WM_NOTIFY: {
        LPNMHDR nh = (LPNMHDR)lp;
        if (nh && nh->hwndFrom == g_histLv && nh->code == NM_DBLCLK) {
            BumpSelectedHistory();
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        g_histDlg = g_histLv = g_histBumpBtn = g_histClearBtn = g_histStatus = NULL;
        PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
        return 0;
    case WM_NCDESTROY:
        if (g_histFont) { DeleteObject(g_histFont); g_histFont = NULL; }
        break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void OpenHistoryQuickView()
{
    if (g_histDlg && IsWindow(g_histDlg)) {
        RefreshHistoryList();
        SetForegroundWindow(g_histDlg);
        return;
    }
    INITCOMMONCONTROLSEX icc;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc;
    if (!GetClassInfoExW(GetModuleHandleW(NULL), kHistCls, &wc)) {
        ZeroMemory(&wc, sizeof(wc));
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = HistDlgProc;
        wc.hInstance     = GetModuleHandleW(NULL);
        wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        wc.lpszClassName = kHistCls;
        wc.hIcon         = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1));
        wc.hIconSm       = wc.hIcon;
        RegisterClassExW(&wc);
    }

    const int cw = S(520.0f), ch = S(374.0f);
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    DWORD ex = WS_EX_TOPMOST | WS_EX_CONTROLPARENT;
    RECT rc = { 0, 0, cw, ch };
    AdjustWindowRectEx(&rc, st, FALSE, ex);
    int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
    const RECT work = WorkAreaAt(BallScreenPoint());
    int px = work.left + (work.right - work.left - ww) / 2;
    int py = work.top + (work.bottom - work.top - wh) / 2;

    g_histDlg = CreateWindowExW(ex, kHistCls, L"抽学号 · 点名历史速览", st,
                                px, py, ww, wh, g_hwnd, NULL, GetModuleHandleW(NULL), NULL);
    if (g_histDlg) {
        ShowWindow(g_histDlg, SW_SHOW);
        SetForegroundWindow(g_histDlg);
    }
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
    AppendMenuW(menu, MF_STRING, 1, g_drawCount > 1 ? (L"再抽一次（连抽 " + IntToW(g_drawCount) + L" 人）").c_str() : L"再抽一次");
    AppendMenuW(menu, MF_STRING, 2, L"收起面板");
    {
        std::wstring histTitle = L"点名历史速览…";
        if (!g_history.empty()) histTitle += L"（最近 " + IntToW((int)g_history.size()) + L" 条）";
        AppendMenuW(menu, MF_STRING, 340, histTitle.c_str());
    }
    {
        HMENU cntMenu = CreatePopupMenu();
        for (int n = 1; n <= 6; ++n) {
            std::wstring label = (n == 1) ? L"1 人（默认单抽）" : (IntToW(n) + L" 人");
            AppendMenuW(cntMenu, MF_STRING | (g_drawCount == n ? MF_CHECKED : 0), 350 + (UINT)n, label.c_str());
        }
        AppendMenuW(cntMenu, MF_SEPARATOR, 0, NULL);
        AppendMenuW(cntMenu, MF_STRING | (g_drawCount > 6 ? MF_CHECKED : 0), 360, L"自定义人数…（1~10 人）");
        std::wstring cntTitle = L"连抽人数（当前 " + IntToW(g_drawCount) + L" 人）";
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)cntMenu, cntTitle.c_str());
    }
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
    AppendMenuW(menu, MF_STRING, 6, L"重置已抽记录（含课堂与抽奖）");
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
    } else if (cmd == 340) {
        OpenHistoryQuickView();
    } else if (cmd >= 351 && cmd <= 356) {
        g_drawCount = cmd - 350;
        Render();
    } else if (cmd == 360) {
        int got = g_drawCount;
        if (AskDrawCount(g_drawCount, &got)) {
            g_drawCount = got;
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
    if (cmd != 3 && cmd != 4 && cmd != 320 && cmd != 340 && cmd != 360) {
        PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
    }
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
        if (g_lotteryAnim) {
            /* 揭晓中奖者后允许点击抽奖卡片任意位置提前关闭 */
            float lt = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
            if (lt >= LOTTERY_REVEAL + 0.15f) {
                ExitLottery();
                ClampPos();
                ClosePanel();
                Render();
                PostMessage(g_hwnd, WM_RESTORE_FOCUS, 0, 0);
            }
            g_mouseDown = false;
            return 0;
        }
        g_mouseDown = true;
        g_dragging  = false;
        g_downBall  = HitBall(x, y);
        g_downPanel = HitPanel(x, y);
        g_pressBatchWrong = g_downPanel ? HitBatchWrong(x, y) : -1;
        g_pressCloseCard  = g_downPanel ? HitCardClose(x, y)  : -1;
        g_pressWrongCard  = (g_downPanel && g_pressBatchWrong < 0) ? HitCardWrong(x, y) : -1;
        if (g_pressWrongCard >= 0 && g_cards[g_pressWrongCard].wrongBumped) g_pressWrongCard = -1;
        if (g_pressCloseCard >= 0 || g_pressWrongCard >= 0 || g_pressBatchWrong >= 0) Render();
        if (g_downBall || g_downPanel) {
            CaptureFocusOnBallDown();
            SetCapture(hwnd);
        }
        GetCursorPos(&g_ptDown);
        g_dragBallStart = BallScreenPoint();
        return 0;
    }
    case WM_CAPTURECHANGED:
    case WM_CANCELMODE: {
        if (g_mouseDown || g_dragging || g_pressCloseCard >= 0 || g_pressWrongCard >= 0 || g_pressBatchWrong >= 0) {
            bool wasDragging = g_dragging;
            g_mouseDown = g_dragging = g_downBall = g_downPanel = false;
            g_pressCloseCard = g_pressWrongCard = g_pressBatchWrong = -1;
            if (wasDragging) { ClampPos(); SavePos(); }
            Render();
        }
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
            g_hasStackBottom = false;
            g_stackAnimStart = 0;
            UpdateFlip();
            Render();
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        if (g_mouseDown) {
            g_mouseDown = false;
            g_pressCloseCard  = -1;
            g_pressWrongCard  = -1;
            g_pressBatchWrong = -1;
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
                    int closeIdx = HitCardClose(x, y);
                    int batchIdx = HitBatchWrong(x, y);
                    int wrongIdx = (batchIdx < 0) ? HitCardWrong(x, y) : -1;
                    if (closeIdx >= 0) {
                        RemoveCardAt(closeIdx); /* 独立关闭对应卡片，其余卡片保持各自倒计时 */
                        Render();
                    } else if (batchIdx >= 0 && g_cards.size() == 1 && batchIdx < (int)g_cards[0].batchItems.size()) {
                        ResultCard &card = g_cards[0];
                        BatchItem &item = card.batchItems[batchIdx];
                        if (!item.wrongBumped) {
                            SYSTEMTIME now;
                            GetLocalTime(&now);
                            if (Data_LocalDateKey(now) == card.dateKey) {
                                Data_BumpWrong(card.subject, item.sid);
                                item.wrongBumped = true;
                                MarkHistoryBumped(item.historyId);
                                if (g_dataDirty) SaveDataWithFeedback();
                            } else {
                                RefreshSubject(now);
                                MessageBoxW(hwnd, L"结果已跨日，未调整权重或今天的已抽记录。",
                                            L"答错加权", MB_ICONINFORMATION | MB_OK);
                            }
                        }
                        Render();
                    } else if (wrongIdx >= 0 && wrongIdx < (int)g_cards.size()) {
                        ResultCard &card = g_cards[wrongIdx];
                        if (!card.wrongBumped) {
                            SYSTEMTIME now;
                            GetLocalTime(&now);
                            if (Data_LocalDateKey(now) == card.dateKey) {
                                Data_BumpWrong(card.subject, card.sid);
                                card.wrongBumped = true;
                                MarkHistoryBumped(card.historyId);
                                if (g_dataDirty) SaveDataWithFeedback();
                            } else {
                                RefreshSubject(now);
                                MessageBoxW(hwnd, L"该结果已跨日，未调整权重或今天的已抽记录。",
                                            L"答错加权", MB_ICONINFORMATION | MB_OK);
                            }
                        }
                        Render();
                    } else {
                        int cardIdx = HitCardIndex(x, y);
                        if (cardIdx >= 0) RemoveCardAt(cardIdx);
                        else ClosePanel();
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
        if (g_lotteryAnim) return HTCLIENT;
        POINT p = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ScreenToClient(hwnd, &p);
        if (HitBall(p.x, p.y) || HitPanel(p.x, p.y)) return HTCLIENT;
        return HTTRANSPARENT;
    }
    case WM_SETCURSOR: {
        if (g_lotteryAnim) {
            float lt = (float)(GetTickCount() - g_lotteryStart) / 1000.0f;
            SetCursor(LoadCursor(NULL, lt >= LOTTERY_REVEAL + 0.15f ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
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
            g_hasStackBottom = false;
            g_stackAnimStart = 0;
            UpdateFlip();
            Render();
        }
        break;
    case WM_DESTROY:
        if (g_histDlg && IsWindow(g_histDlg)) DestroyWindow(g_histDlg);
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
    delete g_fontRollNum;   g_fontRollNum = NULL;
    delete g_fontDualNum;   g_fontDualNum = NULL;
    delete g_fontDualName;  g_fontDualName = NULL;
    delete g_fontCompact;   g_fontCompact = NULL;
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
    g_fontRollNum   = MakeFloatFont(62.0f, bold);
    g_fontDualNum   = MakeFloatFont(21.0f, bold);
    g_fontDualName  = MakeFloatFont(16.5f, bold);
    g_fontCompact   = MakeFloatFont(14.5f, bold);
    g_fontDualTiny  = MakeFloatFont(10.5f);
    if (g_fontBig && g_fontSmall && g_fontBall && g_fontTiny && g_fontName &&
        g_fontGiant && g_fontGiantGlow && g_fontRollNum && g_fontDualNum && g_fontDualName && g_fontCompact && g_fontDualTiny) return true;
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
            if (g_histDlg && IsWindow(g_histDlg) && (msg.hwnd == g_histDlg || IsChild(g_histDlg, msg.hwnd))) {
                if (IsDialogMessageW(g_histDlg, &msg)) continue;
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

