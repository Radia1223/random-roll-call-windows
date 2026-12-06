// 随机性自测：直接调用真正的 DrawStudent（data.cpp 实现）
// 验证：① 分布均匀 ② 相邻两次不再按固定/倒序 ③ 一课不重复排除生效
#include "data.h"
#include <stdio.h>
#include <vector>
#include <map>
#include <cmath>
#include <algorithm>

int main()
{
    Data_SeedDefaults(g_data);              // 填预置：科目/老师等（不再内置名单）
    for (int i = 1; i <= 52; ++i) g_data.students.push_back(i);  // 显式导入 1~52
    Data_Normalize();
    int N = (int)g_data.students.size();
    printf("学生数 N = %d\n", N);

    const int TRIALS = 200000;
    std::vector<long long> cnt(N, 0);
    int last = -1, sameAsLast = 0, monoStep = 0;
    int prevDeltaSign = 0, posDelta = 0, negDelta = 0;
    std::vector<int> head;

    for (int t = 0; t < TRIALS; ++t) {
        int s = DrawStudent(L"", NULL);
        // 找 s 在 students 中的下标
        int idx = -1;
        for (int i = 0; i < N; ++i) if (g_data.students[i] == s) { idx = i; break; }
        if (idx >= 0) cnt[idx]++;
        if (s == last) sameAsLast++;
        if (t < 24) head.push_back(s);
        if (last >= 0) {
            int d = s - last;
            if (d == 1) monoStep++;                 // 严格 +1（典型「按序」特征）
            int sg = (d > 0) ? 1 : (d < 0 ? -1 : 0);
            if (sg > 0) posDelta++; else if (sg < 0) negDelta++;
        }
        last = s;
    }

    // 均匀分布统计
    long long mn = *std::min_element(cnt.begin(), cnt.end());
    long long mx = *std::max_element(cnt.begin(), cnt.end());
    double expected = (double)TRIALS / N;
    double chi = 0;
    for (int i = 0; i < N; ++i) chi += (cnt[i]-expected)*(cnt[i]-expected)/expected;

    printf("前 24 次抽取: ");
    for (size_t i = 0; i < head.size(); ++i) printf("%d ", head[i]);
    printf("\n");
    printf("次数范围: min=%lld max=%lld  期望/人=%.1f\n", mn, mx, expected);
    printf("卡方值 chi2=%.2f  (自由度 %d, 临界 0.95≈%.1f)\n",
           chi, N-1, 0.0 + (N-1) + 2.0*sqrt(2.0*(N-1)));
    printf("连续两次抽中同一人: %d / %d\n", sameAsLast, TRIALS-1);
    printf("严格 +1 步进(按序特征): %d\n", monoStep);
    printf("相邻上升 %d  下降 %d  (应大体相当, 证明无方向偏置)\n", posDelta, negDelta);

    // 真正的「按序」特征：相邻差几乎恒为 +1（或恒为 -1），方向偏置极强。
    // 真随机时：+1 步进约占 1.9%（与 1/52 量级相符），且上升/下降次数应大体相当。
    long long pairs = (long long)TRIALS - 1;
    double plus1rate = (double)monoStep / pairs;            // 理论随机值 ≈ 1/52 ≈ 0.0192
    double dirBias   = fabs((double)posDelta - (double)negDelta) / pairs; // 真随机应≈0
    printf("+1 步进占比=%.4f (随机理论≈%.4f)  方向偏置=%.4f (随机应≈0)\n",
           plus1rate, 1.0/N, dirBias);

    bool uniform = (chi < (N-1) + 3.0*sqrt(2.0*(N-1))) && ((double)mx/mn < 1.35);
    // 随机判据：+1 步进占比接近理论 1/N（而非接近 1）；方向偏置很小（无单向按序）
    bool random = (plus1rate > 0.005 && plus1rate < 0.05) && (dirBias < 0.02);
    printf("\n[均匀性] %s\n[随机性] %s\n",
           uniform ? "PASS" : "FAIL", random ? "PASS" : "FAIL");

    // 一课不重复：把前 N-1 人加入排除集, 应只可能抽到最后 1 人; 全排除后允许重抽
    std::set<int> excl;
    for (int i = 0; i < N-1; ++i) excl.insert(g_data.students[i]);
    bool onlyLast = true;
    for (int t = 0; t < 5000; ++t) {
        int s = DrawStudent(L"", &excl);
        if (s != g_data.students[N-1]) { onlyLast = false; break; }
    }
    printf("[一课不重复] %s (排除 %d 人后只抽到剩余 1 人)\n",
           onlyLast ? "PASS" : "FAIL", N-1);

    // 全部排除 -> 应仍能在 N 人中抽到某人(允许重抽)
    std::set<int> all;
    for (int i = 0; i < N; ++i) all.insert(g_data.students[i]);
    bool fallback = false;
    for (int t = 0; t < 1000; ++t) {
        int s = DrawStudent(L"", &all);
        if (s > 0) { fallback = true; break; }
    }
    printf("[全排除可重抽] %s\n", fallback ? "PASS" : "FAIL");

    return (uniform && random && onlyLast && fallback) ? 0 : 1;
}
