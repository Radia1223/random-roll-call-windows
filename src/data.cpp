/* =====================================================================
   data.cpp —— 数据模型 / 文本持久化 / 加权抽签 / 课表匹配 / 固化导出
   ===================================================================== */

#include "data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <utility>
#include <ctime>
#include <random>

/* =====================================================================
   1) 学号表 —— 仅作存档
   注意：抽签基数完全以数据文件的 [students] 节为准，程序不再内置任何
         默认名单。这张旧表只是历史存档（保留原始算法的痕迹），不参与
         任何概率计算。
   ===================================================================== */
static const int kLegacyTableN = 116;
static const int kLegacyTableS[116] = {
    2,36,29,21,1,15,7,20,29,22,3,7,4,40,5,21,27,20,27,20,21,7,35,8,20,
    21,36,15,24,35,24,17,29,21,27,9,10,7,40,36,11,17,38,33,24,27,36,2,
    12,23,21,7,36,38,35,27,40,21,36,6,24,13,14,21,7,15,35,16,36,27,7,36,
    17,29,33,18,19,20,24,27,23,28,29,30,31,36,44,39,40,45,36,37,36,38,46,
    43,49,48,32,35,36,40,33,34,40,36,27,40,41,42,47,25,26,50,
    51,52
};

AppData      g_data;
std::wstring g_dataPath;
bool         g_dataFromFile = false;
bool         g_dataDirty    = false;
bool         g_adminOpen    = false;

static const char kMagic[8] = { 'C','X','H','D','A','T','A','1' };

/* 高质量随机源：每次抽取用高分辨率熵重新播种，避免 time(0) 的秒级精度
   导致「同一秒抽签 -> 同种子 -> 同结果 -> 看起来按固定顺序」的问题。 */
static std::mt19937 g_rng;
/* 每次调用自增的 nonce：即便同一毫秒连抽，也能保证种子各不相同 */
static uint64_t g_drawNonce = 0;

/* 前置声明：这两个在后面才定义，但 Data_UpdateSection 要用到 */
static bool        ParseUtf8(const std::string &body);
static std::string ToUtf8Text(const std::string &raw);

/* =====================================================================
   2) 小工具
   ===================================================================== */
std::wstring Utf8ToW(const std::string &s)
{
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0);
    if (n <= 0) return L"";
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string WToUtf8(const std::wstring &s)
{
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), NULL, 0, NULL, NULL);
    if (n <= 0) return "";
    std::string a(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &a[0], n, NULL, NULL);
    return a;
}

std::wstring TrimW(const std::wstring &s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    while (b > a && (s[b-1] == L' ' || s[b-1] == L'\t' || s[b-1] == L'\r' || s[b-1] == L'\n')) --b;
    return s.substr(a, b - a);
}

