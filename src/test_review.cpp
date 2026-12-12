#include "test_scratch.h"
#include <set>
#include <stdio.h>

#define REQUIRE(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); return false; } } while (false)

static bool SameBytes(const std::wstring &path, const std::string &expected)
{
    std::string actual;
    return TestReadBytes(path, actual) && actual == expected;
}

static bool DrawCases()
{
    TestScratch scratch;
    REQUIRE(scratch.bootstrap());
    const std::wstring subject = L"数学";
    REQUIRE(Data_DrawPool().empty() && DrawStudent(subject) <= 0);
    REQUIRE(Data_UpdateSection(L"students", L"1 2 3 4"));
    const std::wstring weights = L"数学 1 0.004\n数学 2 100\n数学 4 0";
    REQUIRE(Data_UpdateSection(L"weights", weights));
    Data_ResetDraws();
    const std::set<int> eligible{1, 2, 3};
    std::set<int> external;
    for (int mode = 0; mode < 2; ++mode) {
        for (int round = 0; round < 3; ++round) {
            std::set<int> seen;
            for (size_t pick = 0; pick < eligible.size(); ++pick) {
                int sid = DrawStudent(subject, mode ? &external : NULL);
                REQUIRE(eligible.count(sid) && seen.insert(sid).second);
                if (mode && seen.size() < eligible.size()) REQUIRE(external == seen);
                if (!mode && round == 0 && pick == 0)
                    REQUIRE(Data_UpdateSection(L"weights", weights + L"\n语文 4 2"));
            }
            REQUIRE(seen == eligible);
        }
    }
    Data_BumpWrong(subject, 2);
    REQUIRE(SubjectWeight(subject, 2) == 100.0);
    g_data.weights[subject][2] = 37.125;
    Data_BumpWrong(subject, 2);
    REQUIRE(SubjectWeight(subject, 2) >= 37.125 && SubjectWeight(subject, 2) <= 100.0);

    REQUIRE(Data_UpdateSection(L"weights", L"数学 4 0"));
    Data_ResetDraws();
    int guard = DrawStudent(subject), target = DrawStudent(subject);
    REQUIRE(eligible.count(guard) && eligible.count(target) && guard != target);
    Data_BumpWrong(subject, target);
    for (int sid : eligible) {
        if (sid != guard && sid != target) g_data.weights[subject][sid] = 0;
    }
    REQUIRE(DrawStudent(subject) == target);
    Data_BumpWrong(subject, target);
    REQUIRE(DrawStudent(subject) == target);
    Data_ResetDraws();
    std::set<int> afterReset;
    afterReset.insert(DrawStudent(subject));
    afterReset.insert(DrawStudent(subject));
    REQUIRE(afterReset.size() == 2 && afterReset.count(guard) && afterReset.count(target));
    REQUIRE(Data_UpdateSection(L"weights", L"数学 1 0\n数学 2 0\n数学 3 0\n数学 4 0"));
    external.clear();
    REQUIRE(DrawStudent(subject) <= 0 && DrawStudent(subject, &external) <= 0);
    return true;
}

static std::wstring Lesson(int day, int period)
{
    auto row = g_data.timetable.find(day);
    if (row == g_data.timetable.end()) return L"";
    auto cell = row->second.find(period);
    return cell == row->second.end() ? L"" : cell->second;
}

static bool SlotCases()
{
    TestScratch scratch;
    REQUIRE(scratch.bootstrap());
    const std::wstring early = L"0 07:30 08:00\n", first = L"1 08:00 08:45\n";
    const std::wstring second = L"2 08:55 09:40\n", third = L"3 10:00 10:45";
    REQUIRE(Data_UpdateSection(L"slots", early + first + third));
    REQUIRE(Data_UpdateSection(L"timetable", L"1 语文 数学 英语\n2 数学 - 语文"));
    REQUIRE(Data_UpdateSection(L"slots", early + first + second + third));
    REQUIRE(Lesson(1, 0) == L"语文" && Lesson(1, 1) == L"数学" && Lesson(1, 2).empty());
    REQUIRE(Lesson(1, 3) == L"英语" && Lesson(2, 2).empty() && Lesson(2, 3) == L"语文");
    REQUIRE(Data_UpdateSection(L"slots", early + second + third));
    REQUIRE(Lesson(1, 1).empty() && Lesson(1, 2).empty() && Lesson(1, 3) == L"英语");
    REQUIRE(Data_Save() && Data_Load());
    REQUIRE(Data_UpdateSection(L"slots", early + first + second + third));
    REQUIRE(Lesson(1, 1).empty() && Lesson(2, 3) == L"语文");
    const std::wstring slots = Data_SectionBody(L"slots");
    const auto timetable = g_data.timetable;
    const bool dirty = g_dataDirty;
    std::wstring error;
    REQUIRE(!Data_UpdateSection(L"slots", early + L"5 bad 11:45", &error));
    REQUIRE(!error.empty() && error.find(L"2") != std::wstring::npos);
    REQUIRE(Data_SectionBody(L"slots") == slots && g_data.timetable == timetable && g_dataDirty == dirty);
    return true;
}

