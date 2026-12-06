// 自启注册表函数验证：直接调用 data.cpp 里的 Data_AutoStartSet / IsOn
#include "data.h"
#include <stdio.h>
#include <windows.h>

int main()
{
    bool ok1 = Data_AutoStartSet(true);
    bool on  = Data_AutoStartIsOn();
    bool ok2 = Data_AutoStartSet(false);
    bool off = Data_AutoStartIsOn();

    wchar_t p[MAX_PATH];
    GetModuleFileNameW(NULL, p, MAX_PATH);
    printf("测试用 exe 路径: %ls\n", p);
    printf("set(true) 返回=%d  之后 isOn=%d\n", ok1, on);
    printf("set(false) 返回=%d  之后 isOn=%d\n", ok2, off);

    bool pass = ok1 && on && ok2 && !off;
    printf("[autorun] %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
