# -*- coding: utf-8 -*-
# 解析 res/icons/*.svg 的 path，展平成多边形轮廓，输出 C++ 头文件（矢量绘制用）+ 渲染 PNG 校验
import re, math, os

ICONS = ["github", "bilibili", "email", "telegram", "x"]
BASE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(BASE, "res", "icons")
OUT_H = os.path.join(BASE, "src", "ui", "about_icons.h")
OUT_PNG = os.path.join(BASE, "build", "icons_check")

NUM = re.compile(r'[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?')
CMD = re.compile(r'([MmLlHhVvCcSsQqTtAaZz])')

def tokenize(d):
    out = []
    pos = 0
    for m in re.finditer(r'([MmLlHhVvCcSsQqTtAaZz])|([-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?)', d):
        if m.group(1):
            out.append(m.group(1))
        else:
            out.append(float(m.group(2)))
    return out

def bez(p0, p1, p2, p3, n):
    pts = []
    for i in range(1, n + 1):
        t = i / n
        mt = 1 - t
        x = mt*mt*mt*p0[0] + 3*mt*mt*t*p1[0] + 3*mt*t*t*p2[0] + t*t*t*p3[0]
        y = mt*mt*mt*p0[1] + 3*mt*mt*t*p1[1] + 3*mt*t*t*p2[1] + t*t*t*p3[1]
        pts.append((x, y))
    return pts

def quad(p0, p1, p2, n):
    pts = []
    for i in range(1, n + 1):
        t = i / n
        mt = 1 - t
        x = mt*mt*p0[0] + 2*mt*t*p1[0] + t*t*p2[0]
        y = mt*mt*p0[1] + 2*mt*t*p1[1] + t*t*p2[1]
        pts.append((x, y))
    return pts

def arc_to_beziers(x1, y1, rx, ry, phi_deg, large, sweep, x2, y2):
    # SVG arc -> list of cubic bezier control points (p0,p1,p2,p3)
    phi = math.radians(phi_deg)
    dx = (x1 - x2) / 2.0
    dy = (y1 - y2) / 2.0
    x1p = math.cos(phi)*dx + math.sin(phi)*dy
    y1p = -math.sin(phi)*dx + math.cos(phi)*dy
    rx = abs(rx); ry = abs(ry)
    if rx == 0 or ry == 0:
        return [(x1, y1), (x2, y2), (x2, y2), (x2, y2)]
    lam = x1p*x1p/(rx*rx) + y1p*y1p/(ry*ry)
    if lam > 1:
        s = math.sqrt(lam); rx *= s; ry *= s
    sign = -1 if large == sweep else 1
    num = rx*rx*ry*ry - rx*rx*y1p*y1p - ry*ry*x1p*x1p
    den = rx*rx*y1p*y1p + ry*ry*x1p*x1p
    co = sign * math.sqrt(max(0.0, num/den)) if den != 0 else 0.0
    cxp = co * rx * y1p / ry
    cyp = -co * ry * x1p / rx
    cx = math.cos(phi)*cxp - math.sin(phi)*cyp + (x1 + x2)/2.0
    cy = math.sin(phi)*cxp + math.cos(phi)*cyp + (y1 + y2)/2.0
    def ang(ux, uy, vx, vy):
        d = (ux*vx + uy*vy) / (math.hypot(ux, uy)*math.hypot(vx, vy)+1e-12)
        d = max(-1.0, min(1.0, d))
        a = math.acos(d)
        if ux*vy - uy*vx < 0: a = -a
        return a
    theta1 = ang(1, 0, (x1p-cxp)/rx, (y1p-cyp)/ry)
    dtheta = ang((x1p-cxp)/rx, (y1p-cyp)/ry, (-x1p-cxp)/rx, (-y1p-cyp)/ry)
    if not sweep and dtheta > 0: dtheta -= 2*math.pi
    elif sweep and dtheta < 0: dtheta += 2*math.pi
    nseg = max(1, int(math.ceil(abs(dtheta) / (math.pi/2))))
    out = []
    for i in range(nseg):
        t0 = theta1 + dtheta * i / nseg
        t1 = theta1 + dtheta * (i+1) / nseg
        def pt(t):
            return (cx + rx*math.cos(t)*math.cos(phi) - ry*math.sin(t)*math.sin(phi),
                    cy + rx*math.cos(t)*math.sin(phi) + ry*math.sin(t)*math.cos(phi))
        p0 = pt(t0); p3 = pt(t1)
        dt = (t1 - t0) / 3.0
        def der(t):
            return (-rx*math.sin(t)*math.cos(phi) - ry*math.cos(t)*math.sin(phi),
                    -rx*math.sin(t)*math.sin(phi) + ry*math.cos(t)*math.cos(phi))
        d0 = der(t0); d1 = der(t1)
        p1 = (p0[0] + d0[0]*dt, p0[1] + d0[1]*dt)
        p2 = (p3[0] - d1[0]*dt, p3[1] - d1[1]*dt)
        out.append((p0, p1, p2, p3))
    return out

