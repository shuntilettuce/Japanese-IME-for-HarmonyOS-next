// 縦書きの入力欄での、候補の窓と打った綴りの帯の置き場所。
// 横書きと同じように字の下に出すと、入力中の続きの字と隣の行に重なるので、行の横に出す
#pragma once
#include <windows.h>
#include <imm.h>
#include <msctf.h>
#include <wrl/client.h>

#include <algorithm>
#include <vector>

namespace shunti {
namespace win {

// カーソルの所が縦書きか。アプリが TSF で答えるならそれに従う (Chromium など)。
// 答えないアプリは、IMM32 で決めた入力中の字のフォントを見る (縦書きなら 270 度の向きか、@ で始まる名前)
inline bool is_vertical_writing(TfEditCookie ec, ITfContext* ctx, HWND hwnd) {
    if (!ctx) return false;
    // TSATTRID_Text_VerticalWriting (uuid.lib に入っていないので値を書く)
    static const GUID VERTICAL = {0x6bba8195, 0x046f, 0x4ea9, {0xb3, 0x11, 0x97, 0xfd, 0x66, 0xc4, 0x27, 0x4b}};
    Microsoft::WRL::ComPtr<ITfReadOnlyProperty> prop;
    TF_SELECTION sel = {};
    ULONG n = 0;
    if (SUCCEEDED(ctx->GetAppProperty(VERTICAL, &prop)) && prop &&
        SUCCEEDED(ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &n)) && n && sel.range) {
        Microsoft::WRL::ComPtr<ITfRange> r;
        r.Attach(sel.range);
        VARIANT v;
        VariantInit(&v);
        const bool got = SUCCEEDED(prop->GetValue(ec, r.Get(), &v)) && v.vt == VT_BOOL;
        const bool on = got && v.boolVal != VARIANT_FALSE;   // Chromium は VARIANT_TRUE (-1) ではなく 1 を返す
        VariantClear(&v);
        if (got) return on;
    }
    bool on = false;
    if (HIMC himc = hwnd ? ImmGetContext(hwnd) : nullptr) {
        LOGFONTW f = {};
        if (ImmGetCompositionFontW(himc, &f)) on = f.lfEscapement == 2700 || f.lfFaceName[0] == L'@';
        ImmReleaseContext(hwnd, himc);
    }
    return on;
}

// 入力中の字が次の行 (左の列) に折り返しているとき、その列まで避けるように head の左右を広げる。
// all = 入力中の字の全体の四角。head と重ならない四角はあてにしない
inline RECT widen_to_columns(RECT head, const RECT& all) {
    if (all.right <= all.left || all.right < head.left || all.left > head.right || all.bottom < head.top || all.top > head.bottom) return head;
    head.left = std::min(head.left, all.left);
    head.right = std::max(head.right, all.right);
    return head;
}

// 縦書きの字の横に、大きさ w × h の窓を置く左上の点。
// まず左 (これから書く側) に、上の端を字の頭にそろえて出す。画面に入らなければ右に。
// avoid = 重ねない四角 (打った綴りの帯。空なら無し)。その下 → 上 → さらに左、の順に空いている所を使う
inline POINT place_beside(const RECT& anchor, int w, int h, const RECT& wa, const RECT& avoid, int gap) {
    const auto clamp_y = [&](LONG y) { return std::max(wa.top, std::min(y, wa.bottom - h)); };
    const LONG left = anchor.left - gap - w, right = anchor.right + gap, y0 = clamp_y(anchor.top);
    const bool has_avoid = avoid.right > avoid.left && avoid.bottom > avoid.top;
    std::vector<POINT> at;
    for (const LONG x : {left, right}) {
        at.push_back({x, y0});
        if (!has_avoid) continue;
        at.push_back({x, avoid.bottom + gap});
        at.push_back({x, avoid.top - gap - h});
        at.push_back({x == left ? avoid.left - gap - w : avoid.right + gap, y0});
    }
    for (const POINT& p : at) {
        const RECT r = {p.x, p.y, p.x + w, p.y + h};
        if (r.left < wa.left || r.right > wa.right || r.top < wa.top || r.bottom > wa.bottom) continue;
        RECT both;
        if (has_avoid && IntersectRect(&both, &r, &avoid)) continue;
        if (IntersectRect(&both, &r, &anchor)) continue;
        return p;
    }
    // どちらにも入りきらない: 広い方に寄せて、画面からはみ出さないようにする
    const LONG x = anchor.left - wa.left >= wa.right - anchor.right ? left : right;
    return {std::max(wa.left, std::min(x, wa.right - w)), y0};
}

}  // namespace win
}  // namespace shunti
