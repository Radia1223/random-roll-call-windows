/* =====================================================================
   data.h —— 抽学号浮窗 数据模型 / 持久化 / 加权抽签 / 课表匹配
   ===================================================================== */
#ifndef CHOUXUEHAO_DATA_H
#define CHOUXUEHAO_DATA_H

#include <windows.h>
#include <string>
#include <vector>
#include <map>
#include <set>

/* ---------------- 旧学号表 ----------------
   原版的 s[116] 表（同一个学号出现多次）已移入 data.cpp，
   改名为 kLegacyTableS，只作为历史存档、不参与任何概率计算。
   现在的抽签基数 = g_data.students（完全来自数据文件，无内置默认名单）。 */

/* ---------------- 数据结构 ---------------- */
struct TimeSlot {                   /* 节次时间（全局共用） */
    int period;                     /* 第几节，从 0 开始（0 = 早读） */
    int startMin;                   /* 距离 0 点的分钟数 */
    int endMin;
};

struct Teacher {
    std::wstring user;              /* 登录账号 */
    std::wstring pass;              /* 密码 */
    std::wstring name;              /* 显示姓名 */
    std::vector<std::wstring> subjects;   /* 负责的科目 */
};

struct AppData {
    std::wstring superUser, superPass;              /* 超级管理员 */
    std::wstring lotteryUser = L"lottery";          /* 抽奖管理员账号（独立管理抽奖权重） */
    std::wstring lotteryPass = L"LOTTERYmanagement";/* 抽奖管理员密码 */

    std::vector<int>          students;             /* 参与抽签的学号（来自数据文件，空 = 未导入名单） */
    std::vector<std::wstring> subjects;             /* 科目列表 */
    std::vector<Teacher>      teachers;             /* 老师账号 */
    std::vector<TimeSlot>     slots;                /* 节次时间表 */

    /* 课表：timetable[星期 1..7][节次] = 科目（空串表示没课） */
    std::map<int, std::map<int, std::wstring> > timetable;

    /* 权重：weights[科目][学号] = 概率倍数，缺失视为 1.0 */
    std::map<std::wstring, std::map<int, double> > weights;

    /* 抽奖模式独立权重：lotteryWeights[学号] = 概率倍数，缺失视为 1.0（与平时上课完全隔离） */
    std::map<int, double> lotteryWeights;

    /* 花名册：学号 -> 姓名（可空） */
    std::map<int, std::wstring> roster;

    std::wstring lockedSubject;     /* 兼容旧文件，查询当前科目时忽略 */
    std::wstring lastSubject;       /* 上次从课表匹配到的非空科目 */

    int  specialDay = 0;            /* 0=跟随实际日期；1..7=当天借用的星期 */
    int  specialDate = 0;           /* 调课生效的本地日期 YYYYMMDD；0=未指定 */

    /* 下面两项存进数据文件（跟 exe 走）而不只放注册表：学校机房普遍有还原软件，
       重启后注册表被打回原形，数据文件跟着 U 盘就不会丢 */
    int  hideMs     = -1;           /* 面板停留毫秒；-1 = 数据文件里还没写过（用注册表/默认） */
    int  adminZoom  = 0;            /* 管理界面缩放百分比（70~200）；0 = 还没写过 */

    /* 浮窗位置同步存入数据文件，避免 C 盘整盘还原后每天复位 */
    bool hasWinPos  = false;
    int  winX       = 0;
    int  winY       = 0;
    bool winFlip    = true;

    /* 使用偏好：这些科目上课时浮窗自动收起为边缘 ">" 把手，点击才展开；
       不在集合里的科目正常显示完整浮窗。存进 [prefs] 段。 */
    std::set<std::wstring> hiddenSubjects;
};

/* ---------------- 运行时全局 ---------------- */
extern AppData      g_data;
extern std::wstring g_dataPath;     /* 正在使用的数据文件全路径（固化/固定版为 exe 路径） */
extern bool         g_dataFromFile; /* true=来自数据文件 false=来自内嵌快照 */
extern bool         g_embeddedMode; /* true=固化版/固定版单文件内嵌读写模式（不生成 txt） */
extern bool         g_superLocked;  /* true=固定版（超级管理员账号与密码永久锁定不可更改） */
extern bool         g_dataDirty;    /* 有未保存的改动 */
extern bool         g_adminOpen;     /* 管理窗口是否打开（打开时浮窗暂停抢置顶） */
extern std::wstring g_lastDataError; /* 最近一次数据加载/保存失败的具体原因 */

/* ---------------- 初始化 / 存取 ---------------- */
bool Data_Bootstrap(const std::wstring &directory = std::wstring()); /* 指定目录时只在该目录读写；失败时不得启动 */
bool Data_Load();                    /* 从 g_dataPath 读 */
bool Data_Save();                    /* 写 g_dataPath（先备份一份 .bak） */
bool Data_ReloadIfChanged();         /* 检测到磁盘 TXT 被外部修改时自动热重载 */
void Data_SeedDefaults(AppData &d); /* 填预置示例数据 */
void Data_Normalize();              /* 补齐：科目去重、课表补空、权重清理 */

