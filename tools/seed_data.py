"""生成测试用的历史数据（写入 <target>/data 下的日文件和 total.dat）

用法：
    python tools/seed_data.py D:\\KMCounter\\dist\\data [天数]

注意：仅用于预览界面效果，正式使用前请删除 data 目录。
"""
import math
import os
import random
import struct
import sys
from datetime import date, timedelta

MAGIC = b"MKST"
VERSION = 2

# 常用键：扫描码
KEY_SC = {
    "esc": 0x01, "`": 0x29, "1": 0x02, "2": 0x03, "3": 0x04, "4": 0x05, "5": 0x06,
    "6": 0x07, "7": 0x08, "8": 0x09, "9": 0x0A, "0": 0x0B, "-": 0x0C, "=": 0x0D,
    "back": 0x0E, "tab": 0x0F, "q": 0x10, "w": 0x11, "e": 0x12, "r": 0x13, "t": 0x14,
    "y": 0x15, "u": 0x16, "i": 0x17, "o": 0x18, "p": 0x19, "[": 0x1A, "]": 0x1B,
    "\\": 0x2B, "caps": 0x3A, "a": 0x1E, "s": 0x1F, "d": 0x20, "f": 0x21, "g": 0x22,
    "h": 0x23, "j": 0x24, "k": 0x25, "l": 0x26, ";": 0x27, "'": 0x28, "enter": 0x1C,
    "lshift": 0x2A, "z": 0x2C, "x": 0x2D, "c": 0x2E, "v": 0x2F, "b": 0x30, "n": 0x31,
    "m": 0x32, ",": 0x33, ".": 0x34, "/": 0x35, "rshift": 0x36, "lctrl": 0x1D,
    "lwin": 0x5B | 0x100, "lalt": 0x38, "space": 0x39, "ralt": 0x38 | 0x100,
    "rwin": 0x5C | 0x100, "menu": 0x5D | 0x100, "rctrl": 0x1D | 0x100,
    "up": 0x48 | 0x100, "down": 0x50 | 0x100, "left": 0x4B | 0x100, "right": 0x4D | 0x100,
    "ins": 0x52 | 0x100, "home": 0x47 | 0x100, "pgup": 0x49 | 0x100,
    "del": 0x53 | 0x100, "end": 0x4F | 0x100, "pgdn": 0x51 | 0x100,
}
for i in range(1, 13):
    KEY_SC[f"f{i}"] = 0x3A + i  # F1=0x3B


BASE_WEIGHT = {
    "space": 9.0, "e": 5.0, "a": 4.2, "s": 4.0, "d": 4.1, "f": 3.6, "g": 3.0, "h": 3.2,
    "j": 3.0, "k": 2.9, "l": 3.1, "r": 4.0, "t": 3.8, "u": 3.0, "i": 3.9, "o": 3.6,
    "n": 3.2, "m": 2.8, "c": 3.4, "v": 2.4, "b": 2.2, "x": 2.0, "z": 1.2, "q": 1.6,
    "w": 2.6, "y": 2.8, "p": 2.6, "enter": 3.4, "back": 3.0, "lshift": 3.2, "rshift": 2.4,
    "tab": 1.4, "caps": 1.0, "lctrl": 2.2, "rctrl": 1.0, "lalt": 1.0, "ralt": 0.5,
    "up": 1.2, "down": 1.2, "left": 1.0, "right": 1.0, "del": 1.0, "esc": 0.6,
    "`": 0.2, "1": 0.7, "2": 0.7, "3": 0.6, "4": 0.5, "5": 0.5, "6": 0.5, "7": 0.5,
    "8": 0.5, "9": 0.5, "0": 0.6, "-": 0.7, "=": 0.5, "[": 0.4, "]": 0.4, "\\": 0.3,
    ";": 0.6, "'": 0.5, ",": 0.9, ".": 0.9, "/": 0.5, "lwin": 0.4, "menu": 0.1,
    "home": 0.6, "end": 0.6, "pgup": 0.4, "pgdn": 0.4, "ins": 0.1,
}

