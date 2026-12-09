"""读取指定目录下的日文件并打印统计（自测用）"""
import struct
import sys
from datetime import date

TARGET = sys.argv[1] if len(sys.argv) > 1 else r"D:\KMCounter\dist\data"
day = sys.argv[2] if len(sys.argv) > 2 else date.today().strftime("%Y%m%d")
path = f"{TARGET}\\{day}.dat"
with open(path, "rb") as f:
    blob = f.read()
magic, ver, dk, pad, keys, lb, rb, mb, x1, x2, wu, wd, mm, pm = struct.unpack_from(
    "<4sIIIQQQQQQQQdd", blob, 0
)
kc = struct.unpack_from("<512Q", blob, 96)
print(f"file={path} magic={magic} ver={ver} day={dk}")
print(f"keys={keys} lb={lb} rb={rb} mb={mb} back={x1} forward={x2} wheelUp={wu} wheelDown={wd}")
print(f"moveM={mm:.4f} (reserved={pm:.4f})")
top = sorted(((v, i) for i, v in enumerate(kc) if v), reverse=True)[:8]
print("top keys:", [(hex(i), v) for v, i in top])
