/* =====================================================================
   data.cpp —— 数据模型 / 文本持久化 / 加权抽签 / 课表匹配 / 固化导出
   ===================================================================== */

#include "data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <climits>
#include <iomanip>
#include <limits>
#include <locale>
#include <random>
#include <sstream>
#include <utility>
#include <wincrypt.h>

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
bool         g_embeddedMode = false;
bool         g_superLocked  = false;
bool         g_dataDirty    = false;
bool         g_adminOpen    = false;
std::wstring g_lastDataError;

static std::wstring g_exePath;          /* 固化/固定版启动时捕获的自身 exe 全路径 */
static bool         g_selfMovedToBak = false;
static std::wstring g_lockedSuperUser;  /* 固定版锁定的超管账号 */
static std::wstring g_lockedSuperPass;  /* 固定版锁定的超管密码 */

static FILETIME g_loadedWriteTime    = {};
static DWORD    g_loadedFileSizeLow  = 0;
static DWORD    g_loadedFileSizeHigh = 0;
static bool     g_hasLoadedStamp     = false;

static FILETIME g_failedWriteTime    = {};
static DWORD    g_failedFileSizeLow  = 0;
static DWORD    g_failedFileSizeHigh = 0;
static bool     g_hasFailedStamp     = false;

static bool QueryFileStamp(const std::wstring &path, FILETIME &mtime, DWORD &sizeLow, DWORD &sizeHigh)
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    mtime = info.ftLastWriteTime;
    sizeLow = info.nFileSizeLow;
    sizeHigh = info.nFileSizeHigh;
    return true;
}

static void RecordLoadedStamp(const std::wstring &path)
{
    g_hasLoadedStamp = QueryFileStamp(path, g_loadedWriteTime, g_loadedFileSizeLow, g_loadedFileSizeHigh);
    g_hasFailedStamp = false;
}

enum class InlineKind { None, LegacyV1, EmbeddedV2, LockedV2 };
static const char kMagicV1[8]    = { 'C','X','H','D','A','T','A','1' };
static const char kMagicV2[8]    = { 'C','X','H','D','A','T','A','2' };
static const char kMagicLock2[8] = { 'C','X','H','L','O','C','K','2' };

/* 内嵌数据流式混淆（可逆 XOR 密钥流）：防止学生用记事本打开 exe / .bak 窥看密码与权重 */
static void TransformInlinePayload(std::string &data)
{
    unsigned long long state = 0x5A3C9E17B4D28F61ULL ^ ((unsigned long long)data.size() * 0x9E3779B97F4A7C15ULL);
    for (size_t i = 0; i < data.size(); ++i) {
        state += 0x9E3779B97F4A7C15ULL;
        unsigned long long z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        z = z ^ (z >> 31);
        data[i] = static_cast<char>(static_cast<unsigned char>(data[i]) ^ static_cast<unsigned char>(z & 0xFFu));
    }
}

static std::mt19937 MakeDrawRng()
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    std::seed_seq seed{now.dwLowDateTime, now.dwHighDateTime, GetTickCount(), GetCurrentProcessId()};
    return std::mt19937(seed);
}

static std::mt19937 g_rng = MakeDrawRng();
static std::map<std::wstring, std::set<int> > g_drawnBySubject;
static std::set<int> g_drawnLottery;
static int g_drawDateKey = 0;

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

std::wstring IntToW(int value)
{
    // Avoid CRT-specific wide varargs; unsigned arithmetic also handles INT_MIN.
    unsigned magnitude = value < 0 ? 0u - static_cast<unsigned>(value) : static_cast<unsigned>(value);
    wchar_t digits[3 * sizeof(int) + 2];
    wchar_t *end = digits + sizeof(digits) / sizeof(*digits), *p = end;
    do { *--p = static_cast<wchar_t>(L'0' + magnitude % 10); magnitude /= 10; } while (magnitude);
    if (value < 0) *--p = L'-';
    return std::wstring(p, end);
}

std::wstring DoubleToW(double value, int decimals)
{
    std::wostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(decimals <= 0 ? 0 : decimals == 1 ? 1 : 2) << value;
    return text.str();
}

static std::wstring TwoDigits(int value)
{
    return (value >= 0 && value < 10 ? L"0" : L"") + IntToW(value);
}

