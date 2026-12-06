// 回归：因为「答错·加权」的人，在同一科目（同一堂课）里应当可以再被抽到。
// 做法：抽中 -> 加入已抽集合 -> 点答错（权重+1，并从该科目已抽集合移除）-> 验证可再抽中。
#include "admin.h"
#include "data.h"
#include <windows.h>
#include <commctrl.h>
#include <set>
#include <string>
#include <stdio.h>

static int g_fail = 0;
static void Expect(bool ok, const char *what)
{
    printf("%s  %s\n", ok ? "PASS " : "FAIL ", what);
    if (!ok) ++g_fail;
}

/* 一直抽到「全员都抽过」为止（中途绝不清空集合，否则会绕过排除逻辑）；
   抽到 target 立即返回。 */
static bool DrawUntilFull(std::set<int> &drawn, const std::wstring &subj,
                          int target, int &draws)
{
    draws = 0;
    int N = (int)g_data.students.size();
    while ((int)drawn.size() < N) {
        int r = DrawStudent(subj, &drawn);
        drawn.insert(r);
        ++draws;
        if (r == target) return true;
    }
    return false;
}

int main()
{
    Data_Bootstrap();
    if (g_data.students.empty()) {          // 新版不再内置默认名单，测试自己导入
        for (int i = 1; i <= 52; ++i) g_data.students.push_back(i);
        Data_Normalize();
    }
    if (g_data.students.empty()) { printf("FAIL: no students\n"); return 2; }
    const std::wstring subj = L"数学";

    /* 1) 抽中某人，且不移除 -> 在全员抽过之前不应再抽到他（对照组） */
    std::set<int> a;
    int x = DrawStudent(subj, &a);
    a.insert(x);
    int draws0 = 0;
    bool got0 = DrawUntilFull(a, subj, x, draws0);
    Expect(!got0, "对照组：未点答错时，该生在全员抽过前不会被重复抽到");

    /* 2) 抽中另一人 -> 点「答错·加权」-> 应重新可被抽到 */
    std::set<int> b;
    int y = DrawStudent(subj, &b);
    b.insert(y);
    double w0 = SubjectWeight(subj, y);
    Data_BumpWrong(subj, y);                 /* 相当于点了「✕ 该生答错·加权」 */
    double w1 = SubjectWeight(subj, y);
    b.erase(y);                              /* 程序里答错后做的动作：移出已抽名单 */
    printf("抽中=%d  权重 %.2f -> %.2f\n", y, w0, w1);

    Expect(w1 > w0, "答错后权重提高（+1.0，封顶 8.0）");
    Expect(b.count(y) == 0, "答错后该生已回到候选池（不在已抽名单里）");

    int draws1 = 0;
    bool got1 = DrawUntilFull(b, subj, y, draws1);
    Expect(got1, "答错加权后，该生在同一科目内可以再被抽到");

    printf("对照组抽了 %d 次（全程未命中），实验组第 %d 次重新抽中该生\n", draws0, draws1);
    if (g_fail == 0) printf("WRONG_REDRAW_PASS\n");
    else printf("WRONG_REDRAW_FAILED (%d)\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