static bool FieldCases()
{
    TestScratch scratch;
    REQUIRE(scratch.bootstrap());
    REQUIRE(Data_UpdateSection(L"students", L"1 2") && Data_Save());
    std::string disk;
    REQUIRE(TestReadBytes(g_dataPath, disk));
    double weight = -1;
    const wchar_t *invalid[] = {L"", L"  ", L"word", L"1x", L"1 2", L"-0.1", L"100.01", L"nan", L"inf", L"1e9999"};
    for (const wchar_t *input : invalid) REQUIRE(!Data_ParseWeight(input, weight));
    REQUIRE(Data_ParseWeight(L"0", weight) && weight == 0.0);
    REQUIRE(Data_ParseWeight(L"100", weight) && weight == 100.0);
    REQUIRE(Data_ParseWeight(L"0.004", weight) && weight == 0.004);
    REQUIRE(Data_UpdateSection(L"weights", L"数学 1 0.004\n数学 2 12.345703125"));
    std::wstring error;
    REQUIRE(!Data_UpdateSection(L"weights", L"数学 1 0\n数学 2 1garbage", &error));
    REQUIRE(!error.empty() && SubjectWeight(L"数学", 1) == 0.004 && SubjectWeight(L"数学", 2) == 12.345703125);

    const std::wstring name = L"样本 A, \"甲\"";
    REQUIRE(Data_UpdateSection(L"roster", L"学号,姓名\r\n\"1\",\"样本 A, \"\"甲\"\"\"\r\n\"2\",\"样本 B\""));
    REQUIRE(StudentName(1) == name && StudentName(2) == L"样本 B");
    const std::wstring body = Data_SectionBody(L"roster");
    REQUIRE(Data_UpdateSection(L"roster", L"1\t临时 别名\n2\t样本 B"));
    REQUIRE(StudentName(1) == L"临时 别名");
    REQUIRE(Data_UpdateSection(L"roster", body));
    const auto roster = g_data.roster;
    REQUIRE(StudentName(1) == name && StudentName(2) == L"样本 B");
    error.clear();
    REQUIRE(!Data_UpdateSection(L"roster", L"1,另一个样本\n\"2\",\"未闭合", &error));
    REQUIRE(!error.empty() && g_data.roster == roster);

    const wchar_t *teachers = L"testteacher teacher888 合成教师 数学";
    REQUIRE(Data_UpdateAccounts(L"testadmin", L"adminpass888", teachers, &error));
    const std::wstring accepted = Data_SectionBody(L"teachers");
    REQUIRE(g_data.teachers.size() == 1 && g_data.teachers.front().user == L"testteacher");
    const wchar_t *other = L"another pass888 临时教师 英语";
    struct BadAccount { const wchar_t *user, *pass, *body; };
    const BadAccount bad[] = {{L"bad user", L"newpass", other}, {L"newadmin", L"bad\tpass", other},
                              {L"newadmin", L"", other}, {L"newadmin", L"newpass", L"another pass888 临时教师 英语\ninvalid"}};
    for (const BadAccount &entry : bad) {
        error.clear();
        REQUIRE(!Data_UpdateAccounts(entry.user, entry.pass, entry.body, &error));
        REQUIRE(!error.empty() && g_data.superUser == L"testadmin" && g_data.superPass == L"adminpass888");
        REQUIRE(Data_SectionBody(L"teachers") == accepted);
    }
    REQUIRE(SameBytes(g_dataPath, disk));
    REQUIRE(Data_Save());
    g_data.weights.clear();
    g_data.roster.clear();
    g_data.teachers.clear();
    REQUIRE(Data_Load());
    REQUIRE(g_data.roster == roster && Data_SectionBody(L"teachers") == accepted);
    REQUIRE(g_data.superUser == L"testadmin" && g_data.superPass == L"adminpass888");
    REQUIRE(SubjectWeight(L"数学", 1) == 0.004 && SubjectWeight(L"数学", 2) == 12.345703125);
    return true;
}

static std::wstring DaySubject(const SYSTEMTIME &clock, int special, int key)
{
    int day = clock.wDayOfWeek ? clock.wDayOfWeek : 7;
    if (special && Data_LocalDateKey(clock) == key) day = special;
    return L"TestDay" + IntToW(day);
}

