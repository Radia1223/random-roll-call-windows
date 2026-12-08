// 自启注册表函数验证：直接调用 data.cpp 里的 Data_AutoStartSet / IsOn
#include "test_scratch.h"
#include <stdio.h>

static bool PointAtOtherCopy()
{
    wchar_t module[MAX_PATH + 1];
    const DWORD capacity = sizeof(module) / sizeof(module[0]);
    DWORD length = GetModuleFileNameW(NULL, module, capacity);
    if (!length || length >= capacity) return false;
    const std::wstring other = L"\"" + std::wstring(module, length) + L".old.exe\"";
    HKEY run;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &run) != ERROR_SUCCESS) return false;
    wchar_t name[256];
    DWORD size = sizeof(name) / sizeof(name[0]);
    LONG result = RegEnumValueW(run, 0, name, &size, NULL, NULL, NULL, NULL);
    if (result == ERROR_SUCCESS)
        result = RegSetValueExW(run, name, 0, REG_SZ, (const BYTE *)other.c_str(),
                                (DWORD)((other.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(run);
    return result == ERROR_SUCCESS;
}

int main()
{
    TestUserHive hive;
    if (!hive.ready()) return 2;
    bool pass = !Data_AutoStartIsOn() && Data_AutoStartSet(false) &&
                Data_AutoStartSet(true) && Data_AutoStartIsOn() &&
                PointAtOtherCopy() && !Data_AutoStartIsOn() &&
                Data_AutoStartSet(true) && Data_AutoStartIsOn() &&
                Data_AutoStartSet(false) && !Data_AutoStartIsOn() && Data_AutoStartSet(false);
    printf("[autorun] %s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