std::vector<std::wstring> SplitW(const std::wstring &s, const wchar_t *seps)
{
    std::vector<std::wstring> out;
    std::wstring cur;
    for (size_t i = 0; i < s.size(); ++i) {
        bool isSep = false;
        for (const wchar_t *p = seps; *p; ++p) if (s[i] == *p) { isSep = true; break; }
        if (isSep) {
            if (!cur.empty()) { out.push_back(cur); cur.clear(); }
        } else {
            cur += s[i];
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::wstring IntToW(int v)
{
    wchar_t buf[32];
    _snwprintf(buf, 31, L"%d", v);
    buf[31] = 0;
    return buf;
}

std::wstring DoubleToW(double v, int decimals)
{
    wchar_t buf[64];
    if (decimals <= 0) _snwprintf(buf, 63, L"%.0f", v);
    else if (decimals == 1) _snwprintf(buf, 63, L"%.1f", v);
    else _snwprintf(buf, 63, L"%.2f", v);
    buf[63] = 0;
    return buf;
}

std::wstring ExeDir()
{
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2 - 1);
    buf[n] = 0;
    std::wstring p = buf;
    size_t pos = p.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L".";
    return p.substr(0, pos);
}

std::wstring JoinPath(const std::wstring &dir, const std::wstring &name)
{
    if (dir.empty()) return name;
    wchar_t last = dir[dir.size()-1];
    if (last == L'\\' || last == L'/') return dir + name;
    return dir + L"\\" + name;
}

bool FileExists(const std::wstring &p)
{
    DWORD a = GetFileAttributesW(p.c_str());
    return (a != INVALID_FILE_ATTRIBUTES) && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int ParseHHMM(const std::wstring &t, bool *ok)
{
    int h = 0, m = 0;
    if (swscanf(t.c_str(), L"%d:%d", &h, &m) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60) {
        if (ok) *ok = true;
        return h * 60 + m;
    }
    if (ok) *ok = false;
    return 0;
}

static std::wstring FmtHHMM(int min)
{
    if (min < 0) min = 0;
    wchar_t b[16];
    _snwprintf(b, 15, L"%02d:%02d", min / 60, min % 60);
    b[15] = 0;
    return b;
}

/* =====================================================================
   3) 查询 / 抽签
   ===================================================================== */
/* 旧表只用来核对号段，不参与抽签；OccurCount 保留给内部排查用 */
static int __attribute__((unused)) OccurCountLegacy(int sid)
{
    int c = 0;
    for (int i = 0; i < kLegacyTableN; ++i) if (kLegacyTableS[i] == sid) ++c;
    return c;
}

bool IsSubjectKnown(const std::wstring &s)
{
    for (size_t i = 0; i < g_data.subjects.size(); ++i)
        if (g_data.subjects[i] == s) return true;
    return false;
}

double SubjectWeight(const std::wstring &subject, int sid)
{
    std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.find(subject);
    if (it == g_data.weights.end()) return 1.0;
    std::map<int, double>::iterator jt = it->second.find(sid);
    if (jt == it->second.end()) return 1.0;      /* 没设过 = 1.0 */
    double w = jt->second;
    return (w < 0) ? 0.0 : w;
}

/* ---- 抽签池：花名册里有名字的才参与抽签/显示/占权重 ---- */
std::vector<int> Data_DrawPool()
{
    if (!g_data.roster.empty()) {
        std::vector<int> p;
        for (std::map<int, std::wstring>::const_iterator it = g_data.roster.begin();
             it != g_data.roster.end(); ++it)
            if (!it->second.empty()) p.push_back(it->first);   /* map 键已升序 */
        if (!p.empty()) return p;
        /* 花名册非空但一个名字都没有 -> 退回名单本身，别把程序弄哑 */
    }
    return g_data.students;
}

/* ---- 抽签基数：抽签池里每人基点 1.0，权重在此基础上相乘 ---- */
double SubjectTotalWeight(const std::wstring &subject)
{
    std::vector<int> pool = Data_DrawPool();
    double t = 0;
    for (size_t i = 0; i < pool.size(); ++i)
        t += SubjectWeight(subject, pool[i]);
    return t;
}

double StudentProb(const std::wstring &subject, int sid)
{
    double total = SubjectTotalWeight(subject);
    if (total <= 0) return 0.0;
    return SubjectWeight(subject, sid) / total;
}

/* ---------------- 公平袋（按科目各一袋） ----------------
   袋里装着「该科目本轮还没被抽到的学号」。每次抽取：
     1) 袋空 -> 重装：只装「该科目权重 > 0」的人（权重 0 = 不抽他，不进袋）；
     2) 在袋内按当前科目权重（本课已抽记 0）加权选出一人；
     3) 选中者从袋里拿走 —— 该科目全班轮空一圈之前绝无重复，
        「老抽到同几个人」从机制上不再可能。
   权重语义：决定「本轮里谁先被抽到」（答错加权 = 更快轮到他），
   不再改变每人每轮恰好 1 次的频率。各科目袋子互不影响。 */
static std::map<std::wstring, std::vector<int> > g_bags;

int DrawStudent(const std::wstring &subject, const std::set<int> *excl)
{
    std::vector<int> pool = Data_DrawPool();
    size_t n = pool.size();
    if (n == 0) return 0;

    /* 高质量随机：每次抽取都用高分辨率熵重新播种，保证相互独立 */
    {
        uint32_t s = (uint32_t)time(0)
                   ^ (uint32_t)GetTickCount()
                   ^ (uint32_t)((uint64_t)clock() * 2654435761u)
                   ^ (uint32_t)(++g_drawNonce * 40503u)
                   ^ (uint32_t)(n * 2246822519u);
        g_rng.seed(s);
        g_rng.discard(64);            /* 预热，跳出 MT 初始弱状态 */
    }

    std::vector<int> &bag = g_bags[subject];

    /* 重装一次后再试；两轮都无可选才走兜底 */
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt == 1 || bag.empty()) {
            bag.clear();
            for (size_t i = 0; i < n; ++i)
                if (SubjectWeight(subject, pool[i]) > 0.0)
                    bag.push_back(pool[i]);
        }

        double total = 0;
        std::vector<double> cum(bag.size(), 0.0);
        for (size_t i = 0; i < bag.size(); ++i) {
            double w = SubjectWeight(subject, bag[i]);
            if (excl && excl->count(bag[i])) w = 0.0;   /* 本课已抽过 -> 排除 */
            total += w;
            cum[i] = total;
        }
        if (total > 0.0) {
            double r = (double)g_rng() / ((double)g_rng.max() + 1.0) * total;
            for (size_t i = 0; i < bag.size(); ++i) {
                if (r < cum[i]) {
                    int sid = bag[i];
                    bag.erase(bag.begin() + (long)i);   /* 拿走，本轮绝不再中 */
                    return sid;
                }
            }
            int sid = bag.back();             /* 浮点边界兜底：取最后一个候选 */
            bag.pop_back();
            return sid;
        }
        /* 袋内无可选（全是排除/权重 0）-> 强制重装一次再试 */
    }

    /* 兜底：当前科目全员权重 0 或全员被排除 —— 沿用旧语义：
       忽略权重与排除均匀随机，保证永远出结果、不卡死 */
    return pool[(size_t)(g_rng() % (int)n)];
}

/* 因「该生回答错误」而加权：每次 +1.0，封顶 8.0（避免过高） */
void Data_BumpWrong(const std::wstring &subject, int sid)
{
    if (sid <= 0) return;
    double w = SubjectWeight(subject, sid);   /* 基准 1.0 */
    w += 1.0;
    if (w > 8.0) w = 8.0;
    g_data.weights[subject][sid] = w;
    Data_Save();
}

std::wstring StudentName(int sid)
{
    std::map<int, std::wstring>::iterator it = g_data.roster.find(sid);
    if (it == g_data.roster.end()) return L"";
    return it->second;
}

std::wstring StudentLabel(int sid)
{
    std::wstring n = StudentName(sid);
    if (n.empty()) return IntToW(sid);
    return IntToW(sid) + L" " + n;
}

/* =====================================================================
   4) 课表 / 时间
   ===================================================================== */
std::wstring SlotTimeText(int period)
{
    for (size_t i = 0; i < g_data.slots.size(); ++i)
        if (g_data.slots[i].period == period)
            return FmtHHMM(g_data.slots[i].startMin) + L"-" + FmtHHMM(g_data.slots[i].endMin);
    return L"";
}

/* 节次中文标签：0=早读、10=晚自习（用户实际课表），其余 第N节 */
std::wstring PeriodLabel(int period)
{
    if (period == 0)  return L"早读";
    if (period == 10) return L"晚自习";
    return L"第" + IntToW(period) + L"节";
}

std::wstring SubjectByClock(int *periodOut)
{
    if (periodOut) *periodOut = -1;            /* -1 = 当前无对应节次 */
    SYSTEMTIME st;
    GetLocalTime(&st);
    int realWd = (int)st.wDayOfWeek;
    if (realWd == 0) realWd = 7;                       /* 周日 -> 7 */
    /* 特殊模式：沿用手动选定的那一天课表（应对调休 / 单双周轮换） */
    int wd = (g_data.specialDay > 0) ? g_data.specialDay : realWd;
    int nowMin = st.wHour * 60 + st.wMinute;

    std::map<int, std::map<int, std::wstring> >::iterator dt = g_data.timetable.find(wd);
    for (size_t i = 0; i < g_data.slots.size(); ++i) {
        const TimeSlot &t = g_data.slots[i];
        if (nowMin < t.startMin || nowMin >= t.endMin) continue;
        if (periodOut) *periodOut = t.period;
        if (dt == g_data.timetable.end()) return L"";
        std::map<int, std::wstring>::iterator jt = dt->second.find(t.period);
        if (jt == dt->second.end()) return L"";
        return jt->second;                     /* 可能是空串（排了课但没填科目） */
    }
    return L"";
}

bool IsSundayAfternoon()
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    int wd = (int)st.wDayOfWeek;
    if (wd == 0) wd = 7;
    return (wd == 7 && st.wHour >= 12);
}

