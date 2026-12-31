# -*- coding: utf-8 -*-
# test_embed.py -- 固化版 / 固定版端到端测试（不参与正式构建）
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

SRC = pathlib.Path(__file__).resolve().parent
MAGIC_V2 = b"CXHDATA2"
MAGIC_LOCK2 = b"CXHLOCK2"

BODY = (
    "# 固化测试数据\r\n"
    "[super]\r\n"
    "super_secret_admin SuperPass#2026\r\n"
    "\r\n"
    "[students]\r\n"
    "1 2 3 4 5\r\n"
    "\r\n"
    "[subjects]\r\n"
    "固化科\r\n"
    "通用\r\n"
    "\r\n"
    "[teachers]\r\n"
    "t1 123456 测试老师 固化科\r\n"
    "\r\n"
    "[slots]\r\n"
    "0 07:30 08:00\r\n1 08:00 08:45\r\n"
    "\r\n"
    "[timetable]\r\n"
    "1 - 固化科\r\n"
    "\r\n"
    "[weights]\r\n"
    "固化科 3 5\r\n"
    "\r\n"
    "[roster]\r\n"
    "3\t样本 三\r\n"
    "\r\n"
    "[state]\r\n"
    "last 固化科\r\n"
    "hide_ms 300000\r\n"
).encode("utf-8")

PROBE = r"""
#include "data.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    if (strcmp(argv[1], "export") == 0) {
        if (!Data_Bootstrap(ExeDir())) return 3;
        std::wstring error;
        if (!Embed_ExportWithData(JoinPath(ExeDir(), L"snapshot.exe"), error, false)) {
            fprintf(stderr, "export snapshot failed: %s\n", WToUtf8(error).c_str());
            return 4;
        }
        if (!Embed_ExportWithData(JoinPath(ExeDir(), L"fixed.exe"), error, true)) {
            fprintf(stderr, "export fixed failed: %s\n", WToUtf8(error).c_str());
            return 5;
        }
        return 0;
    }
    if (strcmp(argv[1], "embed_save") == 0) {
        if (!Data_Bootstrap()) return 10;
        if (!g_embeddedMode || g_superLocked) return 11;
        if (SubjectWeight(L"固化科", 3) != 5.0 || StudentName(3) != L"样本 三") return 12;
        g_data.weights[L"固化科"][3] = 7.5;
        if (!Data_Save()) return 13;
        g_data.weights[L"固化科"][2] = 3.0;
        if (!Data_Save()) return 14;
        return 0;
    }
    if (strcmp(argv[1], "embed_verify") == 0) {
        if (!Data_Bootstrap()) return 20;
        if (!g_embeddedMode || g_superLocked) return 21;
        return (SubjectWeight(L"固化科", 3) == 7.5 && SubjectWeight(L"固化科", 2) == 3.0) ? 0 : 22;
    }
    if (strcmp(argv[1], "fixed_verify") == 0) {
        if (!Data_Bootstrap()) return 30;
        if (!g_embeddedMode || !g_superLocked) return 31;
        std::wstring err;
        if (Data_UpdateAccounts(L"hacker", L"newpass", L"t1 123456 测试老师 固化科", &err)) return 32;
        if (Data_UpdateSection(L"super", L"hacker newpass", &err)) return 33;
        if (!Data_UpdateAccounts(g_data.superUser, g_data.superPass, L"t2 654321 新老师 固化科", &err)) return 34;
        if (!Data_Save()) return 35;
        if (!Embed_ExportWithData(JoinPath(ExeDir(), L"reexport.exe"), err, false)) return 36;
        return 0;
    }
    return 2;
}
"""


def main():
    if os.name != "nt":
        print("SKIP: 固化版/固定版探针需要原生 Windows")
        return 0
    requested = os.environ.get("CXX")
    compiler = shutil.which(requested) if requested else (
        shutil.which("g++") or shutil.which("x86_64-w64-mingw32-g++") or shutil.which("i686-w64-mingw32-g++"))
    if not compiler:
        print("SKIP: 未找到 MinGW C++ 编译器")
        return 0
    with tempfile.TemporaryDirectory(prefix="rollcall-embed-") as temp:
        root = pathlib.Path(temp).resolve()
        source, clean_emb, clean_fix = root / "source", root / "emb", root / "fix"
        source.mkdir(); clean_emb.mkdir(); clean_fix.mkdir()
        driver = root / "probe.cpp"
        driver.write_text(PROBE, encoding="utf-8")
        built = root / "probe.exe"
        subprocess.run([compiler, "-std=c++11", "-static", "-DUNICODE", "-D_UNICODE",
                        "-finput-charset=UTF-8", "-I", str(SRC), str(driver), str(SRC / "data.cpp"),
                        "-o", str(built), "-lshell32", "-ladvapi32", "-luser32"],
                       cwd=root, check=True, timeout=180)
        exporter = source / "probe.exe"
        shutil.copyfile(built, exporter)
        (source / "chouxuehao-data.txt").write_bytes(BODY)
        subprocess.run([str(exporter), "export"], cwd=source, check=True, timeout=30)

        exe = clean_emb / "classroom.exe"
        shutil.copyfile(source / "snapshot.exe", exe)
        image = exe.read_bytes()
        if not image.endswith(MAGIC_V2):
            raise AssertionError("固化版缺少 CXHDATA2 尾标")
        if b"SuperPass#2026" in image:
            raise AssertionError("固化版内嵌数据未混淆，泄露了明文密码")
        subprocess.run([str(exe), "embed_save"], cwd=clean_emb, check=True, timeout=30)
        if (clean_emb / "chouxuehao-data.txt").exists():
            raise AssertionError("固化版不应生成 chouxuehao-data.txt")
        names = sorted(p.name for p in clean_emb.iterdir())
        if names != ["classroom.exe", "classroom.exe.bak"]:
            raise AssertionError("固化版目录文件超出预期: %s" % (names,))
        subprocess.run([str(exe), "embed_verify"], cwd=clean_emb, check=True, timeout=30)

        fexe = clean_fix / "locked.exe"
        shutil.copyfile(source / "fixed.exe", fexe)
        if not fexe.read_bytes().endswith(MAGIC_LOCK2):
            raise AssertionError("固定版缺少 CXHLOCK2 尾标")
        subprocess.run([str(fexe), "fixed_verify"], cwd=clean_fix, check=True, timeout=30)
        if (clean_fix / "chouxuehao-data.txt").exists():
            raise AssertionError("固定版不应生成 chouxuehao-data.txt")
        reexp = clean_fix / "reexport.exe"
        if not reexp.read_bytes().endswith(MAGIC_LOCK2):
            raise AssertionError("从固定版再次导出后丢失了超管锁定")

    print("EMBED_AND_FIXED_ROUNDTRIP_PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    sys.exit(main())
