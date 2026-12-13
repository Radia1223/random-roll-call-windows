// 检查完整轮次，而不把某次随机排列的方向或相邻差值作为成败条件。
#include "test_scratch.h"
#include <set>
#include <stdio.h>

int main()
{
    TestScratch scratch;
    if (!scratch.bootstrap()) return 2;
    for (int sid = 1; sid <= 52; ++sid) g_data.students.push_back(sid);
    Data_Normalize();
    const std::set<int> pool(g_data.students.begin(), g_data.students.end());
    if (pool.size() != 52) return 2;
    std::set<int> history(pool);
    const int last = *pool.rbegin();
    history.erase(last);
    if (DrawStudent(L"通用", &history) != last) {
        printf("FAIL: 未抽到本轮剩余的唯一学号\n");
        return 1;
    }
    for (int round = 0; round < 32; ++round) {
        std::set<int> seen;
        for (size_t pick = 0; pick < pool.size(); ++pick) {
            int sid = DrawStudent(L"通用", &history);
            if (!pool.count(sid) || !seen.insert(sid).second ||
                (seen.size() < pool.size() && history != seen)) {
                printf("FAIL: 第 %d 轮第 %u 抽，学号或历史异常\n", round + 1, (unsigned)pick + 1);
                return 1;
            }
            if (round == 0 && pick < 24) printf("%d ", sid);
        }
    }
    printf("\n[连续完整轮次] PASS\n");
    return 0;
}