std::wstring CurrentSubject(int *periodOut)
{
    if (periodOut) *periodOut = -1;            /* -1 = 当前无对应节次 */
    if (!g_data.lockedSubject.empty()) {
        /* 手动锁定时也给个节次信息（仅用于显示） */
        SubjectByClock(periodOut);
        return g_data.lockedSubject;
    }
    int p = 0;
    std::wstring s = SubjectByClock(&p);
    if (!s.empty()) {
        g_data.lastSubject = s;
        if (periodOut) *periodOut = p;
        return s;
    }
    return L"通用";                            /* 无课时走「通用」权重集 */
}

/* =====================================================================
   5) 预置示例数据
   ===================================================================== */
void Data_SeedDefaults(AppData &d)
{
    d.superUser = L"admin";
    d.superPass = L"admin888";

    /* 抽签基数：不预置任何名单，完全以数据文件里的 [students] 为准
       （名单为空时点球会提示「名单为空」，由用户自行导入） */
    d.students.clear();

    static const wchar_t *kSubs[] = { L"语文", L"数学", L"英语", L"物理", L"化学",
                                      L"生物", L"政治", L"历史", L"地理", L"自习", L"通用" };
    d.subjects.clear();
    for (int i = 0; i < 11; ++i) d.subjects.push_back(kSubs[i]);

    static const wchar_t *kAcc[]  = { L"yuwen", L"shuxue", L"yingyu", L"wuli", L"huaxue",
                                      L"shengwu", L"zhengzhi", L"lishi", L"dili" };
    d.teachers.clear();
    for (int i = 0; i < 9; ++i) {
        Teacher t;
        t.user = kAcc[i];
        t.pass = L"123456";
        t.name = std::wstring(kSubs[i]) + L"老师";
        t.subjects.push_back(kSubs[i]);
        d.teachers.push_back(t);
    }

    d.slots.clear();
    static const int kStart[] = { 480, 535, 600, 655, 840, 895, 950, 1005 }; /* 8:00 8:55 10:00 10:55 14:00 14:55 15:50 16:45 */
    static const int kLen[]   = {  45,  45,  45,  45,  45,  45,  45,  45 };
    /* period 0 = 早读：额外新增在最前面、空出待填，紧贴第 1 节之前 */
    {
        TimeSlot zs;
        zs.period   = 0;
        zs.endMin   = kStart[0];              /* 08:00 */
        zs.startMin = kStart[0] - 30;         /* 07:30 */
        if (zs.startMin < 0) zs.startMin = 0;
        if (zs.endMin > zs.startMin) d.slots.push_back(zs);
    }
    for (int i = 0; i < 8; ++i) {
        TimeSlot t;
        t.period   = i + 1;                /* 正课 1..8 */
        t.startMin = kStart[i];
        t.endMin   = kStart[i] + kLen[i];
        d.slots.push_back(t);
    }

    /* 示例课表：周一~周五，每天 8 节正课（period 1..8；period 0 早读空着待填） */
    static const wchar_t *kTT[5][8] = {
        { L"语文", L"数学", L"英语", L"物理", L"化学", L"生物", L"政治", L"历史" },
        { L"数学", L"语文", L"英语", L"化学", L"物理", L"地理", L"历史", L"政治" },
        { L"英语", L"语文", L"数学", L"物理", L"生物", L"化学", L"地理", L"政治" },
        { L"语文", L"数学", L"英语", L"化学", L"物理", L"生物", L"历史", L"地理" },
        { L"数学", L"语文", L"英语", L"物理", L"化学", L"生物", L"政治", L"地理" }
    };
    d.timetable.clear();
    for (int wd = 1; wd <= 5; ++wd)
        for (int p = 1; p <= 8; ++p)
            d.timetable[wd][p] = kTT[wd-1][p-1];

    d.weights.clear();
    d.roster.clear();
    d.lockedSubject.clear();
    d.lastSubject = L"通用";
}

