# -*- coding: utf-8 -*-
"""
test_embed.py —— 固化版端到端测试（不参与正式构建）

在临时目录编译控制台探针，从合成数据实际导出固化版，再复制到空目录启动。
验证尾块、首次展开、外部数据优先级，以及再次启动不会修改固化版自身。
"""
import pathlib
import shutil
import struct
import subprocess
import sys
import os
import tempfile

SRC = pathlib.Path(__file__).resolve().parent
MAGIC = b"CXHDATA1"

# 一份"一眼就能认出来"的数据：5 个学号 + 一个自定义科目 + 花名册
BODY = (
    "# 固化测试数据\r\n"
    "[super]\r\n"
    "admin admin888\r\n"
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
).encode("utf-8")

PROBE = r'''
#include "data.h"
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    if (strcmp(argv[1], "export") == 0) {
        if (!Data_Bootstrap(ExeDir())) return 3;
        std::wstring error;
        if (Embed_ExportWithData(JoinPath(ExeDir(), L"snapshot.exe"), error)) return 0;
        fprintf(stderr, "%s\n", WToUtf8(error).c_str());
        return 4;
    }
    bool first = strcmp(argv[1], "expand") == 0;
    if (!first && strcmp(argv[1], "reload") != 0) return 2;
    if (!Data_Bootstrap()) return 5;
    return g_data.students == std::vector<int>{1, 2, 3, 4, 5} && IsSubjectKnown(L"固化科") &&
           SubjectWeight(L"固化科", 3) == 5.0 && StudentName(3) == (first ? L"样本 三" : L"磁盘 三") ? 0 : 6;
}
'''


def main():
    if os.name != "nt":
        print("SKIP: 固化版探针需要原生 Windows")
        return 0
    requested = os.environ.get("CXX")
    compiler = shutil.which(requested) if requested else (
        shutil.which("g++") or shutil.which("x86_64-w64-mingw32-g++") or shutil.which("i686-w64-mingw32-g++"))
    if not compiler:
        print("SKIP: 未找到 MinGW C++ 编译器，不运行预制 exe")
        return 0
    with tempfile.TemporaryDirectory(prefix="rollcall-embed-") as temp:
        root = pathlib.Path(temp).resolve()
        source, clean = root / "source", root / "clean"
        source.mkdir()
        clean.mkdir()
        driver = root / "probe.cpp"
        driver.write_text(PROBE, encoding="utf-8")
        built = root / "probe.exe"
        subprocess.run([compiler, "-std=c++11", "-static", "-DUNICODE", "-D_UNICODE",
                        "-finput-charset=UTF-8", "-I", str(SRC), str(driver), str(SRC / "data.cpp"),
                        "-o", str(built), "-lshell32", "-ladvapi32", "-luser32"],
                       cwd=root, check=True, timeout=180)
        exporter = source / "probe.exe"
        shutil.copyfile(built, exporter)
        filename = "chouxuehao-data.txt"
        (source / filename).write_bytes(BODY)
        subprocess.run([str(exporter), "export"], cwd=source, check=True, timeout=30)
        exe = clean / "classroom.exe"
        shutil.copyfile(source / "snapshot.exe", exe)
        image = exe.read_bytes()
        if len(image) < 12 or not image.endswith(MAGIC):
            raise AssertionError("固化版缺少尾标")
        length, = struct.unpack_from("<I", image, len(image) - 12)
        if not 0 < length <= len(image) - 12 or "固化科".encode() not in image[-12-length:-12]:
            raise AssertionError("固化数据长度或内容异常")
        subprocess.run([str(exe), "expand"], cwd=clean, check=True, timeout=30)
        config = clean / filename
        expanded = config.read_bytes()
        if not expanded.startswith(b"\xef\xbb\xbf") or "样本 三" not in expanded.decode("utf-8-sig"):
            raise AssertionError("未将内嵌样本展开为 UTF-8 数据文件")
        config.write_bytes(BODY.replace("样本 三".encode(), "磁盘 三".encode()))
        subprocess.run([str(exe), "reload"], cwd=clean, check=True, timeout=30)
        if exe.read_bytes() != image:
            raise AssertionError("再次启动修改了固化版自身")
    print("EMBED_ROUNDTRIP_PASS")
    return 0


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    sys.exit(main())
