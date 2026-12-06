# -*- coding: utf-8 -*-
"""
从已有 exe 里提取图标，生成标准 .ico 文件。

用法: python extract_icon.py <源exe> <输出.ico>

做法: LoadLibraryExW(LOAD_LIBRARY_AS_DATAFILE) -> 枚举 RT_GROUP_ICON
      -> 逐个取 RT_ICON 原始 DIB 数据 -> 按 ICO 容器格式重新拼装。
纯 ctypes，不依赖 Pillow / .NET。
注意: 资源名一律按 MAKEINTRESOURCE 走（整数当指针传），所以参数类型用 c_void_p。
"""

import ctypes
import struct
import sys
from ctypes import wintypes

LOAD_LIBRARY_AS_DATAFILE = 0x00000002
RT_ICON = 3
RT_GROUP_ICON = 14

k32 = ctypes.WinDLL("kernel32", use_last_error=True)

k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
k32.LoadLibraryExW.restype = wintypes.HMODULE

k32.FindResourceW.argtypes = [wintypes.HMODULE, ctypes.c_void_p, ctypes.c_void_p]
k32.FindResourceW.restype = wintypes.HANDLE

k32.LoadResource.argtypes = [wintypes.HMODULE, wintypes.HANDLE]
k32.LoadResource.restype = wintypes.HANDLE

k32.SizeofResource.argtypes = [wintypes.HMODULE, wintypes.HANDLE]
k32.SizeofResource.restype = wintypes.DWORD

k32.LockResource.argtypes = [wintypes.HANDLE]
k32.LockResource.restype = ctypes.c_void_p

k32.FreeLibrary.argtypes = [wintypes.HMODULE]
k32.FreeLibrary.restype = wintypes.BOOL

# 注意第 3 个参数是资源名，可能是整数 ID，所以用 c_void_p 收原始指针值
ENUMPROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMODULE,
                              ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)
k32.EnumResourceNamesW.argtypes = [wintypes.HMODULE, ctypes.c_void_p,
                                   ENUMPROC, ctypes.c_void_p]
k32.EnumResourceNamesW.restype = wintypes.BOOL


def res_bytes(hmod, name_id, rtype_id):
    """按整数资源 ID 取出原始字节。"""
    h = k32.FindResourceW(hmod, ctypes.c_void_p(name_id), ctypes.c_void_p(rtype_id))
    if not h:
        return None
    size = k32.SizeofResource(hmod, h)
    ptr = k32.LockResource(k32.LoadResource(hmod, h))
    if not ptr or not size:
        return None
    return ctypes.string_at(ptr, size)


def group_ids(hmod):
    ids = []

    @ENUMPROC
    def cb(_h, _t, name, _p):
        ids.append(int(name or 0))
        return True

    k32.EnumResourceNamesW(hmod, ctypes.c_void_p(RT_GROUP_ICON), cb, None)
    return ids


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    src, dst = sys.argv[1], sys.argv[2]

    hmod = k32.LoadLibraryExW(src, None, LOAD_LIBRARY_AS_DATAFILE)
    if not hmod:
        print("打不开: %s (err=%d)" % (src, ctypes.get_last_error()))
        return 1
    try:
        gids = group_ids(hmod)
        if not gids:
            print("没有图标资源（源文件本来就没图标）")
            return 1
        print("图标组 ID: %s" % gids)

        imgs = []
        for gid in gids:
            data = res_bytes(hmod, gid, RT_GROUP_ICON)
            if not data:
                continue
            _reserved, itype, count = struct.unpack_from("<HHH", data, 0)
            print("  组 %s: type=%d, %d 个尺寸" % (gid, itype, count))
            off = 6
            for _ in range(count):
                (w, h, cc, _r, planes, bpp, nbytes, iid) = \
                    struct.unpack_from("<BBBBHHIH", data, off)
                off += 14
                blob = res_bytes(hmod, iid, RT_ICON)
                if not blob:
                    continue
                print("    %3dx%-3d %2dbpp  %6d 字节" % (w or 256, h or 256, bpp, len(blob)))
                imgs.append((w, h, cc, planes, bpp, blob))
        if not imgs:
            print("取不到图标数据")
            return 1

        header = struct.pack("<HHH", 0, 1, len(imgs))
        entries, blobs = b"", b""
        offset = 6 + 16 * len(imgs)
        for (w, h, cc, planes, bpp, blob) in imgs:
            entries += struct.pack("<BBBBHHII", w, h, cc, 0, planes, bpp, len(blob), offset)
            offset += len(blob)
            blobs += blob
        with open(dst, "wb") as f:
            f.write(header + entries + blobs)
        print("已写出: %s (%d 字节)" % (dst, 6 + 16 * len(imgs) + len(blobs)))
        return 0
    finally:
        k32.FreeLibrary(hmod)


if __name__ == "__main__":
    sys.exit(main())
