// 回归：因为「答错·加权」的人，在同一科目（同一堂课）里应当可以再被抽到。
#include "test_scratch.h"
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
    if (!scratch.bootstrap() || !Data_UpdateSection(L"students", L"1 2 3 4")) return 2;
    const std::wstring subject = L"数学";
    std::set<int> remaining{1, 2, 3, 4};
    const int guard = DrawStudent(subject);
    const int target = DrawStudent(subject);
    Expect(remaining.erase(guard) == 1 && remaining.count(target) == 1,
           "前两抽均在名单内且不重复");
    if (g_fail) return 1;
    const double weight = SubjectWeight(subject, target);
    Data_BumpWrong(subject, target);
    Expect(SubjectWeight(subject, target) == weight + 1.0, "答错后权重加一");
    std::set<int> seen;
    for (size_t pick = 0; pick < remaining.size(); ++pick) seen.insert(DrawStudent(subject));
    Expect(seen == remaining, "本轮剩余抽取恰好包含答错者及未抽者，不包含已答对者");
    if (g_fail == 0) printf("WRONG_REDRAW_PASS\n");
    else printf("WRONG_REDRAW_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
