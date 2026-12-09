"""把 res/icon.png 转成多尺寸 res/app.ico"""
from PIL import Image

SRC = r"D:\KMCounter\res\icon.png"
OUT = r"D:\KMCounter\res\app.ico"
SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]


def main():
    img = Image.open(SRC).convert("RGBA")
    # 保证是正方形
    w, h = img.size
    if w != h:
        side = min(w, h)
        img = img.crop(((w - side) // 2, (h - side) // 2, (w - side) // 2 + side,
                        (h - side) // 2 + side))
    base = img.resize((256, 256), Image.LANCZOS)
    base.save(OUT, format="ICO", sizes=[(s, s) for s in SIZES])
    print("wrote", OUT, SIZES)


if __name__ == "__main__":
    main()