void Data_Normalize()
{
    /* 学号池：为空就保持为空（不擅自补默认名单）；仅去重 + 升序 */
    {
        std::vector<int> u;
        for (size_t i = 0; i < g_data.students.size(); ++i) {
            if (g_data.students[i] <= 0) continue;
            bool dup = false;
            for (size_t j = 0; j < u.size(); ++j) if (u[j] == g_data.students[i]) dup = true;
            if (!dup) u.push_back(g_data.students[i]);
        }
        for (size_t i = 0; i + 1 < u.size(); ++i)
            for (size_t j = 0; j + 1 < u.size() - i; ++j)
                if (u[j] > u[j+1]) { int t = u[j]; u[j] = u[j+1]; u[j+1] = t; }
        g_data.students.swap(u);
    }

    /* 保证「通用」永远存在 */
    bool hasCommon = false;
    for (size_t i = 0; i < g_data.subjects.size(); ++i)
        if (g_data.subjects[i] == L"通用") hasCommon = true;
    if (!hasCommon) g_data.subjects.push_back(L"通用");

    /* 科目去重（保序） */
    std::vector<std::wstring> uniq;
    for (size_t i = 0; i < g_data.subjects.size(); ++i) {
        bool dup = false;
        for (size_t j = 0; j < uniq.size(); ++j) if (uniq[j] == g_data.subjects[i]) dup = true;
        if (!dup && !g_data.subjects[i].empty()) uniq.push_back(g_data.subjects[i]);
    }
    g_data.subjects.swap(uniq);

    /* 课表里出现过的科目也纳入科目表 */
    for (std::map<int, std::map<int, std::wstring> >::iterator it = g_data.timetable.begin();
         it != g_data.timetable.end(); ++it) {
        for (std::map<int, std::wstring>::iterator jt = it->second.begin();
             jt != it->second.end(); ++jt) {
            const std::wstring &s = jt->second;
            if (s.empty()) continue;
            bool found = false;
            for (size_t k = 0; k < g_data.subjects.size(); ++k) if (g_data.subjects[k] == s) found = true;
            if (!found) g_data.subjects.push_back(s);
        }
    }

    /* 老师账号里分配到的科目也纳入科目表：
       这样在「老师账号」页给老师加了某科，科目块 / 选择科目菜单会同步出现该科。 */
    for (size_t i = 0; i < g_data.teachers.size(); ++i) {
        const std::vector<std::wstring> &ts = g_data.teachers[i].subjects;
        for (size_t j = 0; j < ts.size(); ++j) {
            const std::wstring &s = ts[j];
            if (s.empty() || s == L"-") continue;
            bool found = false;
            for (size_t k = 0; k < g_data.subjects.size(); ++k) if (g_data.subjects[k] == s) found = true;
            if (!found) g_data.subjects.push_back(s);
        }
    }

    /* 清掉权重里非 1.0 之外无意义的项：保留，但去掉空科目 */
    std::map<std::wstring, std::map<int, double> > clean;
    for (std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.begin();
         it != g_data.weights.end(); ++it) {
        if (it->first.empty() || it->second.empty()) continue;
        clean[it->first] = it->second;
    }
    g_data.weights.swap(clean);

    if (g_data.superUser.empty()) g_data.superUser = L"admin";
    if (g_data.superPass.empty()) g_data.superPass = L"admin888";
}

/* =====================================================================
   6) 文本格式：序列化 / 解析
   ===================================================================== */
static std::wstring SerializeText()
{
    std::wstring out;
    out += L"# 抽学号浮窗 数据文件\n";
    out += L"# 可以直接用记事本修改，改完在程序里点「重新加载」。\n";
    out += L"# 字段之间用空格或 Tab 分隔；行首 # 是注释；写 \"-\" 表示留空。\n";
    out += L"# 注意：科目名/老师姓名里不要带空格。\n\n";

    out += L"[super]\n";
    out += g_data.superUser + L" " + g_data.superPass + L"\n\n";

    out += L"[students]\n";
    out += L"# 参与抽签的学号，每人基点 1.0；权重是在这个基点上乘倍数\n";
    {
        std::wstring line;
        for (size_t i = 0; i < g_data.students.size(); ++i) {
            if (i) line += L" ";
            line += IntToW(g_data.students[i]);
        }
        out += line + L"\n\n";
    }

    out += L"[subjects]\n";
    for (size_t i = 0; i < g_data.subjects.size(); ++i) out += g_data.subjects[i] + L"\n";
    out += L"\n";

    out += L"[teachers]\n";
    out += L"# 账号 密码 姓名 科目(多个用逗号分隔)\n";
    for (size_t i = 0; i < g_data.teachers.size(); ++i) {
        const Teacher &t = g_data.teachers[i];
        std::wstring subs;
        for (size_t j = 0; j < t.subjects.size(); ++j) {
            if (j) subs += L",";
            subs += t.subjects[j];
        }
        if (subs.empty()) subs = L"-";
        out += t.user + L" " + t.pass + L" " + (t.name.empty() ? L"-" : t.name) + L" " + subs + L"\n";
    }
    out += L"\n";

    out += L"[slots]\n";
    out += L"# 节次 开始 结束（时间在当前电脑上自动生效）\n";
    for (size_t i = 0; i < g_data.slots.size(); ++i) {
        out += IntToW(g_data.slots[i].period) + L" " +
               FmtHHMM(g_data.slots[i].startMin) + L" " +
               FmtHHMM(g_data.slots[i].endMin) + L"\n";
    }
    out += L"\n";

    out += L"[timetable]\n";
    out += L"# 星期(1=周一 .. 7=周日) 后面按节次顺序列出科目，没课写 -\n";
    for (int wd = 1; wd <= 7; ++wd) {
        std::map<int, std::map<int, std::wstring> >::iterator it = g_data.timetable.find(wd);
        if (it == g_data.timetable.end()) continue;
        std::wstring line = IntToW(wd);
        for (size_t i = 0; i < g_data.slots.size(); ++i) {
            int p = g_data.slots[i].period;
            std::map<int, std::wstring>::iterator jt = it->second.find(p);
            std::wstring s = (jt == it->second.end()) ? L"" : jt->second;
            line += L" " + (s.empty() ? std::wstring(L"-") : s);
        }
        out += line + L"\n";
    }
    out += L"\n";

    out += L"[weights]\n";
    out += L"# 科目 学号 权重（1=正常，2=两倍概率，0=不抽）\n";
    for (std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.begin();
         it != g_data.weights.end(); ++it) {
        for (std::map<int, double>::iterator jt = it->second.begin(); jt != it->second.end(); ++jt) {
            out += it->first + L" " + IntToW(jt->first) + L" " + DoubleToW(jt->second, 2) + L"\n";
        }
    }
    out += L"\n";

    out += L"[roster]\n";
    out += L"# 学号 姓名（没登记的只显示学号）\n";
    for (std::map<int, std::wstring>::iterator it = g_data.roster.begin();
         it != g_data.roster.end(); ++it) {
        out += IntToW(it->first) + L" " + it->second + L"\n";
    }
    out += L"\n";

    out += L"[state]\n";
    out += L"locked " + (g_data.lockedSubject.empty() ? std::wstring(L"-") : g_data.lockedSubject) + L"\n";
    out += L"last "   + (g_data.lastSubject.empty()     ? std::wstring(L"-") : g_data.lastSubject)     + L"\n";
    out += L"special " + IntToW(g_data.specialDay) + L"\n";
    out += L"hide_ms " + IntToW(g_data.hideMs) + L"\n";      /* -1 = 未设置 */
    out += L"admin_zoom " + IntToW(g_data.adminZoom) + L"\n";/* 0 = 未设置 */
    out += L"\n";

    out += L"[prefs]\n";
    out += L"# 使用偏好：列出需要自动收起为边缘 > 把手的科目（每行一个）；\n";
    out += L"# 不在此列的科目正常显示完整浮窗。空段 = 全部科目都显示。\n";
    for (std::set<std::wstring>::iterator it = g_data.hiddenSubjects.begin();
         it != g_data.hiddenSubjects.end(); ++it) {
        out += *it + L"\n";
    }

    return out;
}