# 用户常用键加权：z x d f j k w s a
for _k in ("z", "x", "d", "f", "j", "k", "w", "s", "a"):
    BASE_WEIGHT[_k] = BASE_WEIGHT.get(_k, 1.0) * 3.2


def make_day(day: date, rng: random.Random):
    weekend = day.weekday() >= 5
    scale = 0.55 if weekend else 1.0
    kc = [0] * 512
    total_keys = 0
    for name, w in BASE_WEIGHT.items():
        sc = KEY_SC[name]
        n = max(0, int(abs(rng.gauss(w, w * 0.35)) * 120 * scale))
        kc[sc] += n
        total_keys += n
    # 少量随机额外键
    for _ in range(40):
        sc = rng.randrange(1, 0x60)
        if rng.random() < 0.3:
            sc |= 0x100
        n = rng.randrange(0, 120)
        kc[sc] += n
        total_keys += n

    clicks = int(rng.gauss(900 * scale, 300 * scale))
    clicks = max(50, clicks)
    lb = int(clicks * 0.55)
    rb = int(clicks * 0.28)
    mb = int(clicks * 0.03)
    x1 = int(clicks * 0.08)
    x2 = int(clicks * 0.06)
    wheel_u = int(abs(rng.gauss(1200 * scale, 400 * scale)))
    wheel_d = int(abs(rng.gauss(1100 * scale, 380 * scale)))
    mouse_m = abs(rng.gauss(320 * scale, 90 * scale))
    pen_m = abs(rng.gauss(45 * scale, 30 * scale)) if rng.random() < 0.6 else 0.0

    header = struct.pack(
        "<4sIIIQQQQQQQQdd",
        MAGIC, VERSION, int(day.strftime("%Y%m%d")), 0,
        total_keys, lb, rb, mb, x1, x2, wheel_u, wheel_d, mouse_m, pen_m,
    )
    assert len(header) == 96, len(header)
    body = struct.pack("<512Q", *kc)
    return header + body, {
        "day": day, "keys": total_keys, "lb": lb, "rb": rb, "mb": mb, "x1": x1, "x2": x2,
        "wu": wheel_u, "wd": wheel_d, "mouse_m": mouse_m, "pen_m": pen_m, "kc": kc,
    }


def main():
    target = sys.argv[1] if len(sys.argv) > 1 else r"D:\KMCounter\dist\data"
    days = int(sys.argv[2]) if len(sys.argv) > 2 else 150
    os.makedirs(target, exist_ok=True)
    rng = random.Random(20261209)
    today = date.today()
    total = None
    for i in range(days, -1, -1):
        d = today - timedelta(days=i)
        blob, info = make_day(d, rng)
        # 新目录结构：<target>\按钮\YYYY\MM\YYYYMMDD.dat
        day_dir = os.path.join(target, "按钮", d.strftime("%Y"), d.strftime("%m"))
        os.makedirs(day_dir, exist_ok=True)
        name = os.path.join(day_dir, d.strftime("%Y%m%d") + ".dat")
        with open(name, "wb") as f:
            f.write(blob)
        if total is None:
            total = info
            total["kc"] = list(info["kc"])
            total["mouse_m"] = info["mouse_m"]
            total["pen_m"] = info["pen_m"]
        else:
            for k in ("keys", "lb", "rb", "mb", "x1", "x2", "wu", "wd"):
                total[k] += info[k]
            total["mouse_m"] += info["mouse_m"]
            total["pen_m"] += info["pen_m"]
            for j in range(512):
                total["kc"][j] += info["kc"][j]
    header = struct.pack(
        "<4sIIIQQQQQQQQdd", MAGIC, VERSION, 0, 0,
        total["keys"], total["lb"], total["rb"], total["mb"], total["x1"], total["x2"],
        total["wu"], total["wd"], total["mouse_m"], total["pen_m"],
    )
    button_dir = os.path.join(target, "按钮")
    os.makedirs(button_dir, exist_ok=True)
    with open(os.path.join(button_dir, "total.dat"), "wb") as f:
        f.write(header + struct.pack("<512Q", *total["kc"]))
    print("seeded", days + 1, "days into", button_dir)


if __name__ == "__main__":
    main()