std::wstring ClockText(int hour, int minute, int second)
{
    std::wstring text = TwoDigits(hour) + L":" + TwoDigits(minute);
    if (second >= 0) text += L":" + TwoDigits(second);
    return text;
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

static bool ParseNonnegativeInt(const std::wstring &text, int &result)
{
    if (text.empty()) return false;
    int value = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return false;
        const int digit = ch - L'0';
        if (value > (INT_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    result = value;
    return true;
}

static bool ParseSignedInt(const std::wstring &text, int &result)
{
    if (text.empty()) return false;
    const bool neg = (text[0] == L'-');
    const size_t start = neg ? 1 : 0;
    if (start >= text.size()) return false;
    const unsigned limit = neg ? static_cast<unsigned>(INT_MAX) + 1u : static_cast<unsigned>(INT_MAX);
    unsigned value = 0;
    for (size_t i = start; i < text.size(); ++i) {
        const wchar_t ch = text[i];
        if (ch < L'0' || ch > L'9') return false;
        const unsigned digit = static_cast<unsigned>(ch - L'0');
        if (value > (limit - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    result = neg ? (value == limit ? INT_MIN : -static_cast<int>(value)) : static_cast<int>(value);
    return true;
}

static int ParseHHMM(const std::wstring &text, bool *ok, bool legacy = false)
{
    const size_t colon = text.find(L':');
    int hour = 0, minute = 0;
    const bool valid = (colon == 1 || colon == 2) &&
        (text.size() == colon + 3 || (legacy && text.size() == colon + 2)) &&
        ParseNonnegativeInt(text.substr(0, colon), hour) && hour < 24 &&
        ParseNonnegativeInt(text.substr(colon + 1), minute) && minute < 60;
    if (ok) *ok = valid;
    return valid ? hour * 60 + minute : 0;
}

static std::wstring FmtHHMM(int min)
{
    if (min < 0) min = 0;
    return ClockText(min / 60, min % 60);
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
    return (w < 1.0) ? 1.0 : w;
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

void Data_ResetDraws()
{
    g_drawnBySubject.clear();
    g_drawnLottery.clear();
}

void Data_ResetLotteryDraws()
{
    g_drawnLottery.clear();
}

void Data_RefreshDrawDate(int localDateKey)
{
    if (g_drawDateKey == localDateKey) return;
    Data_ResetDraws();
    g_drawDateKey = localDateKey;
}

int DrawStudent(const std::wstring &subject, std::set<int> *drawn)
{
    if (drawn == NULL) {
        SYSTEMTIME localTime;
        GetLocalTime(&localTime);
        Data_RefreshDrawDate(Data_LocalDateKey(localTime));
        drawn = &g_drawnBySubject[subject];
    }

    const std::vector<int> pool = Data_DrawPool();
    std::vector<int> candidates;
    std::vector<double> weights;
    candidates.reserve(pool.size());
    weights.reserve(pool.size());
    const auto collect = [&](bool newRound) {
        for (int sid : pool) {
            if (sid <= 0 || (!newRound && drawn->count(sid))) continue;
            const double weight = SubjectWeight(subject, sid);
            if (weight > 0.0) {
                candidates.push_back(sid);
                weights.push_back(weight);
            }
        }
    };

    collect(false);
    if (candidates.empty()) {
        if (drawn->empty()) return 0;
        collect(true);
        if (candidates.empty()) return 0;
        drawn->clear();
    }

    std::discrete_distribution<size_t> pick(weights.begin(), weights.end());
    const int selected = candidates[pick(g_rng)];
    drawn->insert(selected);
    return selected;
}

void Data_BumpWrong(const std::wstring &subject, int sid)
{
    if (sid <= 0) return;
    const double weight = SubjectWeight(subject, sid);
    if (weight < 8.0)
        g_data.weights[subject][sid] = weight < 7.0 ? weight + 1.0 : 8.0;
    const auto history = g_drawnBySubject.find(subject);
    if (history != g_drawnBySubject.end()) history->second.erase(sid);
    g_dataDirty = true;
}

double LotteryWeight(int sid)
{
    std::map<int, double>::const_iterator it = g_data.lotteryWeights.find(sid);
    if (it == g_data.lotteryWeights.end()) return 1.0;
    double w = it->second;
    return (w < 1.0) ? 1.0 : w;
}

double LotteryTotalWeight()
{
    const std::vector<int> pool = Data_DrawPool();
    double total = 0.0;
    for (size_t i = 0; i < pool.size(); ++i) total += LotteryWeight(pool[i]);
    return total;
}

double LotteryProb(int sid)
{
    double total = LotteryTotalWeight();
    if (total <= 0.0) return 0.0;
    return LotteryWeight(sid) / total;
}

int DrawLotteryStudent(std::set<int> *drawn)
{
    if (drawn == NULL) {
        SYSTEMTIME localTime;
        GetLocalTime(&localTime);
        Data_RefreshDrawDate(Data_LocalDateKey(localTime));
        drawn = &g_drawnLottery;
    }

    const std::vector<int> pool = Data_DrawPool();
    std::vector<int> candidates;
    std::vector<double> weights;
    candidates.reserve(pool.size());
    weights.reserve(pool.size());
    const auto collect = [&](bool newRound) {
        for (int sid : pool) {
            if (sid <= 0 || (!newRound && drawn->count(sid))) continue;
            const double weight = LotteryWeight(sid);
            if (weight > 0.0) {
                candidates.push_back(sid);
                weights.push_back(weight);
            }
        }
    };

    collect(false);
    if (candidates.empty()) {
        if (drawn->empty()) return 0;
        collect(true);
        if (candidates.empty()) return 0;
        drawn->clear();
    }

    std::discrete_distribution<size_t> pick(weights.begin(), weights.end());
    const int selected = candidates[pick(g_rng)];
    drawn->insert(selected);
    return selected;
}

std::vector<int> DrawStudentsBatch(const std::wstring &subject, int count, bool lottery)
{
    std::vector<int> results;
    if (count <= 0) return results;
    SYSTEMTIME localTime;
    GetLocalTime(&localTime);
    Data_RefreshDrawDate(Data_LocalDateKey(localTime));

    std::set<int> &drawn = lottery ? g_drawnLottery : g_drawnBySubject[subject];
    const std::vector<int> pool = Data_DrawPool();
    std::set<int> batchSeen;
    results.reserve((size_t)count);

    for (int step = 0; step < count; ++step) {
        std::vector<int> candidates;
        std::vector<double> weights;
        candidates.reserve(pool.size());
        weights.reserve(pool.size());

        const auto collect = [&](bool newRound) {
            candidates.clear();
            weights.clear();
            for (int sid : pool) {
                if (sid <= 0 || batchSeen.count(sid)) continue;
                if (!newRound && drawn.count(sid)) continue;
                const double w = lottery ? LotteryWeight(sid) : SubjectWeight(subject, sid);
                if (w > 0.0) {
                    candidates.push_back(sid);
                    weights.push_back(w);
                }
            }
        };

        collect(false);
        if (candidates.empty()) {
            collect(true);
            if (candidates.empty()) break;
            /* 当前轮已抽完：开启新一轮，同时保留本批已抽中者在已抽集合中 */
            drawn = batchSeen;
        }

        std::discrete_distribution<size_t> pick(weights.begin(), weights.end());
        const int selected = candidates[pick(g_rng)];
        drawn.insert(selected);
        batchSeen.insert(selected);
        results.push_back(selected);
    }
    return results;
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

int Data_LocalDateKey(const SYSTEMTIME &localTime)
{
    return localTime.wYear * 10000 + localTime.wMonth * 100 + localTime.wDay;
}

void Data_SetSpecialDay(int weekday)
{
    int dateKey = 0;
    if (weekday >= 1 && weekday <= 7) {
        SYSTEMTIME localTime;
        GetLocalTime(&localTime);
        dateKey = Data_LocalDateKey(localTime);
    } else {
        weekday = 0;
    }
    g_data.specialDay = weekday;
    g_data.specialDate = dateKey;
    g_dataDirty = true;
}

std::wstring SubjectByClock(int *periodOut)
{
    if (periodOut) *periodOut = -1;
    SYSTEMTIME st;
    GetLocalTime(&st);
    const int today = Data_LocalDateKey(st);
    Data_RefreshDrawDate(today);
    int wd = st.wDayOfWeek == 0 ? 7 : st.wDayOfWeek;
    if (g_data.specialDay >= 1 && g_data.specialDay <= 7 && g_data.specialDate == today)
        wd = g_data.specialDay;
    else if (g_data.specialDay != 0 || g_data.specialDate != 0) {
        /* 调课跨天自动失效：直接清零内存状态，不置 g_dataDirty，避免锁死 TXT 热重载 */
        g_data.specialDay = 0;
        g_data.specialDate = 0;
    }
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
    std::wstring subject = SubjectByClock(periodOut);
    if (subject.empty()) return L"通用";
    g_data.lastSubject = subject;
    return subject;
}

/* =====================================================================
   5) 预置示例数据
   ===================================================================== */
void Data_SeedDefaults(AppData &d)
{
    d.superUser = L"admin";
    d.superPass = L"admin888";
    d.lotteryUser = L"lottery";
    d.lotteryPass = L"LOTTERYmanagement";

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
    d.lotteryWeights.clear();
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

    /* 权值不得低于 1.0：清掉空科目，<= 1.0 的冗余/旧数据项还原为默认 1.0 */
    std::map<std::wstring, std::map<int, double> > clean;
    for (std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.begin();
         it != g_data.weights.end(); ++it) {
        if (it->first.empty()) continue;
        std::map<int, double> subMap;
        for (std::map<int, double>::iterator jt = it->second.begin(); jt != it->second.end(); ++jt) {
            if (jt->first > 0 && jt->second > 1.0) subMap[jt->first] = jt->second;
        }
        if (!subMap.empty()) clean[it->first].swap(subMap);
    }
    g_data.weights.swap(clean);

    std::map<int, double> cleanLottery;
    for (std::map<int, double>::iterator it = g_data.lotteryWeights.begin();
         it != g_data.lotteryWeights.end(); ++it) {
        if (it->first > 0 && it->second > 1.0) cleanLottery[it->first] = it->second;
    }
    g_data.lotteryWeights.swap(cleanLottery);

    if (g_superLocked && !g_lockedSuperUser.empty() && !g_lockedSuperPass.empty()) {
        g_data.superUser = g_lockedSuperUser;
        g_data.superPass = g_lockedSuperPass;
    }
    if (g_data.superUser.empty()) g_data.superUser = L"admin";
    if (g_data.superPass.empty()) g_data.superPass = L"admin888";
    if (g_data.lotteryUser.empty()) g_data.lotteryUser = L"lottery";
    if (g_data.lotteryPass.empty()) g_data.lotteryPass = L"LOTTERYmanagement";
}

/* =====================================================================
   6) 文本格式：序列化 / 解析
   ===================================================================== */
static bool ParseWeightRange(const std::wstring &text, double &weight, bool allowLegacyBelowOne)
{
    const std::wstring token = TrimW(text);
    std::wistringstream input(token);
    input.imbue(std::locale::classic());
    double value = 0.0;
    const double minVal = allowLegacyBelowOne ? 0.0 : 1.0;
    if (!(input >> std::noskipws >> value) || !input.eof() || !(value >= minVal && value <= 100.0))
        return false;
    if (value == 0.0 && token.find_first_of(L"123456789") < token.find_first_of(L"eE"))
        return false;
    weight = (value < 1.0) ? 1.0 : value;
    return true;
}

bool Data_ParseWeight(const std::wstring &text, double &weight)
{
    return ParseWeightRange(text, weight, false);
}

std::wstring WeightText(double value)
{
    std::wostringstream output;
    output.imbue(std::locale::classic());
    output << std::fixed << std::setprecision(2) << value;
    const std::wstring rounded = output.str();
    double decoded = 0.0;
    if (Data_ParseWeight(rounded, decoded) && decoded == value) return rounded;
    output.str(L"");
    output.clear();
    output.unsetf(std::ios_base::floatfield);
    output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    return output.str();
}

static std::wstring RosterField(const std::wstring &name)
{
    if (!name.empty() && name.find_first_of(L" ,\t\"") == std::wstring::npos) return name;
    std::wstring field(1, L'"');
    for (wchar_t ch : name) {
        if (ch == L'"') field += L'"';
        field += ch;
    }
    field += L'"';
    return field;
}

static std::wstring SerializeText()
{
    std::wstring out;
    out += L"# 抽学号浮窗 数据文件\n";
    out += L"# 可以直接用记事本修改，改完在程序里点「重新加载」。\n";
    out += L"# 花名册使用两列 CSV，其余字段用空格或 Tab 分隔；行首 # 是注释。\n";
    out += L"# 账号、密码、科目名和老师姓名不要带空白；可选的老师姓名和科目可写 -。\n\n";

    out += L"[super]\n";
    out += g_data.superUser + L" " + g_data.superPass + L"\n\n";

    out += L"[lottery_admin]\n";
    out += g_data.lotteryUser + L" " + g_data.lotteryPass + L"\n\n";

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
    out += L"# 科目 学号 权重（1=正常，2=两倍概率，权重不得低于 1）\n";
    for (std::map<std::wstring, std::map<int, double> >::iterator it = g_data.weights.begin();
         it != g_data.weights.end(); ++it) {
        for (std::map<int, double>::iterator jt = it->second.begin(); jt != it->second.end(); ++jt) {
            out += it->first + L" " + IntToW(jt->first) + L" " + WeightText(jt->second) + L"\n";
        }
    }
    out += L"\n";

    out += L"[lottery_weights]\n";
    out += L"# 抽奖模式独立权重：学号 权重（默认 1=均等，2=两倍概率，权重不得低于 1）\n";
    for (std::map<int, double>::iterator it = g_data.lotteryWeights.begin();
         it != g_data.lotteryWeights.end(); ++it) {
        out += IntToW(it->first) + L" " + WeightText(it->second) + L"\n";
    }
    out += L"\n";

    out += L"[roster]\n";
    out += L"# 学号,姓名（每人一行，也可粘贴两列制表符分隔的数据）\n";
    for (std::map<int, std::wstring>::iterator it = g_data.roster.begin();
         it != g_data.roster.end(); ++it) {
        out += IntToW(it->first) + L"," + RosterField(it->second) + L"\n";
    }
    out += L"\n";

    out += L"[state]\n";
    out += L"last " + (g_data.lastSubject.empty() ? std::wstring(L"-") : g_data.lastSubject) + L"\n";
    out += L"special " + IntToW(g_data.specialDay) + L"\n";
    out += L"special_date " + IntToW(g_data.specialDate) + L"\n";
    out += L"hide_ms " + IntToW(g_data.hideMs) + L"\n";      /* -1 = 未设置 */
    out += L"admin_zoom " + IntToW(g_data.adminZoom) + L"\n";/* 0 = 未设置 */
    if (g_data.hasWinPos) {
        out += L"win_x " + IntToW(g_data.winX) + L"\n";
        out += L"win_y " + IntToW(g_data.winY) + L"\n";
        out += L"win_flip " + IntToW(g_data.winFlip ? 1 : 0) + L"\n";
    }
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

static std::vector<std::wstring> TextLines(const std::wstring &text)
{
    std::vector<std::wstring> lines;
    size_t begin = !text.empty() && text[0] == 0xfeff ? 1 : 0;
    for (;;) {
        const size_t end = text.find_first_of(L"\r\n", begin);
        lines.push_back(text.substr(begin, end == std::wstring::npos ? end : end - begin));
        if (end == std::wstring::npos) break;
        begin = end + 1;
        if (text[end] == L'\r' && begin < text.size() && text[begin] == L'\n') ++begin;
    }
    return lines;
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

static const wchar_t *const kSectionReadOrder[] = {
    L"super", L"lottery_admin", L"students", L"subjects", L"teachers", L"slots", L"timetable",
    L"weights", L"lottery_weights", L"roster", L"state", L"prefs"
};

static bool KnownSection(const std::wstring &section)
{
    for (const wchar_t *name : kSectionReadOrder) if (section == name) return true;
    return false;
}

static bool SectionError(std::wstring *error, const std::wstring &section, size_t line, const wchar_t *reason)
{
    if (error) *error = L"[" + section + L"] 第" + IntToW(static_cast<int>(line)) + L"行：" + reason;
    return false;
}

static bool ValidConfigLine(const std::wstring &line)
{
    for (size_t pos = 0; pos < line.size(); ++pos) {
        const unsigned code = line[pos];
        if ((code < 0x20 && code != L'\t') || (code >= 0x7f && code <= 0x9f) ||
            code == 0x2028 || code == 0x2029 || code == 0xfeff || (code >= 0xdc00 && code <= 0xdfff))
            return false;
        if (code >= 0xd800 && code <= 0xdbff) {
            if (++pos == line.size() || line[pos] < 0xdc00 || line[pos] > 0xdfff) return false;
        }
    }
    return true;
}

static bool ConfigWord(const std::wstring &word)
{
    if (word.empty() || !ValidConfigLine(word)) return false;
    for (wchar_t ch : word) {
        if (ch <= 0x20 || ch == 0xa0 || ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200a) ||
            ch == 0x202f || ch == 0x205f || ch == 0x3000) return false;
    }
    return true;
}

static bool LeadingWord(const std::wstring &word)
{
    return ConfigWord(word) && word[0] != L'#' && word[0] != L'[';
}

static bool SubjectWord(const std::wstring &word)
{
    return LeadingWord(word) && word != L"-";
}

static bool ReadQuotedField(const std::wstring &line, size_t &pos, std::wstring &field)
{
    ++pos;
    field.clear();
    while (pos < line.size()) {
        const wchar_t ch = line[pos++];
        if (ch == L'"') {
            if (pos == line.size() || line[pos] != L'"') return true;
            ++pos;
        }
        field += ch;
    }
    return false;
}

static bool RosterColumns(const std::wstring &line, std::wstring &id, std::wstring &name)
{
    size_t pos = line.find_first_not_of(L' ');
    if (pos == std::wstring::npos) return false;
    if (line[pos] == L'"') {
        if (!ReadQuotedField(line, pos, id)) return false;
    } else {
        const size_t end = line.find_first_of(L" ,\t", pos);
        if (end == std::wstring::npos) return false;
        id.assign(line, pos, end - pos);
        pos = end;
    }
    const size_t afterId = pos;
    while (pos < line.size() && line[pos] == L' ') ++pos;
    if (pos == line.size() || (line[pos] != L',' && line[pos] != L'\t')) {
        if (pos == afterId) return false;
        name = TrimW(line.substr(pos));
        return name.find(L'\t') == std::wstring::npos;
    }
    const wchar_t separator = line[pos++];
    const size_t quote = line.find_first_not_of(L' ', pos);
    if (quote != std::wstring::npos && line[quote] == L'"') {
        pos = quote;
        return ReadQuotedField(line, pos, name) && line.find_first_not_of(L' ', pos) == std::wstring::npos;
    }
    name = line.substr(pos);
    return name.find(separator) == std::wstring::npos && name.find(L'"') == std::wstring::npos;
}

static bool ReadTeacherRow(const std::vector<std::wstring> &fields, bool legacy, Teacher &teacher)
{
    if (fields.size() < (legacy ? 2u : 4u) || fields.size() > 4 ||
        !LeadingWord(fields[0]) || !ConfigWord(fields[1])) return false;
    teacher.user = fields[0];
    teacher.pass = fields[1];
    if (fields.size() >= 3 && fields[2] != L"-") {
        if (!ConfigWord(fields[2])) return false;
        teacher.name = fields[2];
    }
    if (fields.size() == 4 && fields[3] != L"-") {
        const std::wstring &list = fields[3];
        if (list.front() == L',' || list.back() == L',' || list.find(L",,") != std::wstring::npos) return false;
        teacher.subjects = SplitW(list, L",");
        std::set<std::wstring> assigned;
        for (const std::wstring &subject : teacher.subjects) {
            if (!SubjectWord(subject) || (!legacy && !assigned.insert(subject).second)) return false;
        }
    }
    return true;
}

static bool ValidDateKey(int value)
{
    const int year = value / 10000, month = value / 100 % 100, day = value % 100;
    if (year < 1000 || year > 9999 || month < 1 || month > 12) return false;
    static const int monthDays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return day >= 1 && day <= monthDays[month - 1] + (month == 2 && leap ? 1 : 0);
}

static bool ReadStateValue(AppData &part, const std::wstring &key, const std::wstring &token)
{
    if (key == L"locked") return true;
    if (key == L"last") {
        if (token != L"-" && !SubjectWord(token)) return false;
        part.lastSubject = token == L"-" ? L"" : token;
        return true;
    }
    if (key == L"hide_ms" && token == L"-1") { part.hideMs = -1; return true; }
    if (key == L"win_x" || key == L"win_y") {
        int signedVal = 0;
        if (!ParseSignedInt(token, signedVal)) return false;
        if (key == L"win_x") part.winX = signedVal;
        else part.winY = signedVal;
        part.hasWinPos = true;
        return true;
    }
    int value = 0;
    if (!ParseNonnegativeInt(token, value)) return false;
    if (key == L"special" && value <= 7) part.specialDay = value;
    else if (key == L"special_date" && (token == L"0" || (token.size() == 8 && ValidDateKey(value)))) part.specialDate = value;
    else if (key == L"hide_ms" && value <= 604800000) part.hideMs = value;
    else if (key == L"admin_zoom" && (value == 0 || (value >= 70 && value <= 200))) part.adminZoom = value;
    else if (key == L"win_flip" && (value == 0 || value == 1)) { part.winFlip = (value != 0); part.hasWinPos = true; }
    else return false;
    return true;
}

static void ReplaceSlots(AppData &target, std::vector<TimeSlot> &slots, const std::set<int> &newPeriods)
{
    std::set<int> retained;
    for (const TimeSlot &old : target.slots) if (newPeriods.count(old.period)) retained.insert(old.period);
    std::sort(slots.begin(), slots.end(), [](const TimeSlot &left, const TimeSlot &right) {
        return left.period < right.period;
    });
    target.slots.swap(slots);
    for (auto day = target.timetable.begin(); day != target.timetable.end();) {
        auto &cells = day->second;
        for (auto cell = cells.begin(); cell != cells.end();) {
            if (!retained.count(cell->first)) cell = cells.erase(cell);
            else ++cell;
        }
        if (cells.empty()) day = target.timetable.erase(day);
        else ++day;
    }
}

static bool ReadSection(AppData &target, const std::wstring &section, const std::vector<std::wstring> &lines,
                        size_t first, size_t end, bool legacy, std::wstring *error)
{
    AppData part;
    std::set<int> numbers;
    std::set<std::wstring> names;
    bool hasSuper = false;
    for (size_t index = first; index < end; ++index) {
        const auto bad = [&](const wchar_t *why) { return SectionError(error, section, index + 1, why); };
        const std::wstring &raw = lines[index];
        if (!ValidConfigLine(raw)) return bad(L"含有无效字符");
        const std::wstring line = TrimW(raw);
        if (line.empty() || line[0] == L'#') continue;
        if (line[0] == L'[') return bad(L"正文中不能包含段标题");
        if (section == L"roster") {
            std::wstring id, name;
            if (!RosterColumns(raw, id, name)) return bad(L"需要学号、姓名两列，请检查分隔符和引号");
            id = TrimW(id);
            if (id == L"学号" && TrimW(name) == L"姓名") continue;
            int sid = 0;
            if (!ParseNonnegativeInt(id, sid) || sid == 0) return bad(L"学号必须是正整数");
            if (!part.roster.emplace(sid, std::move(name)).second) return bad(L"花名册学号重复");
            continue;
        }
        const std::vector<std::wstring> fields = SplitW(line, L" \t");
        if (section == L"super") {
            if (hasSuper || fields.size() != 2 || !LeadingWord(fields[0]) || !ConfigWord(fields[1]))
                return bad(L"需要一行管理员账号和密码，字段内不能含空白");
            if (fields[0] == target.lotteryUser) return bad(L"管理员账号与抽奖管理员账号重复");
            for (const Teacher &teacher : target.teachers)
                if (teacher.user == fields[0]) return bad(L"管理员账号与老师账号重复");
            part.superUser = fields[0];
            part.superPass = fields[1];
            hasSuper = true;
        } else if (section == L"lottery_admin") {
            if (hasSuper || fields.size() != 2 || !LeadingWord(fields[0]) || !ConfigWord(fields[1]))
                return bad(L"需要一行抽奖管理员账号和密码，字段内不能含空白");
            if (fields[0] == target.superUser) return bad(L"抽奖管理员账号与超级管理员账号重复");
            for (const Teacher &teacher : target.teachers)
                if (teacher.user == fields[0]) return bad(L"抽奖管理员账号与老师账号重复");
            part.lotteryUser = fields[0];
            part.lotteryPass = fields[1];
            hasSuper = true;
        } else if (section == L"students") {
            for (const std::wstring &field : fields) {
                int sid = 0;
                if (!ParseNonnegativeInt(field, sid) || sid == 0) return bad(L"学号必须是正整数");
                if (numbers.insert(sid).second) part.students.push_back(sid);
                else if (!legacy) return bad(L"学号重复");
            }
        } else if (section == L"subjects" || section == L"prefs") {
            if (fields.size() != 1 || !SubjectWord(fields[0])) return bad(L"每行需要一个有效科目名");
            if (!names.insert(fields[0]).second) {
                if (legacy) continue;
                return bad(L"科目重复");
            }
            if (section == L"subjects") part.subjects.push_back(fields[0]);
            else part.hiddenSubjects.insert(fields[0]);
        } else if (section == L"teachers") {
            Teacher teacher;
            if (!ReadTeacherRow(fields, legacy, teacher)) return bad(L"格式：账号 密码 姓名 科目；可空项写 -，多个科目用逗号分隔");
            if (teacher.user == target.superUser || teacher.user == target.lotteryUser || !names.insert(teacher.user).second)
                return bad(L"账号重复（包括管理员与抽奖管理员账号）");
            part.teachers.push_back(std::move(teacher));
        } else if (section == L"slots") {
            TimeSlot slot;
            if (fields.size() != 3 || !ParseNonnegativeInt(fields[0], slot.period)) return bad(L"格式：非负节次 开始时间 结束时间");
            bool startOk = false, endOk = false;
            slot.startMin = ParseHHMM(fields[1], &startOk, legacy);
            slot.endMin = ParseHHMM(fields[2], &endOk, legacy);
            if (!startOk || !endOk || slot.startMin >= slot.endMin) return bad(L"时间格式为 H:MM 或 HH:MM，结束必须晚于开始");
            if (!numbers.insert(slot.period).second) return bad(L"节次编号重复");
            for (const TimeSlot &other : part.slots)
                if (slot.startMin < other.endMin && other.startMin < slot.endMin) return bad(L"与其他节次的时间重叠");
            part.slots.push_back(slot);
        } else if (section == L"timetable") {
            int weekday = 0;
            if (!ParseNonnegativeInt(fields[0], weekday) || weekday < 1 || weekday > 7) return bad(L"星期必须在 1 到 7 之间");
            if (!numbers.insert(weekday).second) return bad(L"星期重复");
            const size_t cells = fields.size() - 1;
            if (cells > target.slots.size() || (!legacy && cells != target.slots.size())) return bad(L"课程列数须与节次数一致，无课写 -");
            for (size_t column = 0; column < cells; ++column) {
                const std::wstring &subject = fields[column + 1];
                if (subject == L"-") continue;
                if (!SubjectWord(subject)) return bad(L"无效的课表科目");
                part.timetable[weekday][target.slots[column].period] = subject;
            }
        } else if (section == L"weights") {
            int sid = 0;
            double weight = 0.0;
            if (fields.size() != 3 || !SubjectWord(fields[0]) || !ParseNonnegativeInt(fields[1], sid) ||
                sid == 0 || !ParseWeightRange(fields[2], weight, legacy))
                return bad(L"格式：科目 正整数学号 权重（1 到 100 的有限数值，不得低于 1）");
            if (!part.weights[fields[0]].emplace(sid, weight).second) return bad(L"同一科目、学号的权重重复");
        } else if (section == L"lottery_weights") {
            int sid = 0;
            double weight = 0.0;
            if (fields.size() != 2 || !ParseNonnegativeInt(fields[0], sid) ||
                sid == 0 || !ParseWeightRange(fields[1], weight, legacy))
                return bad(L"格式：正整数学号 权重（1 到 100 的有限数值，不得低于 1）");
            if (!part.lotteryWeights.emplace(sid, weight).second) return bad(L"同一学号的抽奖权重重复");
        } else if (section == L"state") {
            if (fields.size() != 2) return bad(L"每行需要一个设置名和一个值");
            const std::wstring key = fields[0] == L"special_day" ? L"special" : fields[0];
            if (!names.insert(key).second) return bad(L"设置重复");
            if (!ReadStateValue(part, key, fields[1])) return bad(L"无效的设置名或设置值");
        }
    }
    if (section == L"super") {
        if (!hasSuper) return SectionError(error, section, first + 1, L"管理员账号和密码不能为空");
        target.superUser.swap(part.superUser);
        target.superPass.swap(part.superPass);
    } else if (section == L"lottery_admin") {
        if (!hasSuper) return SectionError(error, section, first + 1, L"抽奖管理员账号和密码不能为空");
        target.lotteryUser.swap(part.lotteryUser);
        target.lotteryPass.swap(part.lotteryPass);
    } else if (section == L"students") target.students.swap(part.students);
    else if (section == L"subjects") target.subjects.swap(part.subjects);
    else if (section == L"teachers") target.teachers.swap(part.teachers);
    else if (section == L"slots") ReplaceSlots(target, part.slots, numbers);
    else if (section == L"timetable") target.timetable.swap(part.timetable);
    else if (section == L"weights") target.weights.swap(part.weights);
    else if (section == L"lottery_weights") target.lotteryWeights.swap(part.lotteryWeights);
    else if (section == L"roster") target.roster.swap(part.roster);
    else if (section == L"prefs") target.hiddenSubjects.swap(part.hiddenSubjects);
    else if (section == L"state") {
        target.lastSubject.swap(part.lastSubject);
        target.specialDay = part.specialDate ? part.specialDay : 0;
        target.specialDate = target.specialDay ? part.specialDate : 0;
        target.hideMs = part.hideMs;
        target.adminZoom = part.adminZoom;
        target.hasWinPos = part.hasWinPos;
        target.winX = part.winX;
        target.winY = part.winY;
        target.winFlip = part.winFlip;
    }
    return true;
}

bool Data_UpdateSection(const std::wstring &section, const std::wstring &body, std::wstring *error)
{
    if (error) error->clear();
    if (!KnownSection(section)) return SectionError(error, section, 1, L"不支持的数据段");
    if (g_superLocked && section == L"super")
        return SectionError(error, L"super", 1, L"当前为固定版，超级管理员账号和密码已永久锁定，不可更改");
    const auto lines = TextLines(body);
    if (!ReadSection(g_data, section, lines, 0, lines.size(), false, error)) return false;
    Data_Normalize();
    g_dataDirty = true;
    return true;
}

bool Data_UpdateAccounts(const std::wstring &user, const std::wstring &pass,
                         const std::wstring &teachers, std::wstring *error)
{
    if (error) error->clear();
    if (g_superLocked && (user != g_lockedSuperUser || pass != g_lockedSuperPass))
        return SectionError(error, L"super", 1, L"当前为固定版，超级管理员账号和密码已永久锁定，不可更改");
    if (!LeadingWord(user) || !ConfigWord(pass))
        return SectionError(error, L"super", 1, L"账号和密码不能为空或含空白，账号不能以 # 或 [ 开头");
    if (user == g_data.lotteryUser)
        return SectionError(error, L"super", 1, L"超级管理员账号不能与抽奖管理员账号相同");
    AppData accounts;
    accounts.superUser = g_superLocked ? g_lockedSuperUser : user;
    accounts.superPass = g_superLocked ? g_lockedSuperPass : pass;
    accounts.lotteryUser = g_data.lotteryUser;
    accounts.lotteryPass = g_data.lotteryPass;
    const auto lines = TextLines(teachers);
    if (!ReadSection(accounts, L"teachers", lines, 0, lines.size(), false, error)) return false;
    g_data.superUser.swap(accounts.superUser);
    g_data.superPass.swap(accounts.superPass);
    g_data.teachers.swap(accounts.teachers);
    Data_Normalize();
    g_dataDirty = true;
    return true;
}

static bool ParseUtf8(const std::string &body)
{
    g_lastDataError.clear();
    if (body.empty() || body.size() > static_cast<size_t>(INT_MAX) || body.find('\0') != std::string::npos) {
        g_lastDataError = L"数据文件为空、过大或包含空字符";
        return false;
    }
    const int bytes = static_cast<int>(body.size());
    const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), bytes, NULL, 0);
    if (chars <= 0) {
        g_lastDataError = L"数据文件编码无效（非合法 UTF-8/GBK）";
        return false;
    }
    std::wstring text(chars, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), bytes, &text[0], chars) != chars) {
        g_lastDataError = L"数据文件编码转换失败";
        return false;
    }
    const auto lines = TextLines(text);
    std::map<std::wstring, std::pair<size_t, size_t> > spans;
    std::wstring active;
    for (size_t index = 0; index < lines.size(); ++index) {
        const std::wstring line = TrimW(lines[index]);
        if (line.empty() || line[0] == L'#') continue;
        if (line[0] != L'[') {
            if (active.empty()) {
                g_lastDataError = L"第 " + IntToW(static_cast<int>(index + 1)) + L" 行不在任何 [段] 内";
                return false;
            }
            continue;
        }
        if (line.size() < 3 || line.back() != L']') {
            g_lastDataError = L"第 " + IntToW(static_cast<int>(index + 1)) + L" 行段标题格式错误";
            return false;
        }
        const std::wstring name = TrimW(line.substr(1, line.size() - 2));
        if (!KnownSection(name) || spans.count(name)) {
            g_lastDataError = L"第 " + IntToW(static_cast<int>(index + 1)) + L" 行存在未知或重复的段 [" + name + L"]";
            return false;
        }
        if (!active.empty()) spans[active].second = index;
        spans[name] = std::make_pair(index + 1, lines.size());
        active = name;
    }
    AppData next;
    next.superUser = L"admin";
    next.superPass = L"admin888";
    next.lotteryUser = L"lottery";
    next.lotteryPass = L"LOTTERYmanagement";
    for (const wchar_t *name : kSectionReadOrder) {
        const auto found = spans.find(name);
        if (found != spans.end() &&
            !ReadSection(next, name, lines, found->second.first, found->second.second, true, &g_lastDataError))
            return false;
    }
    if (next.subjects.empty() && next.slots.empty() && next.teachers.empty() && next.students.empty() && next.roster.empty()) {
        g_lastDataError = L"数据文件缺少有效内容段";
        return false;
    }
    g_data = std::move(next);
    Data_Normalize();
    g_lastDataError.clear();
    return true;
}

/* =====================================================================
   7) 文件读写
   ===================================================================== */
static const DWORD kStoreLimit = 32u * 1024u * 1024u;
static const DWORD kStoreChunk = 64u * 1024u;

struct StoreHandle {
    HANDLE value;
    explicit StoreHandle(HANDLE handle = INVALID_HANDLE_VALUE) : value(handle) {}
    StoreHandle(const StoreHandle &) = delete;
    StoreHandle &operator=(const StoreHandle &) = delete;
    bool Close() {
        HANDLE handle = value;
        value = INVALID_HANDLE_VALUE;
        return handle == INVALID_HANDLE_VALUE || CloseHandle(handle) != FALSE;
    }
    ~StoreHandle() { Close(); }
};

static bool StoreReadExact(HANDLE file, char *buffer, size_t remaining)
{
    while (remaining) {
        DWORD count = remaining > kStoreChunk ? kStoreChunk : (DWORD)remaining;
        DWORD received = 0;
        if (!ReadFile(file, buffer, count, &received, NULL) || !received) return false;
        buffer += received;
        remaining -= received;
    }
    return true;
}

static bool ReadStoreFile(const std::wstring &path, std::string &out, DWORD access)
{
    out.clear();
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    StoreHandle input;
    for (int attempt = 0; attempt < 4; ++attempt) {
        input.value = CreateFileW(path.c_str(), access, share, NULL,
                                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (input.value != INVALID_HANDLE_VALUE) break;
        DWORD err = GetLastError();
        if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) break;
        Sleep(15);
    }
    LARGE_INTEGER size;
    if (input.value == INVALID_HANDLE_VALUE || !GetFileSizeEx(input.value, &size) ||
        size.QuadPart < 0 || size.QuadPart > kStoreLimit) return false;
    out.resize((size_t)size.QuadPart);
    bool complete = out.empty() || StoreReadExact(input.value, &out[0], out.size());
    if (!input.Close() || !complete) { out.clear(); return false; }
    return true;
}

static bool ReadWholeFile(const std::wstring &path, std::string &out)
{
    return ReadStoreFile(path, out, GENERIC_READ);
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

static std::wstring StoreModulePath()
{
    std::wstring path(32768, L'\0');
    DWORD count = GetModuleFileNameW(NULL, &path[0], (DWORD)path.size());
    if (!count || count >= path.size()) return std::wstring();
    path.resize(count);
    return path;
}

static std::wstring StoreFullPath(const std::wstring &name)
{
    if (name.empty() || name.find(L'\0') != std::wstring::npos) return std::wstring();
    std::wstring path(32768, L'\0');
    DWORD count = GetFullPathNameW(name.c_str(), (DWORD)path.size(), &path[0], NULL);
    if (!count || count >= path.size()) return std::wstring();
    path.resize(count);
    for (size_t index = 0; index < path.size(); ++index)
        if (path[index] == L'/') path[index] = L'\\';
    return path;
}

static std::wstring StorePathKey(const std::wstring &name)
{
    std::wstring path = StoreFullPath(name);
    if (path.empty()) return path;
    std::wstring longName(32768, L'\0');
    DWORD count = GetLongPathNameW(path.c_str(), &longName[0], (DWORD)longName.size());
    if (count && count < longName.size()) { longName.resize(count); path.swap(longName); }
    int length = LCMapStringW(LOCALE_INVARIANT, LCMAP_UPPERCASE, path.c_str(), (int)path.size(), NULL, 0);
    if (length <= 0) return std::wstring();
    std::wstring key(length, L'\0');
    if (LCMapStringW(LOCALE_INVARIANT, LCMAP_UPPERCASE, path.c_str(), (int)path.size(),
                     &key[0], length) != length) return std::wstring();
    if (key.compare(0, 8, L"\\\\?\\UNC\\") == 0) return L"\\\\" + key.substr(8);
    if (key.compare(0, 4, L"\\\\?\\") == 0 && key.size() > 5 && key[5] == L':') return key.substr(4);
    return key;
}

enum class StoreEntry { Missing, File, Error };

static StoreEntry InspectStore(const std::wstring &path, DWORD &attributes)
{
    attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return GetLastError() == ERROR_FILE_NOT_FOUND ? StoreEntry::Missing : StoreEntry::Error;
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) ? StoreEntry::Error : StoreEntry::File;
}

static bool StoreWriteExact(HANDLE file, const char *buffer, size_t remaining)
{
    while (remaining) {
        DWORD count = remaining > kStoreChunk ? kStoreChunk : (DWORD)remaining;
        DWORD written = 0;
        if (!WriteFile(file, buffer, count, &written, NULL) || !written) return false;
        buffer += written;
        remaining -= written;
    }
    return true;
}

struct StoreTemp {
    StoreHandle file;
    std::wstring name;
    ~StoreTemp() {
        file.Close();
        if (!name.empty()) DeleteFileW(name.c_str());
    }
    bool Open(const std::wstring &target, bool probe = false) {
        static volatile LONG sequence = 0;
        size_t slash = target.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return false;
        std::wstring prefix = target.substr(0, slash + 1) + L".~cxh-" + IntToW((int)GetCurrentProcessId()) + L"-";
        for (unsigned attempt = 0; attempt < 128; ++attempt) {
            std::wstring candidate = prefix + IntToW((int)InterlockedIncrement(&sequence)) + L".tmp";
            if (lstrcmpiW(candidate.c_str(), target.c_str()) == 0) continue;
            file.value = CreateFileW(candidate.c_str(), GENERIC_WRITE | FILE_READ_ATTRIBUTES | (probe ? DELETE : 0),
                                     0, NULL, CREATE_NEW, probe ? FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE
                                                                : FILE_ATTRIBUTE_NORMAL, NULL);
            if (file.value != INVALID_HANDLE_VALUE) {
                if (!probe) name.swap(candidate);
                return true;
            }
            DWORD error = GetLastError();
            if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) break;
        }
        return false;
    }
    bool Seal(ULONGLONG expected) {
        LARGE_INTEGER size;
        bool ok = GetFileSizeEx(file.value, &size) && (ULONGLONG)size.QuadPart == expected && FlushFileBuffers(file.value);
        return file.Close() && ok;
    }
    bool Publish(const std::wstring &target, bool replace, bool clearTargetReadOnly = false) {
        if (clearTargetReadOnly && replace) {
            DWORD attrs = GetFileAttributesW(target.c_str());
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY))
                SetFileAttributesW(target.c_str(), attrs & ~FILE_ATTRIBUTE_READONLY);
        }
        const DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (MoveFileExW(name.c_str(), target.c_str(), flags)) {
                name.clear();
                return true;
            }
            DWORD err = GetLastError();
            if (err != ERROR_SHARING_VIOLATION && err != ERROR_ACCESS_DENIED) break;
            Sleep(20);
        }
        return false;
    }
};

static bool StageText(StoreTemp &temp, const std::wstring &target, const std::string &bytes)
{
    return temp.Open(target) && StoreWriteExact(temp.file.value, bytes.data(), bytes.size()) && temp.Seal(bytes.size());
}

static bool LockStoreWriter(const std::wstring &path, StoreHandle &lock)
{
    std::wstring name = path + L".lock";
    for (int attempt = 0; attempt < 6; ++attempt) {
        lock.value = CreateFileW(name.c_str(), GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW,
                                 FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        if (lock.value != INVALID_HANDLE_VALUE) return true;
        DWORD error = GetLastError();
        if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) {
            lock.value = CreateFileW(name.c_str(), GENERIC_WRITE | DELETE, 0, NULL, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
            if (lock.value != INVALID_HANDLE_VALUE) return true;
            lock.value = CreateFileW(name.c_str(), GENERIC_READ, 0, NULL, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL, NULL);
            if (lock.value != INVALID_HANDLE_VALUE) return true;
            error = GetLastError();
        }
        if (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED) break;
        Sleep(20);
    }
    return false;
}

static std::wstring g_verifiedPath;
static std::string g_verifiedImage;

static bool DecodeStore(const std::string &raw, AppData &decoded, bool &needsSave)
{
    std::string text = ToUtf8Text(raw);
    if (text.empty() || text.find('\0') != std::string::npos ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), (int)text.size(), NULL, 0)) return false;
    bool previousDirty = g_dataDirty;
    std::swap(g_data, decoded);
    g_dataDirty = false;
    bool valid = ParseUtf8(text);
    if (valid) MigrateInsertPeriod0();
    needsSave = g_dataDirty;
    std::swap(g_data, decoded);
    g_dataDirty = previousDirty;
    return valid;
}

