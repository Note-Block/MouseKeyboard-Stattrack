"""把旧版 AHK（KMCounter.ini）的历史记录导入为新的 data 格式。

输出结构（1.3.0 起）：
  <目标 data 目录>\\按钮\\YYYY\\MM\\YYYYMMDD.dat
  <目标 data 目录>\\按钮\\total.dat

映射关系：
  keystrokes        -> keys
  lbcount/rbcount/mbcount -> lb/rb/mb
  xbcount（前进+后退合并）-> 全部计入 back（无法拆分）
  wheel（上+下合并）      -> 一半计入 wheelUp、一半计入 wheelDown
  move              -> moveM
  scNNN             -> kc[NNN]（两边都用 scancode | 扩展位<<8）

用法：
    python tools/import_legacy.py <KMCounter.ini> <目标 data 目录>
"""
import os
import re
import struct
import sys

MAGIC = b"MKST"
VERSION = 2


def read_ini(path):
    with open(path, "rb") as f:
        blob = f.read()
    if blob.startswith(b"\xff\xfe") or blob.startswith(b"\xfe\xff"):
        text = blob.decode("utf-16", errors="ignore")
    elif blob.startswith(b"\xef\xbb\xbf"):
        text = blob.decode("utf-8-sig", errors="ignore")
    else:
        text = blob.decode("utf-8", errors="ignore")
    sections = {}
    cur = None
    for raw in text.splitlines():
            line = raw.strip()
            if not line or line.startswith(";"):
                continue
            if line.startswith("[") and line.endswith("]"):
                cur = line[1:-1].strip()
                sections.setdefault(cur, {})
                continue
            if cur is None or "=" not in line:
                continue
            k, v = line.split("=", 1)
            sections[cur][k.strip()] = v.strip()
    return sections


def section_counts(sec):
    kc = [0] * 512
    keys = 0
    for k, v in sec.items():
        m = re.fullmatch(r"sc(\d+)", k)
        if not m:
            continue
        idx = int(m.group(1))
        if 0 <= idx < 512:
            try:
                kc[idx] += int(float(v))
            except ValueError:
                pass
    def num(name):
        try:
            return int(float(sec.get(name, "0") or 0))
        except ValueError:
            return 0
    keys = num("keystrokes")
    lb = num("lbcount")
    rb = num("rbcount")
    mb = num("mbcount")
    xb = num("xbcount")
    wheel = num("wheel")
    try:
        move = float(sec.get("move", "0") or 0)
    except ValueError:
        move = 0.0
    wup = wheel // 2
    wdn = wheel - wup
    return keys, lb, rb, mb, xb, wup, wdn, move, kc


def day_path(out_dir, name):
    """按新目录结构返回日文件路径：<data>\\按钮\\YYYY\\MM\\YYYYMMDD.dat"""
    path = os.path.join(out_dir, "按钮", name[:4], name[4:6], f"{name}.dat")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    return path


def build_blob(day_key, keys, lb, rb, mb, back, wup, wdn, move, kc):
    header = struct.pack(
        "<4sIIIQQQQQQQQdd",
        MAGIC, VERSION, day_key, 0,
        keys, lb, rb, mb, back, 0, wup, wdn, move, 0.0,
    )
    assert len(header) == 96, len(header)
    return header + struct.pack("<512Q", *kc)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    ini_path, out_dir = sys.argv[1], sys.argv[2]
    # 距离换算：旧版按“屏幕物理宽度/屏幕像素”算，新版按 DPI 算。
    # 把旧数据折算成新 DPI 下的等效距离，保证历史与今后可比。
    dpi = float(sys.argv[3]) if len(sys.argv) > 3 else 400.0
    screen_w = float(sys.argv[4]) if len(sys.argv) > 4 else 2560.0
    sections = read_ini(ini_path)
    try:
        old_mm = float(sections.get("devicecaps", {}).get("w", "620") or 620)
    except ValueError:
        old_mm = 620.0
    scale = (screen_w * 25.4) / (old_mm * dpi) if old_mm > 0 and dpi > 0 else 1.0
    print(f"距离折算系数 = {scale:.4f}（旧: {old_mm:.0f}mm/{screen_w:.0f}px → 新: DPI {dpi:.0f}）")
    os.makedirs(out_dir, exist_ok=True)

    day_re = re.compile(r"^\d{8}$")
    # 先收集所有日数据，剔除明显异常的移动距离（旧版本偶发的坏值，
    # 例如单日 48 万米），用正常日的中位数替换，保证热力图不被单日带偏。
    parsed = []
    for name, sec in sorted(sections.items()):
        if not day_re.fullmatch(name):
            continue
        keys, lb, rb, mb, xb, wup, wdn, move, kc = section_counts(sec)
        parsed.append((name, keys, lb, rb, mb, xb, wup, wdn, move, kc))

    moves = sorted(m for _, _, _, _, _, _, _, _, m, _ in parsed)
    valid = [m for m in moves if m <= 15000.0]
    median = valid[len(valid) // 2] if valid else 0.0
    fixed_days = []
    for p in parsed:
        if p[8] > 15000.0:
            fixed_days.append((p[0], p[8], median))

    written = 0
    total = [0] * 8
    total_kc = [0] * 512
    total_move = 0.0
    total_corrupt_scaled = 0.0
    total_fixed_scaled = 0.0
    fixed_map = {d: (orig, rep) for d, orig, rep in fixed_days}
    for name, keys, lb, rb, mb, xb, wup, wdn, move, kc in parsed:
        if name in fixed_map:
            move = fixed_map[name][1]
            total_corrupt_scaled += fixed_map[name][0] * scale
            total_fixed_scaled += fixed_map[name][1] * scale
        move *= scale
        blob = build_blob(int(name), keys, lb, rb, mb, xb, wup, wdn, move, kc)
        with open(day_path(out_dir, name), "wb") as f:
            f.write(blob)
        written += 1
        for i, v in enumerate((keys, lb, rb, mb, xb, 0, wup, wdn)):
            total[i] += v
        total_move += move
        for i in range(512):
            total_kc[i] += kc[i]
    if fixed_days:
        print(f"修正 {len(fixed_days)} 天异常移动距离：")
        for d, orig, rep in fixed_days:
            print(f"  {d}: {orig:.0f}m -> {rep:.0f}m")

    # 总计 = 所有日文件之和（与日历口径一致；旧版 [total] 段的距离含坏值，不采用）
    if "total" in sections:
        tk, tlb, trb, tmb, txb, twup, twdn, tmove, tkc = section_counts(sections["total"])
        print(f"（旧版 [total] 段：keys={tk} move={tmove:.0f}m；本工具按日文件重算）")
    blob = build_blob(0, total[0], total[1], total[2], total[3], total[4], total[6], total[7],
                      total_move, total_kc)
    button_dir = os.path.join(out_dir, "按钮")
    os.makedirs(button_dir, exist_ok=True)
    with open(os.path.join(button_dir, "total.dat"), "wb") as f:
        f.write(blob)

    print(f"imported {written} day files -> {button_dir}\\YYYY\\MM\\")
    print(f"total: keys={total[0]} lb={total[1]} rb={total[2]} mb={total[3]} "
          f"back={total[4]} wheelUp={total[6]} wheelDown={total[7]} move={total_move:.2f}m")
    return 0


if __name__ == "__main__":
    sys.exit(main())
