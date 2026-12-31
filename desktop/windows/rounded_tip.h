// 角の丸い小さな窓 (あ/A の表示・声の入力の表示) を出す。四角い窓に角の丸い四角を描くだけだと、角の外側が塗られずに
// 黒く残るので、1 点ずつ透明度を付けて角の外側を透かす (縁もなめらかになる)。窓は WS_EX_LAYERED で作っておく
#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace shunti::win {

// 点 (x, y) の角の丸い四角 (w × h、角の半径 r) の縁からの距離。内側は負
inline float rounded_edge(int x, int y, int w, int h, float r) {
    const float qx = std::fabs(x + 0.5f - w / 2.f) - (w / 2.f - r), qy = std::fabs(y + 0.5f - h / 2.f) - (h / 2.f - r);
    const float ox = std::max(qx, 0.f), oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - r;
}

// at = 窓の左上、arc = 角の円の直径 (RoundRect と同じ)、alpha = 窓全体の濃さ。content(dc, rc) は bg の上に中身を描く
template <class F>
bool present_rounded(HWND wnd, POINT at, SIZE size, int arc, COLORREF bg, COLORREF border, BYTE alpha, F&& content) {
    const int w = size.cx, h = size.cy;
    if (!wnd || w <= 0 || h <= 0) return false;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC sdc = GetDC(nullptr), mdc = CreateCompatibleDC(sdc);
    HBITMAP dib = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (mdc && dib) {
        HGDIOBJ old = SelectObject(mdc, dib);
        RECT rc = {0, 0, w, h};
        HBRUSH b = CreateSolidBrush(bg);
        FillRect(mdc, &rc, b);
        DeleteObject(b);
        content(mdc, rc);
        GdiFlush();
        const float r = std::min(float(std::max(arc, 0)), float(std::min(w, h))) / 2.f;
        const float line[3] = {float(GetBValue(border)), float(GetGValue(border)), float(GetRValue(border))};
        auto* p = static_cast<uint8_t*>(bits);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++, p += 4) {
                const float d = rounded_edge(x, y, w, h, r);
                const float cover = std::clamp(0.5f - d, 0.f, 1.f), inner = std::clamp(-0.5f - d, 0.f, 1.f);   // 縁の線は 1px
                for (int c = 0; c < 3; c++) p[c] = uint8_t((line[c] + (p[c] - line[c]) * inner) * cover + 0.5f);
                p[3] = uint8_t(255 * cover + 0.5f);
            }
        POINT src = {0, 0};
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
        ok = UpdateLayeredWindow(wnd, sdc, &at, &size, mdc, &src, 0, &bf, ULW_ALPHA) != FALSE;
        SelectObject(mdc, old);
    }
    if (dib) DeleteObject(dib);
    if (mdc) DeleteDC(mdc);
    ReleaseDC(nullptr, sdc);
    return ok;
}

}  // namespace shunti::win