static std::string SerializeUtf8()
{
    return WToUtf8(SerializeText());
}

static std::vector<std::wstring> TextLines(const std::wstring &t)
{
    std::vector<std::wstring> L;
    std::wstring cur;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == L'\n') { L.push_back(cur); cur.clear(); }
        else if (t[i] != L'\r') cur += t[i];
    }
    L.push_back(cur);
    return L;
}

std::wstring Data_SectionBody(const std::wstring &section)
{
    std::vector<std::wstring> L = TextLines(SerializeText());
    std::wstring want = L"[" + section + L"]";
    std::wstring out;
    bool in = false;
    for (size_t i = 0; i < L.size(); ++i) {
        std::wstring line = TrimW(L[i]);
        if (!line.empty() && line[0] == L'[') { in = (line == want); continue; }
        if (!in) continue;
        if (line.empty() || line[0] == L'#') continue;
        if (!out.empty()) out += L"\r\n";
        out += line;
    }
    return out;
}

bool Data_UpdateSection(const std::wstring &section, const std::wstring &body)
{
    std::vector<std::wstring> L = TextLines(SerializeText());
    std::wstring want = L"[" + section + L"]";
    std::vector<std::wstring> BL = TextLines(body);

    std::wstring res;
    bool in = false, done = false;
    for (size_t i = 0; i < L.size(); ++i) {
        std::wstring line = TrimW(L[i]);
        bool isHeader = (!line.empty() && line[0] == L'[');
        if (isHeader) {
            if (in && !done) {
                for (size_t k = 0; k < BL.size(); ++k)
                    if (!TrimW(BL[k]).empty()) res += BL[k] + L"\r\n";
                done = true;
            }
            in = (line == want);
            res += L[i] + L"\r\n";
            continue;
        }
        if (in) continue;                     /* 丢掉原节内容 */
        res += L[i] + L"\r\n";
    }
    if (in && !done) {
        for (size_t k = 0; k < BL.size(); ++k)
            if (!TrimW(BL[k]).empty()) res += BL[k] + L"\r\n";
    }

    return ParseUtf8(ToUtf8Text(WToUtf8(res)));
}

