# -*- coding: utf-8 -*-
"""
抽学号浮窗 · 多文件构建脚本（由 build.bat 调用，也可以直接: python build.py）

编译单元：
    chouxuehao-float.cpp   主窗口（浮窗 / 球 / 面板 / 状态条 / 菜单）
    data.cpp               数据模型 / 持久化 / 加权抽签 / 课表匹配 / 固化
    admin.cpp              管理窗口（登录 + 5 个页签）
    app.rc                 图标 + manifest（comctl32 v6 + dpiAware）

这套 Dev-C++ 自带的 TDM-GCC 4.8.1 有几个坑，都在这里处理好了：
  1. 工具链装在 "C:\\Program Files (x86)\\..." 里带空格，windres 拼预处理命令行
     时不加引号，会直接失败 -> 用 --preprocessor 指定 "gcc -E ..." 让 gcc 走 PATH 解析。
  2. dwmapi.h 里没有 DwmFlush 的声明 -> 源码里自己补 extern 声明。
  3. user32 导入库里根本没有 SetProcessDPIAware 符号 -> 源码里改成运行时 GetProcAddress。
  4. 源码统一是 UTF-8（BOM 可有无），GCC 默认按 UTF-8 读没问题；
     但宽字符串必须明确 UTF-16LE，否则 L"中文" 会错位 -> -fwide-exec-charset=UTF-16LE。
  5. MinGW 默认 WINVER 太低，某些声明不可见 -> -D_WIN32_WINNT=0x0601 -DWINVER=0x0601。
  6. comctl32 v6（视觉样式）要求程序先 INITCOMMONCONTROLSEX，且要带 manifest。
"""

import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

SRC_DIR = Path(__file__).resolve().parent
ROOT = SRC_DIR.parent

# 编译器目录：默认 Dev-C++ 自带 TDM-GCC 的标准安装位置；
# 若装在别处，设置环境变量 FLOAT_MINGW_DIR 指向其 MinGW64 目录即可。
MINGW = Path(os.environ.get("FLOAT_MINGW_DIR", r"C:\Program Files (x86)\Dev-Cpp\MinGW64"))
BIN = MINGW / "bin"
GXX = BIN / "g++.exe"
WINDRES = BIN / "windres.exe"

# 所有要编译的 C++ 源文件（顺序即编译顺序，互不依赖，仅链接时合并）
SOURCES = [
    "chouxuehao-float.cpp",
    "data.cpp",
    "admin.cpp",
]

RESOURCE = "app.rc"
RES_OBJ = "app_res.o"
TMP_EXE = "_build_chouxuehao_float.exe"

# 最终交付的文件名（放仓库根目录）
FINAL_NAME = "抽学号浮窗-课表加权版.exe"
# 额外的复制目录：默认只放仓库根目录。
# 需要同步到其他目录时，用环境变量 FLOAT_EXTRA_COPY_DIRS 指定（多个用分号分隔），
# 例如：set FLOAT_EXTRA_COPY_DIRS=D:\分发目录
EXTRA_COPY_DIRS = [Path(p) for p in
                   os.environ.get("FLOAT_EXTRA_COPY_DIRS", "").split(";") if p.strip()]

# 唯一一份编译参数
CXXFLAGS = [
    "-std=c++11",
    "-O2",
    "-mwindows",
    "-finput-charset=UTF-8",
    "-fexec-charset=UTF-8",
    "-fwide-exec-charset=UTF-16LE",
    "-DUNICODE",
    "-D_UNICODE",
    "-D_WIN32_WINNT=0x0601",
    "-DWINVER=0x0601",
]
LDFLAGS = [
    "-lgdiplus",
    "-ldwmapi",
    "-lgdi32",
    "-luser32",
    "-lcomctl32",
    "-lcomdlg32",
    "-lshlwapi",
    "-lole32",
    "-ladvapi32",
    "-lshell32",
]

ENV = dict(os.environ)
ENV["PATH"] = str(BIN) + os.pathsep + ENV.get("PATH", "")

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass


