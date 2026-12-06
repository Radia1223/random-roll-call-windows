// 验证「按科目去重」包装语义（与 chouxuehao-float.cpp 中一致）：
// 用 g_drawnBySubject[科目] 作为 DrawStudent 的排除集。
#include "data.h"
#include <stdio.h>
#include <map>
#include <set>

int main()
{
    Data_SeedDefaults(g_data);
    for (int i = 1; i <= 52; ++i) g_data.students.push_back(i);  // 显式导入 1~52
    Data_Normalize();
    int N = (int)g_data.students.size();
    printf("学生数 N = %d\n", N);

    std::map<std::wstring, std::set<int> > drawn;   // 模拟浮窗的 g_drawnBySubject

    auto draw = [&](const std::wstring &sub) -> int {
        int s = DrawStudent(sub, &drawn[sub]);
        if (s > 0) drawn[sub].insert(s);
        return s;
    };

    // 1) 数学连抽 5 次：应互不相同（52 > 5，且排除已抽）
    std::set<int> math5;
    for (int i = 0; i < 5; ++i) {
        int s = draw(L"数学");
        if (s <= 0) { printf("FAIL: 数学抽空\n"); return 1; }
        if (math5.count(s)) { printf("FAIL: 数学内部重复 %d\n", s); return 1; }
        math5.insert(s);
    }
    printf("数学前5次: ");
    for (int x : math5) printf("%d ", x);
    printf("\n");

    // 2) 切到语文抽 3 次：与数学独立（允许出现数学已抽的人也没关系，关键是集合独立）
    for (int i = 0; i < 3; ++i) draw(L"语文");
    if (drawn[L"语文"].size() != 3) { printf("FAIL: 语文集合异常 %d\n", (int)drawn[L"语文"].size()); return 1; }
    printf("语文集合大小=%d（应与数学独立）\n", (int)drawn[L"语文"].size());

    // 3) 切回数学抽第 6 次：必须排除前 5 个数学已抽的人
    int s6 = draw(L"数学");
    if (math5.count(s6)) { printf("FAIL: 切回数学后仍抽到已抽的 %d\n", s6); return 1; }
    printf("切回数学第6次=%d（不在前5个内 ✔）\n", s6);

    // 4) 把数学抽满（直到全抽过）：应允许重抽（fallback）
    int before = (int)drawn[L"数学"].size();
    while ((int)drawn[L"数学"].size() < N) draw(L"数学");
    int sAll = draw(L"数学");   // 此时全员已抽，应仍能抽到某人（重抽）
    if (sAll <= 0) { printf("FAIL: 全员抽过后无法重抽\n"); return 1; }
    printf("数学抽满 %d 人后仍能抽到 %d（全员抽过允许重抽 ✔）\n", N, sAll);

    // 5) 语文集合不受数学抽满影响（仍只有 3，独立）
    if (drawn[L"语文"].size() != 3) { printf("FAIL: 数学抽满污染了语文集合\n"); return 1; }

    printf("\n[按科目去重] PASS\n");
    return 0;
}