static bool MatchesDay(int special, int key)
{
    SYSTEMTIME before, after;
    GetLocalTime(&before);
    int period = -1;
    std::wstring actual = CurrentSubject(&period);
    GetLocalTime(&after);
    return period == 0 && (actual == DaySubject(before, special, key) || actual == DaySubject(after, special, key));
}

static bool DateCases()
{
    TestScratch scratch;
    REQUIRE(scratch.ready());
    SYSTEMTIME clock = {};
    clock.wYear = 2024; clock.wMonth = 2; clock.wDay = 29;
    REQUIRE(Data_LocalDateKey(clock) == 20240229);
    GetLocalTime(&clock);
    const int special = (clock.wDayOfWeek + 2) % 7 + 1;
    std::wstring fixture = L"[super]\nadmin testpass888\n[students]\n1\n[subjects]\n通用\n数学\n";
    for (int day = 1; day <= 7; ++day) fixture += L"TestDay" + IntToW(day) + L"\n";
    fixture += L"[slots]\n0 00:00 23:59\n[timetable]\n1 -\n[state]\nlocked 数学\nlast 数学\nspecial_day " + IntToW(special) + L"\n";
    REQUIRE(TestWriteBytes(scratch.file(L"chouxuehao-data.txt"), WToUtf8(fixture)) && scratch.bootstrap());
    REQUIRE(g_data.slots.size() == 1);
    g_data.slots.front().endMin = 24 * 60;
    int period = -1;
    REQUIRE(CurrentSubject(&period) == L"通用" && period == 0);
    for (int day = 1; day <= 7; ++day) g_data.timetable[day][0] = L"TestDay" + IntToW(day);
    REQUIRE(MatchesDay(0, 0));
    g_data.slots.front().endMin = 23 * 60 + 59;
    std::string old;
    REQUIRE(TestReadBytes(g_dataPath, old));
    SYSTEMTIME before, after;
    GetLocalTime(&before);
    Data_SetSpecialDay(special);
    GetLocalTime(&after);
    int key = g_data.specialDate;
    REQUIRE(g_data.specialDay == special && g_dataDirty && SameBytes(g_dataPath, old));
    REQUIRE(key == Data_LocalDateKey(before) || key == Data_LocalDateKey(after));
    REQUIRE(Data_Save());
    std::string saved;
    REQUIRE(TestReadBytes(g_dataPath, saved) && saved.find("special_date") != std::string::npos);
    g_data.specialDay = g_data.specialDate = 0;
    REQUIRE(Data_Load() && g_data.slots.size() == 1);
    g_data.slots.front().endMin = 24 * 60;
    REQUIRE(MatchesDay(special, key));
    g_data.specialDay = special;
    g_data.specialDate = key == 20010101 ? 20010102 : 20010101;
    REQUIRE(MatchesDay(0, 0));
    return true;
}

static bool StartupCases()
{
    TestScratch scratch;
    REQUIRE(scratch.bootstrap());
    const std::wstring path = scratch.file(L"chouxuehao-data.txt"), backupPath = path + L".bak";
    std::string primary, backup;
    REQUIRE(Data_UpdateSection(L"students", L"71") && Data_Save() && TestReadBytes(path, backup));
    REQUIRE(Data_UpdateSection(L"students", L"72") && Data_Save() && TestReadBytes(path, primary));
    REQUIRE(primary != backup && SameBytes(backupPath, backup));
    HANDLE locked = CreateFileW(path.c_str(), GENERIC_READ, 0, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    REQUIRE(locked != INVALID_HANDLE_VALUE);
    g_data.weights[L"数学"][72] = 3.5;
    g_dataDirty = false;
    bool saved = Data_Save();
    bool dirty = g_dataDirty;
    bool started = scratch.bootstrap();
    CloseHandle(locked);
    REQUIRE(!saved && dirty && !started);
    REQUIRE(SameBytes(path, primary) && SameBytes(backupPath, backup));
    const std::string broken[] = {"not a configuration\r\n", primary.substr(0, 2), ""};
    for (const std::string &bytes : broken) {
        REQUIRE(TestWriteBytes(path, bytes));
        REQUIRE(!scratch.bootstrap());
        REQUIRE(SameBytes(path, bytes) && SameBytes(backupPath, backup));
    }
    return true;
}

int main()
{
    if (!DrawCases() || !SlotCases() || !FieldCases() || !DateCases() || !StartupCases()) return 1;
    puts("REVIEW_REGRESSION_PASS");
    return 0;
}