static bool AdoptDiskImage(const std::wstring &path, std::string &raw, AppData &decoded, bool needsSave)
{
    g_data = std::move(decoded);
    g_verifiedPath = path;
    g_verifiedImage.swap(raw);
    g_dataFromFile = true;
    g_dataDirty = needsSave;
    g_lastDataError.clear();
    RecordLoadedStamp(path);
    Data_ResetDraws();
    return !needsSave || Data_Save();
}

static bool ReadStoreSnapshot(const std::wstring &module, std::string &image, InlineKind *kindOut = NULL);
static bool SaveInlineToExe();

bool Data_Load()
{
    if (g_embeddedMode) {
        const std::wstring target = g_exePath.empty() ? StoreModulePath() : g_exePath;
        std::string image;
        InlineKind kind = InlineKind::None;
        if (target.empty() || !ReadStoreSnapshot(target, image, &kind) || image.empty()) {
            g_lastDataError = L"无法从当前固化版/固定版 exe 读取内嵌数据";
            return false;
        }
        AppData decoded{};
        bool needsSave = false;
        if (!DecodeStore(image, decoded, needsSave)) return false;
        const bool locked = g_superLocked || (kind == InlineKind::LockedV2);
        g_data = std::move(decoded);
        g_superLocked = locked;
        if (locked) {
            if (g_lockedSuperUser.empty()) g_lockedSuperUser = g_data.superUser;
            if (g_lockedSuperPass.empty()) g_lockedSuperPass = g_data.superPass;
            g_data.superUser = g_lockedSuperUser;
            g_data.superPass = g_lockedSuperPass;
        }
        Data_Normalize();
        g_dataFromFile = false;
        g_dataDirty = false;
        g_lastDataError.clear();
        Data_ResetDraws();
        return true;
    }
    const std::wstring path = StoreFullPath(g_dataPath);
    std::string raw;
    AppData decoded{};
    bool needsSave = false;
    if (path.empty()) {
        g_lastDataError = L"数据文件路径无效";
        return false;
    }
    if (!ReadWholeFile(path, raw)) {
        g_lastDataError = L"无法读取数据文件（可能被独占占用或无读取权限）";
        return false;
    }
    if (!DecodeStore(raw, decoded, needsSave)) return false;
    return AdoptDiskImage(path, raw, decoded, needsSave);
}

