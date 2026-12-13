#ifndef ROLLCALL_TEST_SCRATCH_H
#define ROLLCALL_TEST_SCRATCH_H

#include "data.h"
#include <windows.h>
#include <stdio.h>
#include <string>

inline std::wstring TestScratchName(unsigned attempt)
{
    return L"RollCall-Test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(attempt);
}

class TestScratch {
    std::wstring directory;
public:
    TestScratch()
    {
        wchar_t base[MAX_PATH + 1];
        const DWORD capacity = sizeof(base) / sizeof(base[0]);
        DWORD length = GetTempPathW(capacity, base);
        if (length && length < capacity) {
            for (unsigned attempt = 0; attempt < 1024; ++attempt) {
                std::wstring candidate = JoinPath(base, TestScratchName(attempt));
                if (CreateDirectoryW(candidate.c_str(), NULL)) {
                    directory.swap(candidate);
                    return;
                }
                if (GetLastError() != ERROR_ALREADY_EXISTS) break;
            }
        }
        fputs("FAIL: 无法创建独立测试目录\n", stderr);
    }
    TestScratch(const TestScratch &) = delete;
    TestScratch &operator=(const TestScratch &) = delete;
    bool ready() const { return !directory.empty(); }
    std::wstring file(const wchar_t *name) const { return ready() ? JoinPath(directory, name) : std::wstring(); }
    bool bootstrap() const { return ready() && Data_Bootstrap(directory); }
    ~TestScratch()
    {
        if (!ready()) return;
        WIN32_FIND_DATAW entry;
        HANDLE search = FindFirstFileW(file(L"*").c_str(), &entry);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    DeleteFileW(file(entry.cFileName).c_str());
            } while (FindNextFileW(search, &entry));
            FindClose(search);
        }
        if (!RemoveDirectoryW(directory.c_str())) fputs("FAIL: 未能清理测试目录\n", stderr);
    }
};

inline bool TestWriteBytes(const std::wstring &path, const std::string &bytes)
{
    FILE *output = _wfopen(path.c_str(), L"wb");
    if (!output) return false;
    bool ok = bytes.empty() || fwrite(bytes.data(), 1, bytes.size(), output) == bytes.size();
    return fclose(output) == 0 && ok;
}

inline bool TestReadBytes(const std::wstring &path, std::string &bytes)
{
    FILE *input = _wfopen(path.c_str(), L"rb");
    if (!input) return false;
    std::string result;
    char block[4096];
    size_t count;
    while ((count = fread(block, 1, sizeof(block), input)) != 0) result.append(block, count);
    bool ok = !ferror(input);
    if (fclose(input) != 0 || !ok) return false;
    bytes.swap(result);
    return true;
}

class TestUserHive {
    HKEY root;
    std::wstring name;
    bool active;
    static bool removeChildren(HKEY parent)
    {
        for (;;) {
            wchar_t child[256];
            DWORD size = sizeof(child) / sizeof(child[0]);
            LONG status = RegEnumKeyExW(parent, 0, child, &size, NULL, NULL, NULL, NULL);
            if (status == ERROR_NO_MORE_ITEMS) return true;
            if (status != ERROR_SUCCESS) return false;
            HKEY handle;
            if (RegOpenKeyExW(parent, child, 0, KEY_READ | KEY_WRITE, &handle) != ERROR_SUCCESS) return false;
            bool empty = removeChildren(handle);
            RegCloseKey(handle);
            if (!empty || RegDeleteKeyW(parent, child) != ERROR_SUCCESS) return false;
        }
    }
public:
    TestUserHive() : root(NULL), active(false)
    {
        for (unsigned attempt = 0; attempt < 1024; ++attempt) {
            name = TestScratchName(attempt);
            HKEY created;
            DWORD disposition;
            if (RegCreateKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, NULL, REG_OPTION_NON_VOLATILE,
                                KEY_ALL_ACCESS, NULL, &created, &disposition) != ERROR_SUCCESS) break;
            if (disposition == REG_CREATED_NEW_KEY) {
                root = created;
                active = RegOverridePredefKey(HKEY_CURRENT_USER, root) == ERROR_SUCCESS;
                break;
            }
            RegCloseKey(created);
        }
        if (!active) fputs("FAIL: 无法隔离测试注册表\n", stderr);
    }
    TestUserHive(const TestUserHive &) = delete;
    TestUserHive &operator=(const TestUserHive &) = delete;
    bool ready() const { return active; }
    ~TestUserHive()
    {
        if (!root) return;
        bool restored = !active || RegOverridePredefKey(HKEY_CURRENT_USER, NULL) == ERROR_SUCCESS;
        bool empty = removeChildren(root);
        RegCloseKey(root);
        if (!restored || !empty || RegDeleteKeyW(HKEY_CURRENT_USER, name.c_str()) != ERROR_SUCCESS)
            fputs("FAIL: 未能清理测试注册表\n", stderr);
    }
};

#endif
