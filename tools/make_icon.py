"""生成应用图标 res/app.ico（暗色 + 浅蓝热力键位 + 鼠标剪影）"""
from PIL import Image, ImageDraw

BG = (0x1a, 0x1b, 0x26, 255)
PRIMARY = (0x29, 0x35, 0x5a, 255)
BORDER = (0xa9, 0xaf, 0xcd, 255)
TEXT = (0xcd, 0xd2, 0xe6, 255)


def heat(t):
    t = max(0.0, min(1.0, t))
    hot = tuple(round(PRIMARY[i] + (BORDER[i] - PRIMARY[i]) * 0.38) for i in range(3)) + (255,)
    return tuple(round(BG[i] + (hot[i] - BG[i]) * t) for i in range(3)) + (255,)


def make(size=1024):
    S = size
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    r = int(S * 0.20)
    # 背景圆角方块
    d.rounded_rectangle([0, 0, S - 1, S - 1], radius=r, fill=BG, outline=PRIMARY, width=max(2, S // 64))

    # 键位热力图（3 行）
    pad = int(S * 0.14)
    gap = int(S * 0.028)
    key = int((S * 0.56 - pad - 3 * gap) / 4)
    colors = [
        [0.25, 0.45, 0.70, 0.95],
        [0.40, 0.85, 0.30, 0.60],
        [1.00, 0.55, 0.20, 0.35],
    ]
    top = int(S * 0.30)
    for row in range(3):
        for col in range(4):
            x = pad + col * (key + gap)
            y = top + row * (key + gap)
            rr = max(2, key // 5)
            if row == 2 and col in (0, 1):
                continue
            d.rounded_rectangle([x, y, x + key, y + key], radius=rr, fill=heat(colors[row][col]),
                                outline=BORDER, width=max(1, S // 300))
    # 空格键
    y = top + 2 * (key + gap)
    d.rounded_rectangle([pad, y, pad + 2 * key + gap, y + key], radius=max(2, key // 5),
                        fill=heat(0.12), outline=BORDER, width=max(1, S // 300))

    # 鼠标剪影（右下）
    mx0 = int(S * 0.70)
    my0 = int(S * 0.52)
    mw = int(S * 0.17)
    mh = int(S * 0.28)
    d.rounded_rectangle([mx0, my0, mx0 + mw, my0 + mh], radius=mw // 2, fill=heat(0.0),
                        outline=BORDER, width=max(2, S // 200))
    d.line([mx0 + mw // 2, my0, mx0 + mw // 2, my0 + mh // 3], fill=BORDER, width=max(2, S // 260))
    # 左键高亮
    d.pieslice([mx0, my0, mx0 + mw, my0 + 2 * (mh // 3)], 180, 270, fill=TEXT)

    # 有：把热力最高的一格点亮成文字色轮廓，增强识别
    d.rounded_rectangle([pad + 3 * (key + gap), top, pad + 3 * (key + gap) + key, top + key],
                        radius=max(2, key // 5), outline=TEXT, width=max(2, S // 260))
    return img


def main():
    sizes = [16, 24, 32, 48, 64, 128, 256]
    base = make(1024)
    imgs = [base.resize((s, s), Image.LANCZOS) for s in sizes]
    base.save(r"D:\KMCounter\res\app.ico", format="ICO", sizes=[(s, s) for s in sizes])
    base.resize((256, 256), Image.LANCZOS).save(r"D:\KMCounter\res\icon_preview.png")
    print("ok", sizes)


if __name__ == "__main__":
    main()