bool Data_ReloadIfChanged()
{
    if (g_embeddedMode || g_dataPath.empty() || g_dataDirty || g_adminOpen) return false;
    FILETIME mtime = {};
    DWORD szLow = 0, szHigh = 0;
    if (!QueryFileStamp(g_dataPath, mtime, szLow, szHigh)) return false;
    if (g_hasLoadedStamp &&
        CompareFileTime(&mtime, &g_loadedWriteTime) == 0 &&
        szLow == g_loadedFileSizeLow && szHigh == g_loadedFileSizeHigh)
        return false;
    if (g_hasFailedStamp &&
        CompareFileTime(&mtime, &g_failedWriteTime) == 0 &&
        szLow == g_failedFileSizeLow && szHigh == g_failedFileSizeHigh)
        return false;
    if (Data_Load()) return true;
    g_failedWriteTime = mtime;
    g_failedFileSizeLow = szLow;
    g_failedFileSizeHigh = szHigh;
    g_hasFailedStamp = true;
    return false;
}

static bool WriteActiveStore(bool createOnly)
{
    g_lastDataError.clear();
    if (g_embeddedMode) return SaveInlineToExe();
    const std::wstring path = StoreFullPath(g_dataPath);
    StoreHandle lock;
    if (path.empty() || !LockStoreWriter(path, lock)) {
        g_lastDataError = L"无法获取文件写入锁（目录不可写或被安全软件拦截）";
        return false;
    }
    DWORD attributes;
    StoreEntry entry = InspectStore(path, attributes);
    if (entry == StoreEntry::Error) {
        g_lastDataError = L"数据文件路径异常（同名目录或无法访问）";
        return false;
    }
    bool exists = (entry == StoreEntry::File);
    bool tracked = (path == g_verifiedPath);
    std::string previous;
    if (exists) {
        if (createOnly || (attributes & FILE_ATTRIBUTE_READONLY)) {
            g_lastDataError = L"数据文件为只读属性或已存在";
            return false;
        }
        if (!ReadStoreFile(path, previous, GENERIC_READ)) {
            g_lastDataError = L"数据文件正被其他程序独占打开";
            return false;
        }
        if (!tracked || previous != g_verifiedImage) {
            AppData checked{};
            bool needsSave = false;
            if (!DecodeStore(previous, checked, needsSave)) {
                g_lastDataError = L"磁盘上的原数据文件格式已损坏，已阻止覆盖以防数据丢失";
                return false;
            }
        }
    }

    Data_Normalize();
    std::string next = SerializeUtf8();
    if (next.empty() || next.size() > kStoreLimit - 3) {
        g_lastDataError = L"数据序列化为空或超出大小上限";
        return false;
    }
    next.insert(0, "\xEF\xBB\xBF", 3);
    if (!exists || previous != next) {
        StoreTemp fresh;
        if (!StageText(fresh, path, next)) {
            g_lastDataError = L"无法在数据目录创建临时文件（请检查目录写权限）";
            return false;
        }
        if (exists) {
            std::wstring backupPath = path + L".bak";
            StoreTemp backup;
            if (!StageText(backup, backupPath, previous) || !backup.Publish(backupPath, true, true)) {
                g_lastDataError = L"无法写入 .bak 备份文件（请检查备份文件是否被占用）";
                return false;
            }
        }
        if (!fresh.Publish(path, exists)) {
            g_lastDataError = L"替换数据文件失败（可能被其他程序或安全软件占用）";
            return false;
        }
    }
    g_verifiedPath = path;
    g_verifiedImage.swap(next);
    g_lastDataError.clear();
    RecordLoadedStamp(path);
    return true;
}