static bool ParseUtf8(const std::string &body)
{
    AppData d;
    d.superUser = L"admin";
    d.superPass = L"admin888";

    std::wstring all = Utf8ToW(body);
    std::vector<std::wstring> lines;
    {
        std::wstring cur;
        for (size_t i = 0; i < all.size(); ++i) {
            if (all[i] == L'\n') { lines.push_back(cur); cur.clear(); }
            else if (all[i] != L'\r') cur += all[i];
        }
        if (!cur.empty()) lines.push_back(cur);
    }

    std::wstring section;
    /* 课表原始行（星期 + 各节次内容），等 slots 解析排序后再落地 */
    std::vector<std::pair<int, std::vector<std::wstring> > > ttRaw;
    for (size_t li = 0; li < lines.size(); ++li) {
        std::wstring line = TrimW(lines[li]);
        if (line.empty() || line[0] == L'#') continue;
        if (line[0] == L'[') {
            size_t e = line.find(L']');
            section = TrimW(line.substr(1, (e == std::wstring::npos ? line.size() : e) - 1));
            continue;
        }
        std::vector<std::wstring> tok = SplitW(line, L" \t");
        if (tok.empty()) continue;

        if (section == L"super") {
            if (tok.size() >= 1) d.superUser = tok[0];
            if (tok.size() >= 2) d.superPass = tok[1];
        } else if (section == L"students") {
            for (size_t k = 0; k < tok.size(); ++k) {
                int sid = _wtoi(tok[k].c_str());
                if (sid > 0) d.students.push_back(sid);
            }
        } else if (section == L"subjects") {
            d.subjects.push_back(tok[0]);
        } else if (section == L"teachers") {
            Teacher t;
            if (tok.size() >= 1) t.user = tok[0];
            if (tok.size() >= 2) t.pass = tok[1];
            if (tok.size() >= 3 && tok[2] != L"-") t.name = tok[2];
            if (tok.size() >= 4) {
                std::vector<std::wstring> ss = SplitW(tok[3], L",");
                for (size_t k = 0; k < ss.size(); ++k) if (ss[k] != L"-") t.subjects.push_back(ss[k]);
            }
            if (!t.user.empty()) d.teachers.push_back(t);
        } else if (section == L"slots") {
            if (tok.size() >= 3) {
                TimeSlot t;
                bool ok1 = false, ok2 = false;
                t.period   = _wtoi(tok[0].c_str());
                t.startMin = ParseHHMM(tok[1], &ok1);
                t.endMin   = ParseHHMM(tok[2], &ok2);
                if (t.period >= 0 && ok1 && ok2 && t.endMin > t.startMin) d.slots.push_back(t);
            }
        } else if (section == L"timetable") {
            int wd = _wtoi(tok[0].c_str());
            if (wd >= 1 && wd <= 7) {
                /* 先原样收下：第 k 个 token 对应「第 k 个节次」，
                   但节次表可能还没解析完 / 未排序，所以等循环结束再落地。 */
                std::vector<std::wstring> cells;
                for (size_t k = 1; k < tok.size(); ++k) cells.push_back(tok[k]);
                ttRaw.push_back(std::make_pair(wd, cells));
            }
        } else if (section == L"weights") {
            if (tok.size() >= 3) {
                int sid = _wtoi(tok[1].c_str());
                double w = _wtof(tok[2].c_str());
                if (sid > 0 && w >= 0) d.weights[tok[0]][sid] = w;
            }
        } else if (section == L"roster") {
            /* 姓名里不会出现分隔符，所以逗号也当分隔符（方便直接粘 CSV / Excel） */
            std::vector<std::wstring> rk = SplitW(line, L" \t,");
            if (rk.size() >= 2) {
                int sid = _wtoi(rk[0].c_str());
                if (sid > 0) d.roster[sid] = rk[1];
            }
        } else if (section == L"state") {
            if (tok[0] == L"locked" && tok.size() >= 2) d.lockedSubject = (tok[1] == L"-") ? L"" : tok[1];
            if (tok[0] == L"last"   && tok.size() >= 2) d.lastSubject   = (tok[1] == L"-") ? L"" : tok[1];
            if (tok[0] == L"special" && tok.size() >= 2) {
                int sd = _wtoi(tok[1].c_str());
                d.specialDay = (sd >= 1 && sd <= 7) ? sd : 0;
            }
            if (tok[0] == L"hide_ms" && tok.size() >= 2) {
                int v = _wtoi(tok[1].c_str());
                d.hideMs = (v >= 0 && v <= 604800000) ? v : -1;   /* 上限 7 天，与输入框一致 */
            }
            if (tok[0] == L"admin_zoom" && tok.size() >= 2) {
                int v = _wtoi(tok[1].c_str());
                d.adminZoom = (v >= 70 && v <= 200) ? v : 0;
            }
        } else if (section == L"prefs") {
            /* 每行一个科目名：该科目自动收起为边缘把手 */
            if (!tok[0].empty() && tok[0][0] != L'#') {
                std::wstring subj = tok[0];
                if (!subj.empty()) d.hiddenSubjects.insert(subj);
            }
        }
    }

    if (d.subjects.empty() && d.slots.empty() && d.teachers.empty()) return false;  /* 明显不是有效文件 */

    /* 节次按 period 排序 */
    for (size_t i = 0; i + 1 < d.slots.size(); ++i)
        for (size_t j = 0; j + 1 < d.slots.size() - i; ++j)
            if (d.slots[j].period > d.slots[j+1].period) {
                TimeSlot t = d.slots[j]; d.slots[j] = d.slots[j+1]; d.slots[j+1] = t;
            }

    /* 课表落地：第 k 个 token -> 排序后第 k 个节次的 period。
       这样即使节次表不是连续的 1..8，课表也不会错位。 */
    for (size_t i = 0; i < ttRaw.size(); ++i) {
        int wd = ttRaw[i].first;
        const std::vector<std::wstring> &cells = ttRaw[i].second;
        for (size_t k = 0; k < cells.size(); ++k) {
            if (cells[k].empty() || cells[k] == L"-") continue;
            int period = (k < d.slots.size()) ? d.slots[k].period : (int)k;
            if (period >= 0) d.timetable[wd][period] = cells[k];
        }
    }

    g_data = d;
    /* 数据整体更替（文件加载/管理界面改节）：各科目公平袋作废重装，
       防止袋里留着已删除/已改权重的学号。放在这里而不是 Normalize，
       是因为 Data_Save 每次也调 Normalize，不该把轮次清零。 */
    g_bags.clear();
    Data_Normalize();
    return true;
}

/* =====================================================================
   7) 文件读写
   ===================================================================== */
static bool ReadWholeFile(const std::wstring &path, std::string &out)
{
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz)) { CloseHandle(h); return false; }
    out.resize((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < out.size()) {
        DWORD rd = 0;
        DWORD want = (DWORD)((out.size() - got) > 0x10000000 ? 0x10000000 : (out.size() - got));
        if (!ReadFile(h, &out[got], want, &rd, NULL) || rd == 0) break;
        got += rd;
    }
    out.resize(got);
    CloseHandle(h);
    return true;
}

/* 从原始字节还原成 UTF-8 文本：处理 BOM，UTF-8 不合法时按 GBK 兜底 */
static std::string ToUtf8Text(const std::string &raw)
{
    if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF
        && (unsigned char)raw[1] == 0xBB && (unsigned char)raw[2] == 0xBF)
        return raw.substr(3);

    if (!raw.empty()) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.c_str(), (int)raw.size(), NULL, 0);
        if (n > 0) return raw;                        /* 合法 UTF-8 */
        n = MultiByteToWideChar(936, 0, raw.c_str(), (int)raw.size(), NULL, 0);
        if (n > 0) {
            std::wstring w(n, L'\0');
            MultiByteToWideChar(936, 0, raw.c_str(), (int)raw.size(), &w[0], n);
            return WToUtf8(w);                        /* GBK -> UTF-8 */
        }
    }
    return raw;
}

