# -*- coding: utf-8 -*-
"""
test_embed.py —— 固化版端到端测试（不参与正式构建）

模拟「导出固化版」的产物，然后在一个干净目录里运行它，验证：
  1. exe 尾部数据块能被识别（magic CXHDATA1）
  2. 首次运行会把内嵌数据展开成 chouxuehao-data.txt
  3. 展开出来的内容就是内嵌的那份（不是预置示例数据）
  4. 再次运行不会重复叠加数据块（幂等）
"""
import pathlib
import shutil
import struct
import subprocess
import sys
import time

SRC = pathlib.Path(__file__).resolve().parent
EXE = SRC / "_build_chouxuehao_float.exe"
WORK = SRC.parent / "_embedtest"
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
    "1 08:00 08:45\r\n"
    "\r\n"
    "[timetable]\r\n"
    "1 固化科\r\n"
    "\r\n"
    "[weights]\r\n"
    "固化科 3 5\r\n"
    "\r\n"
    "[roster]\r\n"
    "3 王小明\r\n"
    "\r\n"
    "[state]\r\n"
    "locked 固化科\r\n"
    "last 固化科\r\n"
).encode("utf-8")

fails = 0


def check(cond, msg):
    global fails
    print(("  [ ok ] " if cond else "  [FAIL] ") + msg)
    if not cond:
        fails += 1


def main():
    if not EXE.exists():
        print("找不到 %s，先跑 build.py" % EXE)
        return 2

    print("=== 固化版端到端测试 ===")
    shutil.rmtree(WORK, ignore_errors=True)
    WORK.mkdir(parents=True)

    exe = WORK / "cn.exe"
    base = EXE.read_bytes()
    exe.write_bytes(base + BODY + struct.pack("<I", len(BODY)) + MAGIC)
    print("  固化 exe 大小 = %d 字节 (原始 %d + 数据 %d + 12)"
          % (exe.stat().st_size, len(base), len(BODY)) + "\n")

    print("[1] 首次运行：展开数据文件")
    proc = subprocess.Popen([str(exe)], cwd=str(WORK))
    cfg = WORK / "chouxuehao-data.txt"
    for _ in range(40):
        time.sleep(0.25)
        if cfg.exists():
            break
    time.sleep(1.0)
    check(cfg.exists(), "自动生成了 chouxuehao-data.txt")

    text = ""
    if cfg.exists():
        raw = cfg.read_bytes()
        check(raw[:3] == b"\xef\xbb\xbf", "数据文件带 UTF-8 BOM")
        text = raw.decode("utf-8-sig")

    print("\n[2] 展开内容 == 内嵌数据（不是预置示例）")
    check("[students]" in text, "有 [students] 节")
    check("1 2 3 4 5\r\n" in text or "1 2 3 4 5\n" in text, "学号就是内嵌的 1..5")
    check("固化科" in text, "科目含「固化科」")
    check("王小明" in text, "花名册含「王小明」")
    check("固化科 3 5.00" in text, "权重含 3 号 = 5.00")
    check("locked 固化科" in text, "锁定科目被记住")
    check("语文" not in text, "预置示例的「语文」没有被混进来")

    print("\n[3] 关掉进程")
    proc.terminate()
    try:
        proc.wait(timeout=5)
    except Exception:
        proc.kill()
    check(True, "进程已结束")

    print("\n[4] 幂等：再次运行不叠加数据块")
    size_before = exe.stat().st_size
    proc2 = subprocess.Popen([str(exe)], cwd=str(WORK))
    time.sleep(3.0)
    proc2.terminate()
    try:
        proc2.wait(timeout=5)
    except Exception:
        proc2.kill()
    check(exe.stat().st_size == size_before, "exe 自身大小没变（数据块没叠加）")
    check(cfg.exists(), "数据文件还在")

    print("\n" + "=" * 29)
    print("失败 %d 项" % fails)
    print("=" * 29)
    return 0 if fails == 0 else 1


if __name__ == "__main__":
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    sys.exit(main())