def parse_path(d, fill_rule_alt=True, steps=16):
    toks = tokenize(d)
    contours = []
    cur = None
    pt = (0.0, 0.0)
    start = (0.0, 0.0)
    last_ctrl = None
    last_cmd = None
    i = 0
    def new_contour(p):
        nonlocal cur
        cur = [p]
        contours.append(cur)
    def add(p):
        nonlocal cur
        if cur is None:
            new_contour(p)
        else:
            cur.append(p)
    while i < len(toks):
        t = toks[i]
        if isinstance(t, str):
            cmd = t; i += 1
        else:
            cmd = None  # implicit repeat of last_cmd
        if cmd is None:
            cmd = last_cmd
            if cmd is None: break
        rel = cmd.islower()
        C = cmd.upper()
        def num(k):
            nonlocal i
            v = toks[i]; i += 1
            return v
        if C == 'M':
            x = num(0); y = num(0)
            if rel: x += pt[0]; y += pt[1]
            pt = (x, y); start = pt
            new_contour(pt)
            last_cmd = 'l' if rel else 'L'
            last_ctrl = None
        elif C == 'L':
            x = num(0); y = num(0)
            if rel: x += pt[0]; y += pt[1]
            pt = (x, y); add(pt)
            last_ctrl = None
        elif C == 'H':
            x = num(0)
            if rel: x += pt[0]
            pt = (x, pt[1]); add(pt)
            last_ctrl = None
        elif C == 'V':
            y = num(0)
            if rel: y += pt[1]
            pt = (pt[0], y); add(pt)
            last_ctrl = None
        elif C == 'C':
            x1 = num(0); y1 = num(1); x2 = num(2); y2 = num(3); x = num(4); y = num(5)
            if rel:
                x1 += pt[0]; y1 += pt[1]; x2 += pt[0]; y2 += pt[1]; x += pt[0]; y += pt[1]
            p0 = pt; p1 = (x1, y1); p2 = (x2, y2); p3 = (x, y)
            for q in bez(p0, p1, p2, p3, steps): add(q)
            pt = p3; last_ctrl = p2
        elif C == 'S':
            x2 = num(0); y2 = num(1); x = num(2); y = num(3)
            if rel:
                x2 += pt[0]; y2 += pt[1]; x += pt[0]; y += pt[1]
            if last_cmd and last_cmd.upper() in ('C', 'S') and last_ctrl is not None:
                p1 = (2*pt[0]-last_ctrl[0], 2*pt[1]-last_ctrl[1])
            else:
                p1 = pt
            p0 = pt; p2 = (x2, y2); p3 = (x, y)
            for q in bez(p0, p1, p2, p3, steps): add(q)
            pt = p3; last_ctrl = p2
        elif C == 'Q':
            x1 = num(0); y1 = num(1); x = num(2); y = num(3)
            if rel:
                x1 += pt[0]; y1 += pt[1]; x += pt[0]; y += pt[1]
            p0 = pt; p1 = (x1, y1); p2 = (x, y)
            for q in quad(p0, p1, p2, steps): add(q)
            pt = p2; last_ctrl = p1
        elif C == 'T':
            x = num(0); y = num(1)
            if rel: x += pt[0]; y += pt[1]
            if last_cmd and last_cmd.upper() in ('Q', 'T') and last_ctrl is not None:
                p1 = (2*pt[0]-last_ctrl[0], 2*pt[1]-last_ctrl[1])
            else:
                p1 = pt
            p0 = pt; p2 = (x, y)
            for q in quad(p0, p1, p2, steps): add(q)
            pt = p2; last_ctrl = p1
        elif C == 'A':
            rx = num(0); ry = num(1); phi = num(2); large = num(3); sweep = num(4); x = num(5); y = num(6)
            if rel: x += pt[0]; y += pt[1]
            segs = arc_to_beziers(pt[0], pt[1], rx, ry, phi, bool(large), bool(sweep), x, y)
            for (a,b,c,e) in segs:
                for q in bez(a,b,c,e,steps): add(q)
            pt = (x, y); last_ctrl = None
        elif C == 'Z':
            if cur is not None and cur:
                # 闭合：回到起点
                if cur[-1] != start:
                    cur.append(start)
            pt = start
            cur = None
            last_ctrl = None
        last_cmd = ('l' if rel else 'L') if C == 'M' else cmd
        # 防止死循环
        if i > 0 and toks[i-1] == cmd and cmd is not None:
            pass
    return contours