def run(cmd, cwd):
    print("  $ " + " ".join(str(c) for c in cmd))
    p = subprocess.run([str(c) for c in cmd], cwd=str(cwd),
                       env=ENV, capture_output=True)
    out = (p.stdout + p.stderr).decode("utf-8", "ignore")
    if out.strip():
        print(out.strip()[:6000])
    return p.returncode


def obj_name(src):
    return src.rsplit(".", 1)[0] + ".o"


def main():
    print("=" * 64)
    print("抽学号浮窗 · 课表加权版 构建")
    print("=" * 64)

    for exe in (GXX, WINDRES):
        if not exe.exists():
            print("找不到编译器: %s" % exe)
            print("请确认 Dev-C++ 装在默认路径，或改本脚本顶部的 MINGW 变量。")
            return 2

    for src in SOURCES:
        if not (SRC_DIR / src).exists():
            print("找不到源文件: %s" % src)
            return 2

    total = len(SOURCES) + 4
    step = 0

    # ---------------------------------------------------------------- 资源
    step += 1
    print("\n[%d/%d] 编译资源（图标 + manifest）" % (step, total))
    rc = run([WINDRES, "--preprocessor", "gcc -E -xc-header -DRC_INVOKED",
              RESOURCE, "-O", "coff", "-o", RES_OBJ], SRC_DIR)
    if rc != 0:
        print("资源编译失败")
        return rc

    # ---------------------------------------------------------------- 逐文件
    objs = []
    for src in SOURCES:
        step += 1
        obj = obj_name(src)
        print("\n[%d/%d] 编译 %s" % (step, total, src))
        rc = run([GXX, "-c"] + CXXFLAGS + ["-o", obj, src], SRC_DIR)
        if rc != 0:
            print("编译失败: %s" % src)
            return rc
        objs.append(obj)

    # ---------------------------------------------------------------- 链接
    step += 1
    print("\n[%d/%d] 链接" % (step, total))
    rc = run([GXX] + CXXFLAGS + ["-o", TMP_EXE] + objs + [RES_OBJ] + LDFLAGS,
             SRC_DIR)
    if rc != 0:
        print("链接失败")
        return rc

    built = SRC_DIR / TMP_EXE
    size = built.stat().st_size
    print("\n[{}/{}] 产物: {} ({:,} 字节)".format(step + 1, total, built.name, size))

    # ---------------------------------------------------------------- strip
    # 去掉符号表和调试信息：单文件发布不需要，体积减一半以上（实测 1.09MB -> 0.46MB）。
    # 万一 strip.exe 不在（工具链不完整），只提示不失败，交付不带符号的原始产物。
    step += 1
    print("\n[{}/{}] strip 符号表".format(step + 1, total))
    strip = BIN / "strip.exe"
    if strip.exists():
        rc = run([strip, built.name], SRC_DIR)
        if rc == 0:
            print("  {:,} -> {:,} 字节".format(size, built.stat().st_size))
    else:
        print("  (跳过，未找到 strip.exe)")

    # ---------------------------------------------------------------- 分发
    print("\n[%d/%d] 复制交付" % (step + 2, total))
    targets = [ROOT / FINAL_NAME]
    for d in EXTRA_COPY_DIRS:
        if d.exists():
            targets.append(d / FINAL_NAME)
        else:
            print("  (跳过，目录不存在) %s" % d)

    stamp = time.strftime("%Y%m%d-%H%M%S")
    for t in targets:
        if t.exists():
            bak = t.with_suffix(t.suffix + "." + stamp + ".bak")
            try:
                shutil.copy2(t, bak)
            except Exception:
                pass
        shutil.copy2(built, t)
        print("  {} ({:,} 字节)".format(t, t.stat().st_size))

    print("\n构建完成。直接在资源管理器里双击即可运行。")
    print("首次运行会在 exe 同目录生成数据文件 chouxuehao-data.txt（UTF-8）。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
