// make_ico.cpp —— 从 appicon 的动态绘制代码导出多尺寸 res/app.ico
//
// 用法（在仓库根目录）：
//   编译：见 tools/build_make_ico.bat
//   运行：build\make_ico.exe
//
// 用途：exe 的文件图标（资源管理器里看到的那个）只能是静态的，
//       用默认配色把新设计导出成 .ico，保证和运行时动态图标是同一套几何。

#include "../src/ui/appicon.h"
#include "../src/ui/theme.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <vector>
#include <cstdio>
#include <cstring>

#pragma comment(lib, "gdiplus.lib")

using namespace Gdiplus;

namespace {

const int kSizes[] = {16, 20, 24, 32, 40, 48, 64, 96, 128, 256};

bool GetPngBytes(const std::vector<unsigned char>& bgra, int w, int h,
                 std::vector<unsigned char>& out) {
    Bitmap bmp(w, h, PixelFormat32bppARGB);
    BitmapData bd{};
    Rect rc(0, 0, w, h);
    if (bmp.LockBits(&rc, ImageLockModeWrite, PixelFormat32bppARGB, &bd) != Ok) return false;
    for (int y = 0; y < h; ++y)
        std::memcpy((unsigned char*)bd.Scan0 + (size_t)y * bd.Stride,
                    bgra.data() + (size_t)y * w * 4, (size_t)w * 4);
    bmp.UnlockBits(&bd);

    CLSID clsid;
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    std::vector<unsigned char> info(size);
    auto* codecs = (ImageCodecInfo*)info.data();
    GetImageEncoders(num, size, codecs);
    bool found = false;
    for (UINT i = 0; i < num; ++i)
        if (wcscmp(codecs[i].MimeType, L"image/png") == 0) {
            clsid = codecs[i].Clsid;
            found = true;
            break;
        }
    if (!found) return false;

    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(nullptr, TRUE, &stream) != S_OK) return false;
    bool ok = bmp.Save(stream, &clsid, nullptr) == Ok;
    if (ok) {
        HGLOBAL hg = nullptr;
        GetHGlobalFromStream(stream, &hg);
        SIZE_T n = GlobalSize(hg);
        out.resize(n);
        void* p = GlobalLock(hg);
        std::memcpy(out.data(), p, n);
        GlobalUnlock(hg);
    }
    stream->Release();
    return ok;
}

bool ExtractIconBgra(HICON icon, int wantSize, std::vector<unsigned char>& bgra, int& w, int& h) {
    ICONINFO ii{};
    if (!GetIconInfo(icon, &ii)) return false;
    BITMAP bm{};
    GetObjectW(ii.hbmColor, sizeof(bm), &bm);
    w = bm.bmWidth;
    h = bm.bmHeight;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    bgra.assign((size_t)w * h * 4, 0);
    HDC dc = GetDC(nullptr);
    int lines = GetDIBits(dc, ii.hbmColor, 0, h, bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    (void)wantSize;
    return lines == h;
}

} // namespace

int wmain() {
    GdiplusStartupInput gsi;
    ULONG_PTR token = 0;
    if (GdiplusStartup(&token, &gsi, nullptr) != Ok) {
        std::printf("GDI+ 初始化失败\n");
        return 1;
    }

    theme::SetPalette(theme::DefaultPalette());
    theme::LoadHeatGradient();
    appicon::Build();

    struct Entry {
        int w, h;
        std::vector<unsigned char> png;
    };
    std::vector<Entry> entries;

    for (int s : kSizes) {
        HICON icon = appicon::ForSize(s);
        std::vector<unsigned char> bgra;
        int w = 0, h = 0;
        if (!icon || !ExtractIconBgra(icon, s, bgra, w, h)) {
            std::printf("跳过 %d（无法取位图）\n", s);
            continue;
        }
        Entry e;
        e.w = w;
        e.h = h;
        if (!GetPngBytes(bgra, w, h, e.png)) {
            std::printf("跳过 %d（PNG 编码失败）\n", s);
            continue;
        }
        entries.push_back(std::move(e));
    }
    appicon::Destroy();
    GdiplusShutdown(token);

    if (entries.empty()) {
        std::printf("没有可用图像\n");
        return 2;
    }

    FILE* f = nullptr;
    if (_wfopen_s(&f, L"res\\app.ico", L"wb") != 0 || !f) {
        std::printf("无法写入 res\\app.ico\n");
        return 3;
    }
    WORD count = (WORD)entries.size();
    WORD zero = 0, one = 1, planes = 1, bpp = 32;
    fwrite(&zero, 2, 1, f);
    fwrite(&one, 2, 1, f);
    fwrite(&count, 2, 1, f);

    DWORD offset = 6 + 16 * (DWORD)count;
    for (const auto& e : entries) {
        BYTE bw = (BYTE)(e.w >= 256 ? 0 : e.w);
        BYTE bh = (BYTE)(e.h >= 256 ? 0 : e.h);
        BYTE colors = 0, reserved = 0;
        DWORD bytes = (DWORD)e.png.size();
        fwrite(&bw, 1, 1, f);
        fwrite(&bh, 1, 1, f);
        fwrite(&colors, 1, 1, f);
        fwrite(&reserved, 1, 1, f);
        fwrite(&planes, 2, 1, f);
        fwrite(&bpp, 2, 1, f);
        fwrite(&bytes, 4, 1, f);
        fwrite(&offset, 4, 1, f);
        offset += bytes;
    }
    for (const auto& e : entries) fwrite(e.png.data(), 1, e.png.size(), f);
    fclose(f);

    std::printf("已生成 res\\app.ico：%d 个尺寸\n", (int)entries.size());
    for (const auto& e : entries) std::printf("  %dx%d (%u 字节 PNG)\n", e.w, e.h, (unsigned)e.png.size());
    return 0;
}
