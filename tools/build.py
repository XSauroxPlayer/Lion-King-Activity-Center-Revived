r"""Builds the game folder from the original disc image, read directly (no mounting, no installer).

    python tools/build.py [--image "iso/re leone.img"] [--out game]

The disc (Italian, CloneCD image: one MODE1/2352 data track) holds the game loose: LKAC.EXE (16-bit Windows, 1996),
its DLLs, *.INF lists and the folders BACKGND, ICON, IMAGES, MOVIE, SOUNDS. Its setup copied the program to
C:\DISNEY\LKAC, installed Video for Windows and two fonts; here everything goes into one folder.

Layout of the game folder:
    LionKingActivityCenter.exe     our launcher (the disc's ACTIVITY.ICO as its icon)
    LionKingActivityCenter.ini     the port's settings
    README-Revived.txt
    LKAC\              the program and its data
    otvdm\             otvdm (winevdm) v0.9.0, which runs 16-bit programs, without its installer files; our
                       winmm.dll and the Visual C++ runtime it needs; otvdm\WINDOWS\ is the program's Windows folder
                       (LKAC.INI: users and settings)
Needs the wrapper built (build.bat).
"""
import argparse
import ctypes
import hashlib
import shutil
import struct
import sys
import urllib.request
import zipfile
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
IMAGE = ROOT / "iso" / "re leone.img"
OTVDM_ZIP = ROOT / "third_party" / "otvdm" / "otvdm-v0.9.0.zip"
OTVDM_URL = "https://github.com/otya128/winevdm/releases/download/v0.9.0/otvdm-v0.9.0.zip"
OTVDM_SHA256 = "842b11aed5fa81f3e1d4272e0ee7d37f1a5a8f936de825309dda672835e16fd4"
BUILD = ROOT / "wrapper" / "build" / "Release"

# the program's files in the disc's top folder; the rest there is the setup, Video for Windows, OLE and the autorun
PROGRAM = ["LKAC.EXE", "LKACDATA.DLL", "GRYPHMIX.DLL", "GRYPHMIX.INI", "HELP.INF", "JUNGLE.INF", "MAGICPL.INF",
           "MAINMAP.INF", "RAFIKI.INF", "SHADOW.INF", "FAJM____.TTF"]
FOLDERS = ["BACKGND/", "ICON/", "IMAGES/", "MOVIE/", "SOUNDS/"]
# otvdm's own installer (it would register otvdm for every 16-bit program in Windows) and its manual stay out
OTVDM_SKIP = {"install.inf", "installw.inf", "install.lnk", "install (no console).lnk", "uninstall.reg"}
REQUIRED = ["LionKingActivityCenter.exe", "LionKingActivityCenter.ini", "README-Revived.txt",
            *("LKAC/" + p for p in PROGRAM), "LKAC/HYENRG__.TTF", "LKAC/MOVIE/INTRO.AVI", "LKAC/SOUNDS/XRTV115A.WAV", "otvdm/otvdmw.exe",
            "otvdm/libwine.dll", "otvdm/winmm.dll", "otvdm/vcruntime140.dll", "otvdm/dll/krnl386.exe16",
            "otvdm/LICENSE", "otvdm/README.txt"]


class Disc:
    """ISO 9660 file system of a raw (2352 bytes a sector) MODE1 image"""

    def __init__(self, path):
        self.f = open(path, "rb")
        self.raw = 2352 if Path(path).stat().st_size % 2352 == 0 else 2048
        pvd = self.read(16, 2048)
        if pvd[1:6] != b"CD001":
            raise ValueError(f"{path}: no ISO 9660 file system")
        self.files = {}  # "IMAGES/MAP/ACTIVITY.INF" -> (sector, size)
        self.walk(pvd[156:190], "")

    def read(self, sector, size):
        out = bytearray()
        while len(out) < size:
            self.f.seek(sector * self.raw + (16 if self.raw == 2352 else 0))
            out += self.f.read(2048)
            sector += 1
        return bytes(out[:size])

    def walk(self, record, prefix):
        sector, size = struct.unpack_from("<I", record, 2)[0], struct.unpack_from("<I", record, 10)[0]
        data = self.read(sector, size)
        i = 0
        while i < len(data):
            n = data[i]
            if n == 0:  # records do not cross sectors: the rest of this one is empty
                i = (i // 2048 + 1) * 2048
                continue
            rec = data[i:i + n]
            name = rec[33:33 + rec[32]]
            if name not in (b"\0", b"\1"):
                name = name.decode("ascii").split(";")[0].rstrip(".")
                if rec[25] & 2:
                    self.walk(rec, prefix + name + "/")
                else:
                    self.files[prefix + name] = struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]
            i += n

    def file(self, path):
        sector, size = self.files[path]
        return self.read(sector, size)


def szdd(data):
    """a file compressed with Microsoft's COMPRESS.EXE (SZDD: LZSS, 4096 bytes window)"""
    if data[:10] != b"SZDD\x88\xf0\x27\x33A" + data[9:10]:
        raise ValueError("not an SZDD file")
    size = struct.unpack_from("<I", data, 10)[0]
    window, pos, out, i = bytearray(b" " * 4096), 4096 - 16, bytearray(), 14
    while i < len(data) and len(out) < size:
        flags = data[i]
        i += 1
        for bit in range(8):
            if i >= len(data) or len(out) >= size:
                break
            if flags >> bit & 1:
                run = data[i:i + 1]
                i += 1
            else:
                start, count = data[i] | (data[i + 1] & 0xF0) << 4, (data[i + 1] & 15) + 3
                i += 2
                run = None
            for k in range(1 if run else count):
                c = run[0] if run else window[(start + k) & 4095]
                window[pos] = c
                pos = (pos + 1) & 4095
                out.append(c)
    if len(out) != size:
        raise ValueError("SZDD file cut short")
    return bytes(out)