def load_svg(path):
    txt = open(path, encoding="utf-8").read()
    ds = []
    for m in re.finditer(r'<path\b([^>]*)>', txt):
        attrs = m.group(1)
        dm = re.search(r'\bd="([^"]*)"', attrs)
        if not dm:
            continue
        if re.search(r'fill\s*=\s*"none"', attrs):
            continue
        ds.append(dm.group(1))
    if not ds:
        raise RuntimeError("no drawable path in " + path)
    d = " ".join(ds)
    vb = re.search(r'viewBox="([^"]*)"', txt)
    vx = vy = None
    vw = vh = 24.0
    if vb:
        parts = [float(x) for x in vb.group(1).replace(',', ' ').split()]
        if len(parts) == 4:
            vx, vy, vw, vh = parts
    return d, vx, vy, vw, vh

def main():
    os.makedirs(OUT_PNG, exist_ok=True)
    all_icons = {}
    for name in ICONS:
        d, vx, vy, vw, vh = load_svg(os.path.join(SRC, name + ".svg"))
        contours = parse_path(d)
        # 归一化到 0..1
        norm = []
        for c in contours:
            cc = []
            for (x, y) in c:
                nx = (x - (vx or 0)) / vw
                ny = (y - (vy or 0)) / vh
                cc.append((nx, ny))
            if len(cc) >= 3:
                norm.append(cc)
        all_icons[name] = norm
        print(name, "contours", len(norm), "pts", sum(len(c) for c in norm))
        # 渲染 PNG 校验（白底黑图，256px）
        from PIL import Image, ImageDraw
        S = 256
        img = Image.new("L", (S, S), 0)
        dr = ImageDraw.Draw(img)
        for c in norm:
            pts = [(int(x*S), int(y*S)) for (x, y) in c]
            if len(pts) >= 3:
                dr.polygon(pts, fill=255)
        img.save(os.path.join(OUT_PNG, name + ".png"))
    # 输出头文件
    lines = []
    lines.append("// 由 tools/svg_to_polys.py 从 res/icons/*.svg 生成，勿手改")
    lines.append("#pragma once")
    lines.append("")
    lines.append("namespace about_icons {")
    lines.append("struct Poly { const float* pts; int n; };")
    lines.append("")
    for name in ICONS:
        norm = all_icons[name]
        for ci, c in enumerate(norm):
            arr = ", ".join("%.4ff,%.4ff" % (x, y) for (x, y) in c)
            lines.append("static const float %s_%d[] = {%s};" % (name, ci, arr))
        lines.append("static const Poly %s_polys[] = {%s};" %
                     (name, ", ".join("{%s_%d, %d}" % (name, ci, len(c)) for ci, c in enumerate(norm))))
        lines.append("static const int %s_count = %d;" % (name, len(norm)))
        lines.append("")
    lines.append("inline const Poly* Polys(int kind, int& count) {")
    lines.append("    switch (kind) {")
    for ki, name in enumerate(ICONS):
        lines.append("        case %d: count = %s_count; return %s_polys;" % (ki, name, name))
    lines.append("        default: count = 0; return nullptr;")
    lines.append("    }")
    lines.append("}")
    lines.append("")
    lines.append("} // namespace about_icons")
    open(OUT_H, "w", encoding="utf-8", newline="\n").write("\n".join(lines))
    print("wrote", OUT_H)

main()
