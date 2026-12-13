// 使用浮窗实际使用的内部历史；一科开始新轮不能清掉另一科的记录。
#include "test_scratch.h"
#include <set>
#include <stdio.h>

int main()
{
    TestScratch scratch;
    if (!scratch.bootstrap() || !Data_UpdateSection(L"students", L"1 2 3 4")) return 2;
    const std::set<int> expected{1, 2, 3, 4};
    std::set<int> chinese;
    chinese.insert(DrawStudent(L"语文", NULL));
    for (int round = 0; round < 2; ++round) {
        std::set<int> math;
        for (size_t pick = 0; pick < expected.size(); ++pick) math.insert(DrawStudent(L"数学", NULL));
        if (math != expected) { printf("FAIL: 数学轮内遗漏或重复\n"); return 1; }
    }
    for (size_t pick = 1; pick < expected.size(); ++pick) chinese.insert(DrawStudent(L"语文", NULL));
    if (chinese != expected) { printf("FAIL: 数学换轮干扰语文\n"); return 1; }
    printf("\n[按科目去重] PASS\n");
    return 0;
}