static bool SaveActiveStore(bool createOnly)
{
    bool saved = WriteActiveStore(createOnly);
    g_dataDirty = !saved;
    return saved;
}

bool Data_Save()
{
    return SaveActiveStore(false);
}

/* ---------------- 开机自动启动 ---------------- */
static const wchar_t *kAutoRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t *kAutoRunVal = L"抽学号浮窗-课表加权版";

static bool StoreAbsolutePath(const std::wstring &path)
{
    const wchar_t *separators = L"\\/";
    return (path.size() >= 3 && path[1] == L':' && path.find_first_of(separators, 2) == 2) ||
           (path.size() >= 2 && path.find_first_of(separators) == 0 && path.find_first_of(separators, 1) == 1);
}

static bool RunCommandMatches(const std::wstring &value, const std::wstring &selfKey)
{
    std::wstring command = TrimW(value);
    if (command.empty()) return false;
    if (command[0] == L'"') {
        size_t end = command.find(L'"', 1);
        if (end == std::wstring::npos || (end + 1 < command.size() && command[end + 1] != L' ' && command[end + 1] != L'\t'))
            return false;
        std::wstring target = command.substr(1, end - 1);
        return StoreAbsolutePath(target) && StorePathKey(target) == selfKey;
    }
    if (!StoreAbsolutePath(command)) return false;
    std::wstring resolved(32768, L'\0');
    size_t word = 0;
    while (word != std::wstring::npos) {
        size_t end = command.find_first_of(L" \t", word);
        std::wstring prefix = command.substr(0, end);
        DWORD count = SearchPathW(NULL, prefix.c_str(), L".exe", (DWORD)resolved.size(), &resolved[0], NULL);
        if (count && count < resolved.size()) { resolved.resize(count); return StorePathKey(resolved) == selfKey; }
        if (end == std::wstring::npos) break;
        word = command.find_first_not_of(L" \t", end);
    }
    return false;
}