def set_icon(exe, ico):
    """ico (an .ico file's bytes) becomes the icon of exe (resources RT_ICON 1.., RT_GROUP_ICON 1)"""
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.BeginUpdateResourceW.restype = wintypes.HANDLE
    k32.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
    k32.UpdateResourceW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD, ctypes.c_char_p, wintypes.DWORD]
    k32.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
    _, kind, count = struct.unpack_from("<HHH", ico)
    if kind != 1 or not count:
        raise ValueError("not an icon file")
    h = k32.BeginUpdateResourceW(str(exe), False)
    if not h:
        raise ctypes.WinError(ctypes.get_last_error())
    group = struct.pack("<HHH", 0, 1, count)
    for i in range(count):
        w, ht, colors, res, planes, bpp, size, offset = struct.unpack_from("<BBBBHHII", ico, 6 + 16 * i)
        image = ico[offset:offset + size]
        if not k32.UpdateResourceW(h, 3, i + 1, 0, image, len(image)):  # RT_ICON
            raise ctypes.WinError(ctypes.get_last_error())
        group += struct.pack("<BBBBHHIH", w, ht, colors, res, planes, bpp, size, i + 1)
    if not k32.UpdateResourceW(h, 14, 1, 0, group, len(group)):  # RT_GROUP_ICON
        raise ctypes.WinError(ctypes.get_last_error())
    if not k32.EndUpdateResourceW(h, False):
        raise ctypes.WinError(ctypes.get_last_error())


def otvdm_zip():
    """otvdm's release, downloaded once into third_party\\otvdm (GPL-2.0, https://github.com/otya128/winevdm)"""
    if not OTVDM_ZIP.exists():
        print(f"downloading {OTVDM_URL}")
        OTVDM_ZIP.parent.mkdir(parents=True, exist_ok=True)
        part = OTVDM_ZIP.with_suffix(".part")
        with urllib.request.urlopen(OTVDM_URL) as r:
            part.write_bytes(r.read())
        part.replace(OTVDM_ZIP)
    digest = hashlib.sha256(OTVDM_ZIP.read_bytes()).hexdigest()
    if digest != OTVDM_SHA256:
        raise ValueError(f"{OTVDM_ZIP}: SHA-256 {digest}, expected {OTVDM_SHA256}")
    return OTVDM_ZIP


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.stat().st_size == len(data) and path.read_bytes() == data:
        return False
    path.write_bytes(data)
    return True


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--image", type=Path, default=IMAGE, help="the disc image (.img of CloneCD, .bin or .iso)")
    ap.add_argument("--out", type=Path, default=ROOT / "game")
    args = ap.parse_args()
    out = args.out
    if not args.image.exists():
        print(f"disc image not found: {args.image}", file=sys.stderr)
        return 1

    disc = Disc(args.image)
    if any(p not in disc.files for p in PROGRAM):
        print(f"{args.image}: no LKAC.EXE: not the disc of the Lion King Activity Center?", file=sys.stderr)
        return 1
    game = PROGRAM + [p for p in sorted(disc.files) if p.startswith(tuple(FOLDERS))]
    n = sum(write(out / "LKAC" / p, disc.file(p)) for p in game)
    n += write(out / "LKAC" / "HYENRG__.TTF", szdd(disc.file("HYENRG__.TT_")))
    # the voice of "do you want to save your work?" has the wrong extension on the disc: the program asks for the .WAV
    n += write(out / "LKAC" / "SOUNDS" / "XRTV115A.WAV", disc.file("SOUNDS/XRTV115A.DEI"))
    print(f"{out / 'LKAC'}: {n} of {len(game) + 2} files written")

    with zipfile.ZipFile(otvdm_zip()) as z:
        for info in z.infolist():
            rel = info.filename.split("/", 1)[1] if "/" in info.filename else ""
            if not rel or info.is_dir() or rel in OTVDM_SKIP:
                continue
            write(out / "otvdm" / rel, z.read(info))
    vcrt = Path(r"C:\Windows\SysWOW64\vcruntime140.dll")  # otvdm is built with Visual C++: its 32-bit runtime
    if not vcrt.exists():
        print(f"{vcrt} not found (Visual C++ 2015-2022 x86 runtime)", file=sys.stderr)
        return 1
    shutil.copy2(vcrt, out / "otvdm" / vcrt.name)
    for src, dst in [(BUILD / "winmm.dll", out / "otvdm" / "winmm.dll"), (BUILD / "LionKingActivityCenter.exe", out / "LionKingActivityCenter.exe"),
                     (ROOT / "LionKingActivityCenter.ini", out / "LionKingActivityCenter.ini"),
                     (ROOT / "docs" / "README-Revived.txt", out / "README-Revived.txt")]:
        if not src.exists():
            print(f"{src} not found (build.bat first)", file=sys.stderr)
            return 1
        if dst.name == "LionKingActivityCenter.ini" and dst.exists():
            continue  # the player's settings stay
        shutil.copy2(src, dst)
    set_icon(out / "LionKingActivityCenter.exe", disc.file("ACTIVITY.ICO"))

    missing = [r for r in REQUIRED if not (out / r).exists()]
    if missing:
        print(f"missing in {out}: {', '.join(missing)}", file=sys.stderr)
        return 1
    print(f"{out}: ready (LionKingActivityCenter.exe)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