/* 按节读写：管理界面直接复用同一套解析器，避免两处格式打架 */
std::wstring Data_SectionBody(const std::wstring &section);              /* 取某节正文 */
bool         Data_UpdateSection(const std::wstring &section, const std::wstring &body,
                                std::wstring *error = NULL);
bool         Data_UpdateAccounts(const std::wstring &user, const std::wstring &pass,
                                 const std::wstring &teachers, std::wstring *error = NULL);
bool         Data_ParseWeight(const std::wstring &text, double &weight);

/* ---------------- 查询 / 抽签 ---------------- */
/* 抽签池：花名册里登记了姓名的学号（杜绝没名字的学号出现/占权重/被抽到）；
   花名册为空（或一个名字都没有）时，退回名单 [students] 本身。 */
std::vector<int> Data_DrawPool();
/* 抽签基数：名单里每人基点 1.0，加权在此基础上乘倍数，
   所以权重 1 = 名单内每人概率相同 = 1/N（N 为抽签池人数）；权重 2 = 该人概率翻倍。 */
double       SubjectWeight(const std::wstring &subject, int sid);
double       StudentProb(const std::wstring &subject, int sid);   /* 0..1 */
double       SubjectTotalWeight(const std::wstring &subject);
/* 函数登记抽中者，正权重候选抽完后重开一轮。未传集合时按科目管理当天的记录。 */
int          DrawStudent(const std::wstring &subject, std::set<int> *drawn = NULL);
void         Data_ResetDraws();
void         Data_RefreshDrawDate(int localDateKey);
void         Data_BumpWrong(const std::wstring &subject, int sid); /* 答错加权，并放回本科目当前轮 */

/* ---------------- 抽奖模式独立加权 / 抽签 ---------------- */
double       LotteryWeight(int sid);                /* 默认 1.0 */
double       LotteryTotalWeight();
double       LotteryProb(int sid);                  /* 0..1 */
int          DrawLotteryStudent(std::set<int> *drawn = NULL); /* 独立轮次与独立权重 */
void         Data_ResetLotteryDraws();              /* 仅重置抽奖模式已抽记录 */
/* 连抽 N 人：同一批内绝不重复，跨轮时自动衔接公平袋 */
std::vector<int> DrawStudentsBatch(const std::wstring &subject, int count, bool lottery = false);
std::wstring StudentName(int sid);                  /* 没登记返回空串 */
std::wstring StudentLabel(int sid);                 /* "36 张三" 或 "36" */

/* ---------------- 课表 ---------------- */

int          Data_LocalDateKey(const SYSTEMTIME &localTime);
void         Data_SetSpecialDay(int weekday);
std::wstring SubjectByClock(int *periodOut);        /* 按本机时间匹配 */
std::wstring CurrentSubject(int *periodOut);        /* 无科目时返回“通用”，仍传出匹配的节次 */
std::wstring SlotTimeText(int period);              /* "08:00-08:45" */
std::wstring PeriodLabel(int period);                /* 0=早读，其余 第N节 */
bool         IsSundayAfternoon();                   /* 特殊模式自动触发：周日下午 */

/* ---------------- 内嵌数据（固化版 / 固定版） ---------------- */
bool Embed_ReadInline(std::vector<char> &out);      /* 读自身尾部数据块（自动解码） */
bool Embed_ExportWithData(const std::wstring &outPath, std::wstring &err, bool lockSuper = false);

/* ---------------- 开机自动启动 ---------------- */
bool Data_AutoStartSet(bool on);   /* true=写入注册表 Run 项；false=移除 */
bool Data_AutoStartIsOn();         /* 当前是否已设为开机启动 */

/* ---------------- 小工具 ---------------- */
std::wstring Utf8ToW(const std::string &s);
std::string  WToUtf8(const std::wstring &s);
std::wstring TrimW(const std::wstring &s);
std::vector<std::wstring> SplitW(const std::wstring &s, const wchar_t *seps);
std::wstring IntToW(int v);
std::wstring DoubleToW(double v, int decimals);
std::wstring ClockText(int hour, int minute, int second = -1);
std::wstring WeightText(double value);  /* 与权重输入、持久化一致的可往返显示 */
std::wstring ExeDir();
std::wstring JoinPath(const std::wstring &dir, const std::wstring &name);
bool         FileExists(const std::wstring &p);
bool         Data_ReadTextFile(const std::wstring &path, std::wstring &out);  /* 自动识别 UTF-8 / GBK */
bool         IsSubjectKnown(const std::wstring &s);

/* ---------------- 使用偏好：按科目收起 ---------------- */
bool         SubjectIsHidden(const std::wstring &s);   /* 该科目是否设为自动收起 */
void         SubjectSetHidden(const std::wstring &s, bool hidden, bool save = true);
std::wstring HiddenSubjectsBody();                     /* [prefs] 段正文（管理界面用） */
bool         HiddenSubjectsApply(const std::wstring &body); /* 应用 [prefs] 段正文 */

#endif /* CHOUXUEHAO_DATA_H */