static LONG QueryRunOwner(HKEY key, bool &ours)
{
    ours = false;
    std::wstring value(32768, L'\0');
    DWORD type = 0, bytes = (DWORD)(value.size() * sizeof(wchar_t));
    LONG result = RegQueryValueExW(key, kAutoRunVal, NULL, &type, (BYTE *)&value[0], &bytes);
    if (result != ERROR_SUCCESS) return result;
    if (type != REG_SZ && type != REG_EXPAND_SZ) return ERROR_SUCCESS;
    if (bytes % sizeof(wchar_t)) return ERROR_INVALID_DATA;
    value.resize(bytes / sizeof(wchar_t));
    while (!value.empty() && value.back() == L'\0') value.pop_back();
    if (value.find(L'\0') != std::wstring::npos) return ERROR_INVALID_DATA;
    if (type == REG_EXPAND_SZ) {
        std::wstring expanded(32768, L'\0');
        DWORD count = ExpandEnvironmentStringsW(value.c_str(), &expanded[0], (DWORD)expanded.size());
        if (!count || count > expanded.size()) return ERROR_INVALID_DATA;
        expanded.resize(count - 1);
        value.swap(expanded);
    }
    std::wstring selfKey = StorePathKey(StoreModulePath());
    if (selfKey.empty()) return ERROR_INVALID_DATA;
    ours = RunCommandMatches(value, selfKey);
    return ERROR_SUCCESS;
}