bool Data_ReadTextFile(const std::wstring &path, std::wstring &out)
{
    out.clear();
    std::string raw;
    if (!ReadWholeFile(path, raw)) return false;
    out = Utf8ToW(ToUtf8Text(raw));
    return true;
}

/* 一次性迁移（插入式）：在最前面「额外新增」一个 period 0（早读），
   时间紧贴现有最早一节之前；原有第 1..N 节连同它们的课**完全不动**，
   早读格空着等用户在课表页自己填。判定：slots 里还没有 period 0 时才迁移。 */
static void MigrateInsertPeriod0()
{
    if (g_data.slots.empty()) return;
    bool has0 = false;
    int minStart = -1;
    for (size_t i = 0; i < g_data.slots.size(); ++i) {
        if (g_data.slots[i].period == 0) { has0 = true; break; }
        if (minStart < 0 || g_data.slots[i].startMin < minStart)
            minStart = g_data.slots[i].startMin;
    }
    if (has0 || minStart < 0) return;         /* 已有早读，或数据异常 */

    TimeSlot zs;
    zs.period   = 0;                           /* 早读 */
    zs.endMin   = minStart;                    /* 紧贴第 1 节开始之前 */
    zs.startMin = minStart - 30;
    if (zs.startMin < 0) zs.startMin = 0;
    if (zs.endMin <= zs.startMin) return;
    g_data.slots.push_back(zs);

    /* 按 period 重排，保证早读（0）排在最前 */
    for (size_t i = 0; i + 1 < g_data.slots.size(); ++i)
        for (size_t j = 0; j + 1 < g_data.slots.size() - i; ++j)
            if (g_data.slots[j].period > g_data.slots[j+1].period) {
                TimeSlot t = g_data.slots[j]; g_data.slots[j] = g_data.slots[j+1]; g_data.slots[j+1] = t;
            }
    g_dataDirty = true;
    /* 注意：刻意不动 timetable —— 原有节次维持原编号，早读格为空待填 */
}

bool Data_Load()
{
    if (g_dataPath.empty()) return false;
    std::string raw;
    if (!ReadWholeFile(g_dataPath, raw)) return false;
    if (!ParseUtf8(ToUtf8Text(raw))) return false;
    MigrateInsertPeriod0();
    if (g_dataDirty) Data_Save();         /* 把迁移结果落盘 */
    return true;
}