bool Data_AutoStartSet(bool on)
{
    HKEY key;
    if (on) {
        std::wstring module = StoreModulePath();
        if (module.empty()) return false;
        std::wstring command = L"\"" + module + L"\"";
        LONG result = RegCreateKeyExW(HKEY_CURRENT_USER, kAutoRunKey, 0, NULL, REG_OPTION_NON_VOLATILE,
                                      KEY_SET_VALUE, NULL, &key, NULL);
        if (result != ERROR_SUCCESS) return false;
        result = RegSetValueExW(key, kAutoRunVal, 0, REG_SZ, (const BYTE *)command.c_str(),
                                (DWORD)((command.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
        return result == ERROR_SUCCESS;
    }
    LONG result = RegOpenKeyExW(HKEY_CURRENT_USER, kAutoRunKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) return true;
    if (result != ERROR_SUCCESS) return false;
    bool ours = false;
    result = QueryRunOwner(key, ours);
    if (result == ERROR_SUCCESS && ours) result = RegDeleteValueW(key, kAutoRunVal);
    RegCloseKey(key);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
}

bool Data_AutoStartIsOn()
{
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAutoRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return false;
    bool ours = false;
    LONG result = QueryRunOwner(key, ours);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && ours;
}

/* ---------------- 使用偏好：按科目收起 ---------------- */
bool SubjectIsHidden(const std::wstring &s)
{
    return g_data.hiddenSubjects.find(s) != g_data.hiddenSubjects.end();
}

void SubjectSetHidden(const std::wstring &s, bool hidden, bool save)
{
    if (s.empty()) return;
    bool changed = hidden ? g_data.hiddenSubjects.insert(s).second : g_data.hiddenSubjects.erase(s) != 0;
    if (changed) g_dataDirty = true;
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
    StoreTemp probe;
    return probe.Open(JoinPath(dir, L"chouxuehao-data.txt"), true) && probe.file.Close();
}

static bool EnsureStoreDirectory(const std::wstring &dir)
{
    DWORD attributes = GetFileAttributesW(dir.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (CreateDirectoryW(dir.c_str(), NULL)) return true;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    attributes = GetFileAttributesW(dir.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool StoreSeek(HANDLE file, LONGLONG offset)
{
    LARGE_INTEGER position;
    position.QuadPart = offset;
    return SetFilePointerEx(file, position, NULL, FILE_BEGIN) != FALSE;
}

static bool MatchMagic(const char *buf, const char *magic)
{
    for (size_t i = 0; i < 8; ++i)
        if (buf[i] != magic[i]) return false;
    return true;
}

static bool StoreImageLayout(HANDLE file, LONGLONG &baseBytes, DWORD &snapshotBytes, InlineKind *kindOut = NULL)
{
    if (kindOut) *kindOut = InlineKind::None;
    LARGE_INTEGER size;
    char trailer[12];
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 12 || !StoreSeek(file, size.QuadPart - 12) ||
        !StoreReadExact(file, trailer, sizeof(trailer))) return false;
    baseBytes = size.QuadPart;
    snapshotBytes = 0;
    InlineKind kind = InlineKind::None;
    if (MatchMagic(trailer + 4, kMagicV1))         kind = InlineKind::LegacyV1;
    else if (MatchMagic(trailer + 4, kMagicV2))    kind = InlineKind::EmbeddedV2;
    else if (MatchMagic(trailer + 4, kMagicLock2)) kind = InlineKind::LockedV2;
    else return true;

    DWORD length = 0;
    for (unsigned index = 0; index < 4; ++index) length |= (DWORD)(unsigned char)trailer[index] << (8 * index);
    if (!length || length > kStoreLimit || (LONGLONG)length + 12 >= baseBytes) return false;
    baseBytes -= length + 12;
    snapshotBytes = length;
    if (kindOut) *kindOut = kind;
    return true;
}

static bool ReadStoreSnapshot(const std::wstring &module, std::string &image, InlineKind *kindOut)
{
    image.clear();
    if (kindOut) *kindOut = InlineKind::None;
    StoreHandle input(CreateFileW(module.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL));
    LONGLONG baseBytes;
    DWORD length;
    InlineKind kind = InlineKind::None;
    if (input.value == INVALID_HANDLE_VALUE || !StoreImageLayout(input.value, baseBytes, length, &kind)) return false;
    image.resize(length);
    bool ok = !length || (StoreSeek(input.value, baseBytes) && StoreReadExact(input.value, &image[0], length));
    if (!input.Close() || !ok) { image.clear(); return false; }
    if (kind == InlineKind::EmbeddedV2 || kind == InlineKind::LockedV2) {
        TransformInlinePayload(image);
    }
    if (kindOut) *kindOut = kind;
    return true;
}

static bool HashSiblingDeployment(HCRYPTHASH hash, HANDLE module)
{
    LONGLONG offset;
    DWORD length;
    LARGE_INTEGER remaining;
    if (StoreImageLayout(module, offset, length)) remaining.QuadPart = length;
    else {
        offset = 0;
        if (!GetFileSizeEx(module, &remaining) || remaining.QuadPart <= 0) return false;
    }
    if (!CryptHashData(hash, (const BYTE *)&remaining.QuadPart, sizeof(remaining.QuadPart), 0) || !StoreSeek(module, offset))
        return false;
    char chunk[kStoreChunk];
    while (remaining.QuadPart > 0) {
        DWORD count = remaining.QuadPart > kStoreChunk ? kStoreChunk : (DWORD)remaining.QuadPart;
        if (!StoreReadExact(module, chunk, count) || !CryptHashData(hash, (const BYTE *)chunk, count, 0)) return false;
        remaining.QuadPart -= count;
    }
    return true;
}

static std::wstring FallbackDeploymentHash(const std::wstring &path, DWORD volumeSerial, BYTE kind)
{
    unsigned long long h = 14695981039346656037ULL;
    auto mix = [&](const void *ptr, size_t len) {
        const unsigned char *p = (const unsigned char *)ptr;
        for (size_t i = 0; i < len; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
    };
    mix(path.c_str(), path.size() * sizeof(wchar_t));
    mix(&volumeSerial, sizeof(volumeSerial));
    mix(&kind, sizeof(kind));
    static const wchar_t digits[] = L"0123456789abcdef";
    std::wstring id;
    for (int shift = 60; shift >= 0; shift -= 4) id += digits[(h >> shift) & 15];
    return id;
}

static bool DeploymentId(const std::wstring &module, bool sibling, const std::string &image, std::wstring &id)
{
    std::wstring path = StorePathKey(module);
    if (path.empty()) return false;
    StoreHandle input(CreateFileW(module.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL));
    BY_HANDLE_FILE_INFORMATION info = {};
    const bool hasFile = input.value != INVALID_HANDLE_VALUE && GetFileInformationByHandle(input.value, &info);
    BYTE kind = sibling ? 2 : (image.empty() ? 0 : 1);

    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    if (hasFile && CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
        BYTE digest[32];
        DWORD size = sizeof(digest);
        bool ok = CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) &&
                  CryptHashData(hash, (const BYTE *)path.c_str(), (DWORD)((path.size() + 1) * sizeof(wchar_t)), 0) &&
                  CryptHashData(hash, (const BYTE *)&info.dwVolumeSerialNumber, sizeof(info.dwVolumeSerialNumber), 0) &&
                  CryptHashData(hash, &kind, sizeof(kind), 0) && (!sibling || HashSiblingDeployment(hash, input.value)) &&
                  (image.empty() || CryptHashData(hash, (const BYTE *)image.data(), (DWORD)image.size(), 0)) &&
                  CryptGetHashParam(hash, HP_HASHVAL, digest, &size, 0) && size == sizeof(digest);
        if (hash) CryptDestroyHash(hash);
        CryptReleaseContext(provider, 0);
        if (ok) {
            static const wchar_t digits[] = L"0123456789abcdef";
            id.clear();
            for (DWORD index = 0; index < size; ++index) {
                id += digits[digest[index] >> 4];
                id += digits[digest[index] & 15];
            }
            return true;
        }
    }
    id = FallbackDeploymentHash(path, info.dwVolumeSerialNumber, kind);
    return true;
}

static bool WritableCache(const std::wstring &module, bool sibling, const std::string &image, std::wstring &dir)
{
    std::wstring profile(32768, L'\0');
    DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", &profile[0], (DWORD)profile.size());
    if (count && count < profile.size()) {
        profile.resize(count);
    } else {
        count = GetTempPathW((DWORD)profile.size(), &profile[0]);
        if (!count || count >= profile.size()) return false;
        profile.resize(count);
    }
    if (!StoreAbsolutePath(profile)) return false;
    profile = StoreFullPath(profile);
    std::wstring id;
    if (profile.empty() || !DeploymentId(module, sibling, image, id)) return false;
    std::wstring base = JoinPath(profile, L"ChouXuehao");
    dir = JoinPath(base, id);
    return EnsureStoreDirectory(base) && EnsureStoreDirectory(dir) && DirWritable(dir);
}

bool Data_Bootstrap(const std::wstring &directory)
{
    g_dataPath.clear();
    g_verifiedPath.clear();
    g_verifiedImage.clear();
    g_lastDataError.clear();
    g_embeddedMode = false;
    g_superLocked = false;
    g_selfMovedToBak = false;
    g_exePath.clear();
    g_lockedSuperUser.clear();
    g_lockedSuperPass.clear();
    g_hasLoadedStamp = false;
    g_hasFailedStamp = false;

    const bool isolated = !directory.empty();
    std::wstring module, dir;
    if (isolated) {
        dir = StoreFullPath(directory);
        if (dir.empty() || !EnsureStoreDirectory(dir)) {
            g_lastDataError = L"无法创建或访问指定数据目录";
            return false;
        }
    } else {
        module = StoreModulePath();
        size_t slash = module.find_last_of(L"\\/");
        if (slash == std::wstring::npos) {
            g_lastDataError = L"无法获取程序所在目录";
            return false;
        }
        dir = module.substr(0, slash + 1);

        /* 优先检测自身是否携带内嵌快照（固化版 / 固定版）：
           固化版与固定版始终以单 exe 运行并直接写回自身（顶多生成 .bak），绝不生成明文 txt */
        std::string inlineImage;
        InlineKind inlineKind = InlineKind::None;
        if (ReadStoreSnapshot(module, inlineImage, &inlineKind) && !inlineImage.empty()) {
            AppData decoded{};
            bool needsSave = false;
            if (!DecodeStore(inlineImage, decoded, needsSave)) return false;
            const bool locked = (inlineKind == InlineKind::LockedV2);
            g_data = std::move(decoded);
            g_embeddedMode = true;
            g_superLocked = locked;
            if (locked) {
                g_lockedSuperUser = g_data.superUser;
                g_lockedSuperPass = g_data.superPass;
            }
            Data_Normalize();
            g_exePath = module;
            g_dataPath = module;
            g_dataFromFile = false;
            g_dataDirty = needsSave;
            Data_ResetDraws();
            if (needsSave) {
                /* 兼容旧快照自动补齐早读节次后尝试写回自身；若目录只读也不阻断启动 */
                (void)SaveInlineToExe();
                g_dataDirty = false;
            }
            return true;
        }
    }

    const std::wstring filename = L"chouxuehao-data.txt";
    const std::wstring source = JoinPath(dir, filename);
    DWORD attributes;
    StoreEntry entry = InspectStore(source, attributes);
    if (entry == StoreEntry::Error) {
        g_lastDataError = L"数据文件路径不可访问或与同名文件夹冲突";
        return false;
    }
    bool sibling = (entry == StoreEntry::File);
    bool local = (!sibling || !(attributes & FILE_ATTRIBUTE_READONLY)) && DirWritable(dir);
    if (!local && isolated) {
        g_lastDataError = L"数据目录不可写或数据文件为只读";
        return false;
    }
    if (local && sibling) { g_dataPath = source; return Data_Load(); }

    std::string image;
    if (sibling) {
        if (!ReadWholeFile(source, image)) {
            g_lastDataError = L"无法读取同目录数据文件（可能被占用）";
            return false;
        }
    }
    AppData decoded{};
    bool needsSave = false;
    if (sibling && !DecodeStore(image, decoded, needsSave)) return false;

    auto tryCache = [&](std::wstring &destOut) -> int {
        std::wstring cache;
        if (!WritableCache(module, sibling, image, cache)) return -1;
        destOut = JoinPath(cache, filename);
        DWORD cattrs;
        StoreEntry cached = InspectStore(destOut, cattrs);
        if (cached == StoreEntry::Error) return -1;
        if (cached == StoreEntry::File) {
            if (cattrs & FILE_ATTRIBUTE_READONLY) return -1;
            g_dataPath = destOut;
            return Data_Load() ? 1 : -1;
        }
        return 0;
    };

    std::wstring destination = source;
    if (!local) {
        int st = tryCache(destination);
        if (st == 1) return true;
        if (st < 0) {
            if (sibling || isolated) return false;
            Data_SeedDefaults(decoded);
            g_data = std::move(decoded);
            g_dataPath = source;
            g_dataFromFile = false;
            g_dataDirty = true;
            Data_ResetDraws();
            return true;
        }
    }
    if (sibling) {
        StoreTemp copy;
        if (!StageText(copy, destination, image) || !copy.Publish(destination, false)) return false;
        g_dataPath = destination;
        return AdoptDiskImage(destination, image, decoded, needsSave);
    }
    Data_SeedDefaults(decoded);
    g_data = std::move(decoded);
    g_dataPath = destination;
    g_dataFromFile = false;
    g_dataDirty = true;
    Data_ResetDraws();
    if (SaveActiveStore(true)) return true;

    /* 首次在程序目录写出失败时，自动降级到缓存目录或纯内存启动，不再直接闪退 */
    if (!isolated && local) {
        std::wstring cacheDest;
        int st = tryCache(cacheDest);
        if (st == 1) return true;
        if (st == 0) {
            g_dataPath = cacheDest;
            if (SaveActiveStore(true)) return true;
        }
        g_dataPath = source;
        g_dataDirty = true;
        return true;
    }
    return false;
}

/* =====================================================================
   8) 内嵌数据（固化版 / 固定版：单 exe 自更新，不生成 txt，顶多保留 .bak）
   ===================================================================== */
static bool WriteExeWithInlineData(const std::wstring &sourceExe, const std::wstring &destTempTarget,
                                   bool lockSuper, StoreTemp &output, std::wstring &err)
{
    if (g_superLocked) {
        lockSuper = true;
        if (!g_lockedSuperUser.empty() && !g_lockedSuperPass.empty()) {
            g_data.superUser = g_lockedSuperUser;
            g_data.superPass = g_lockedSuperPass;
        }
    }
    Data_Normalize();

    StoreHandle input(CreateFileW(sourceExe.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL));
    LONGLONG baseBytes = 0;
    DWORD oldLength = 0;
    if (input.value == INVALID_HANDLE_VALUE || !StoreImageLayout(input.value, baseBytes, oldLength) || !StoreSeek(input.value, 0)) {
        err = L"无法完整读取程序或原有快照";
        return false;
    }
    std::string body = SerializeUtf8();
    if (body.empty() || body.size() > kStoreLimit - 3) {
        err = L"快照为空或超过大小限制";
        return false;
    }
    TransformInlinePayload(body);

    const char *magic = lockSuper ? kMagicLock2 : kMagicV2;
    char trailer[12];
    DWORD length = (DWORD)body.size();
    for (unsigned index = 0; index < 4; ++index) trailer[index] = (char)((length >> (8 * index)) & 0xff);
    for (size_t index = 0; index < 8; ++index) trailer[4 + index] = magic[index];

    if (!output.Open(destTempTarget)) {
        err = L"无法在目标目录创建临时文件（请检查目录写权限）";
        return false;
    }
    char chunk[kStoreChunk];
    LONGLONG remaining = baseBytes;
    while (remaining > 0) {
        DWORD count = remaining > kStoreChunk ? kStoreChunk : (DWORD)remaining;
        if (!StoreReadExact(input.value, chunk, count) || !StoreWriteExact(output.file.value, chunk, count)) {
            err = L"复制程序本体失败，目标文件未替换";
            return false;
        }
        remaining -= count;
    }
    if (!StoreWriteExact(output.file.value, body.data(), body.size()) ||
        !StoreWriteExact(output.file.value, trailer, sizeof(trailer)) ||
        !output.Seal((ULONGLONG)baseBytes + body.size() + sizeof(trailer)) ||
        !input.Close()) {
        err = L"快照未能完整写入，目标文件未替换";
        return false;
    }
    return true;
}

static bool SaveInlineToExe()
{
    const std::wstring target = g_exePath.empty() ? StoreModulePath() : g_exePath;
    if (target.empty()) {
        g_lastDataError = L"无法确定当前程序路径";
        return false;
    }
    StoreHandle lock;
    if (!LockStoreWriter(target, lock)) {
        g_lastDataError = L"无法获取写入锁（请检查程序所在目录写权限）";
        return false;
    }

    const std::wstring backupPath = target + L".bak";
    const std::wstring sourceExe = FileExists(target) ? target : backupPath;
    StoreTemp fresh;
    std::wstring err;
    if (!WriteExeWithInlineData(sourceExe, target, g_superLocked, fresh, err)) {
        g_lastDataError = err;
        return false;
    }

    if (!g_selfMovedToBak) {
        /* Windows 允许重命名正在运行的 exe：先将当前运行镜像移至 .bak，再将新版 exe 落位到原路径 */
        DWORD bakAttrs = GetFileAttributesW(backupPath.c_str());
        if (bakAttrs != INVALID_FILE_ATTRIBUTES && (bakAttrs & FILE_ATTRIBUTE_READONLY))
            SetFileAttributesW(backupPath.c_str(), bakAttrs & ~FILE_ATTRIBUTE_READONLY);
        bool movedSelf = false;
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (MoveFileExW(target.c_str(), backupPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
                movedSelf = true;
                break;
            }
            DWORD e = GetLastError();
            if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED) break;
            Sleep(20);
        }
        if (!movedSelf) {
            g_lastDataError = L"无法将运行中的固化版备份为 .bak（可能目录不可写或被安全软件拦截）";
            return false;
        }
        if (!fresh.Publish(target, false)) {
            /* 落位失败时立即回滚，保证原 exe 完好无损 */
            MoveFileExW(backupPath.c_str(), target.c_str(), 0);
            g_lastDataError = L"无法将更新后的固化版写入原路径，已回滚原程序";
            return false;
        }
        g_selfMovedToBak = true;
    } else {
        /* 本次运行已完成过自迁移：运行镜像已在 .bak 中，原 exe 路径可直接安全覆盖 */
        if (!fresh.Publish(target, true, true)) {
            g_lastDataError = L"无法更新固化版 exe（可能被安全软件暂时占用）";
            return false;
        }
    }

    g_lastDataError.clear();
    return true;
}

bool Embed_ReadInline(std::vector<char> &out)
{
    out.clear();
    const std::wstring target = g_exePath.empty() ? StoreModulePath() : g_exePath;
    if (target.empty()) return false;
    std::string text;
    InlineKind kind = InlineKind::None;
    if (!ReadStoreSnapshot(target, text, &kind) || text.empty()) return false;
    out.assign(text.begin(), text.end());
    return true;
}

bool Embed_ExportWithData(const std::wstring &outPath, std::wstring &err, bool lockSuper)
{
    err.clear();
    const std::wstring module = g_exePath.empty() ? StoreModulePath() : g_exePath;
    const std::wstring destination = StoreFullPath(outPath);
    const std::wstring selfKey = StorePathKey(module);
    const std::wstring bakKey  = StorePathKey(module + L".bak");
    const std::wstring targetKey = StorePathKey(destination);
    if (selfKey.empty() || targetKey.empty()) { err = L"无法确定导出路径"; return false; }
    if (selfKey == targetKey || (!bakKey.empty() && bakKey == targetKey)) {
        err = L"不能覆盖正在运行的程序或其备份";
        return false;
    }

    const std::wstring sourceExe = FileExists(module) ? module : (module + L".bak");
    StoreTemp output;
    if (!WriteExeWithInlineData(sourceExe, destination, lockSuper || g_superLocked, output, err))
        return false;
    if (!output.Publish(destination, true, true)) {
        err = L"无法替换目标文件，请检查权限或占用情况";
        return false;
    }
    return true;
}