bool Data_Save()
{    if (g_dataPath.empty()) return false;
    Data_Normalize();

    std::string body = SerializeUtf8();
    std::string withBom = "\xEF\xBB\xBF" + body;

    if (FileExists(g_dataPath)) {
        std::wstring bak = g_dataPath + L".bak";
        CopyFileW(g_dataPath.c_str(), bak.c_str(), FALSE);
    }

    HANDLE h = CreateFileW(g_dataPath.c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    BOOL ok = WriteFile(h, withBom.data(), (DWORD)withBom.size(), &wr, NULL);
    CloseHandle(h);
    if (ok && wr == (DWORD)withBom.size()) { g_dataDirty = false; return true; }
    return false;
}

/* ---------------- 开机自动启动 ---------------- */
static const wchar_t *kAutoRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *kAutoRunVal = L"抽学号浮窗-课表加权版";

bool Data_AutoStartSet(bool on)
{
    HKEY hk;
    LONG r = RegOpenKeyExW(HKEY_CURRENT_USER, kAutoRunKey, 0, KEY_SET_VALUE, &hk);
    if (r != ERROR_SUCCESS) return false;
    bool ok = false;
    if (on) {
        wchar_t p[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL, p, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring v = L"\"" + std::wstring(p) + L"\"";   /* 加引号，路径含空格也安全 */
            r = RegSetValueExW(hk, kAutoRunVal, 0, REG_SZ,
                               (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
            ok = (r == ERROR_SUCCESS);
        }
    } else {
        r = RegDeleteValueW(hk, kAutoRunVal);
        ok = (r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hk);
    return ok;
}

bool Data_AutoStartIsOn()
{
    HKEY hk;
    LONG r = RegOpenKeyExW(HKEY_CURRENT_USER, kAutoRunKey, 0, KEY_QUERY_VALUE, &hk);
    if (r != ERROR_SUCCESS) return false;
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = sizeof(buf);
    r = RegQueryValueExW(hk, kAutoRunVal, 0, NULL, (BYTE*)buf, &sz);
    RegCloseKey(hk);
    return (r == ERROR_SUCCESS);
}

/* ---------------- 使用偏好：按科目收起 ---------------- */
bool SubjectIsHidden(const std::wstring &s)
{
    return g_data.hiddenSubjects.find(s) != g_data.hiddenSubjects.end();
}

void SubjectSetHidden(const std::wstring &s, bool hidden, bool save)
{
    if (s.empty()) return;
    if (hidden) g_data.hiddenSubjects.insert(s);
    else        g_data.hiddenSubjects.erase(s);
    if (save) Data_Save();
}

std::wstring HiddenSubjectsBody()
{
    std::wstring out;
    for (std::set<std::wstring>::iterator it = g_data.hiddenSubjects.begin();
         it != g_data.hiddenSubjects.end(); ++it) {
        out += *it + L"\n";
    }
    return out;
}

bool HiddenSubjectsApply(const std::wstring &body)
{
    std::set<std::wstring> parsed;
    std::wstring cur;
    for (size_t i = 0; i <= body.size(); ++i) {
        if (i == body.size() || body[i] == L'\n' || body[i] == L'\r') {
            std::wstring line = TrimW(cur);
            cur.clear();
            if (line.empty() || line[0] == L'#') continue;
            /* 科目名不合法（带分隔符/方括号）就跳过，防止注入别的段 */
            if (line.find(L'[') != std::wstring::npos ||
                line.find(L']') != std::wstring::npos ||
                line.find(L' ') != std::wstring::npos ||
                line.find(L'\t') != std::wstring::npos) continue;
            parsed.insert(line);
        } else {
            cur += body[i];
        }
    }
    g_data.hiddenSubjects = parsed;
    return Data_Save();
}

static bool DirWritable(const std::wstring &dir)
{
    std::wstring probe = JoinPath(dir, L"chouxuehao-writetest.tmp");
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    DeleteFileW(probe.c_str());
    return true;
}

void Data_Bootstrap()
{
    std::wstring dir = ExeDir();
    if (!DirWritable(dir)) {
        /* 回退到用户目录（比如 exe 放在只读盘上） */
        wchar_t buf[MAX_PATH * 2];
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH * 2 - 1);
        if (n > 0 && n < MAX_PATH * 2) {
            std::wstring base = buf;
            std::wstring sub = JoinPath(base, L"ChouXuehao");
            CreateDirectoryW(sub.c_str(), NULL);
            dir = sub;
        }
    }
    g_dataPath = JoinPath(dir, L"chouxuehao-data.txt");

    if (FileExists(g_dataPath) && Data_Load()) {
        g_dataFromFile = true;
        return;
    }

    /* 没有数据文件：看 exe 里有没有固化快照 */
    std::vector<char> inlineData;
    if (Embed_ReadInline(inlineData) && !inlineData.empty()) {
        std::string body(inlineData.begin(), inlineData.end());
        if (ParseUtf8(ToUtf8Text(body))) {
            g_dataFromFile = false;
            Data_Save();                 /* 首次运行自动展开出数据文件 */
            return;
        }
    }

    /* 全新：用预置示例数据 */
    Data_SeedDefaults(g_data);
    Data_Normalize();
    g_dataFromFile = false;
    Data_Save();
}

/* =====================================================================
   8) 内嵌数据（固化版）
   ===================================================================== */
bool Embed_ReadInline(std::vector<char> &out)
{
    out.clear();
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2 - 1);
    buf[n] = 0;
    std::wstring self = buf;

    HANDLE h = CreateFileW(self.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER sz;
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 12) { CloseHandle(h); return false; }

    char tr[12];
    LARGE_INTEGER pos;
    pos.QuadPart = sz.QuadPart - 12;
    DWORD rd = 0;
    SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
    if (!ReadFile(h, tr, 12, &rd, NULL) || rd != 12) { CloseHandle(h); return false; }
    for (int i = 0; i < 8; ++i)
        if (tr[4 + i] != kMagic[i]) { CloseHandle(h); return false; }

    unsigned int len = (unsigned char)tr[0]
                     | ((unsigned int)(unsigned char)tr[1] << 8)
                     | ((unsigned int)(unsigned char)tr[2] << 16)
                     | ((unsigned int)(unsigned char)tr[3] << 24);
    if (len == 0 || (long long)len + 12 > sz.QuadPart) { CloseHandle(h); return false; }

    out.resize(len);
    pos.QuadPart = sz.QuadPart - 12 - len;
    SetFilePointerEx(h, pos, NULL, FILE_BEGIN);
    rd = 0;
    BOOL ok = ReadFile(h, &out[0], len, &rd, NULL);
    CloseHandle(h);
    if (!ok || rd != len) { out.clear(); return false; }
    return true;
}

bool Embed_ExportWithData(const std::wstring &outPath, std::wstring &err)
{
    err.clear();

    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(NULL, buf, MAX_PATH * 2 - 1);
    buf[n] = 0;
    std::wstring self = buf;

    HANDLE h = CreateFileW(self.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) { err = L"打不开自身文件"; return false; }
    LARGE_INTEGER sz;
    GetFileSizeEx(h, &sz);
    long long total = sz.QuadPart;

    /* 如果自身已经带数据块，先把它去掉，避免叠加 */
    std::vector<char> oldBlock;
    if (Embed_ReadInline(oldBlock) && !oldBlock.empty())
        total -= (long long)oldBlock.size() + 12;
    if (total <= 0) { CloseHandle(h); err = L"自身文件长度异常"; return false; }

    std::string body = SerializeUtf8();

    HANDLE o = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (o == INVALID_HANDLE_VALUE) { CloseHandle(h); err = L"目标文件无法写入"; return false; }

    bool ok = true;
    const DWORD CH = 1 << 20;
    std::vector<char> chunk(CH);
    long long remain = total;
    LARGE_INTEGER p;
    p.QuadPart = 0;
    SetFilePointerEx(h, p, NULL, FILE_BEGIN);
    while (remain > 0 && ok) {
        DWORD want = (DWORD)(remain > CH ? CH : remain);
        DWORD rd = 0, wr = 0;
        if (!ReadFile(h, &chunk[0], want, &rd, NULL) || rd == 0) { ok = false; break; }
        if (!WriteFile(o, &chunk[0], rd, &wr, NULL) || wr != rd) { ok = false; break; }
        remain -= rd;
    }

    if (ok) {
        char tr[12];
        unsigned int len = (unsigned int)body.size();
        tr[0] = (char)(len & 0xFF);
        tr[1] = (char)((len >> 8) & 0xFF);
        tr[2] = (char)((len >> 16) & 0xFF);
        tr[3] = (char)((len >> 24) & 0xFF);
        for (int i = 0; i < 8; ++i) tr[4 + i] = kMagic[i];
        DWORD wr = 0;
        if (!WriteFile(o, body.data(), (DWORD)body.size(), &wr, NULL) || wr != body.size()) ok = false;
        wr = 0;
        if (ok && (!WriteFile(o, tr, 12, &wr, NULL) || wr != 12)) ok = false;
    }

    CloseHandle(o);
    CloseHandle(h);
    if (!ok) { DeleteFileW(outPath.c_str()); err = L"写入过程中出错"; return false; }
    return true;
}
