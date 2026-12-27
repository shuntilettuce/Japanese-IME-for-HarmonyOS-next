// 意味の窓: 選んでいる候補の意味を、候補の窓の横に小さく出す (触れない・フォーカスも取らない)
#pragma once
#include <windows.h>

#include <string>

#include "../core/settings.h"
#include "../core/text.h"

namespace shunti {
namespace win {

class MeaningWindow {
public:
    ~MeaningWindow();
    // beside = 候補の窓の四角、anchor = 変換中の字の四角 (どちらも画面の座標。この 2 つに重ねない)。text が空なら隠す
    void show(const u16& word, const u16& text, const RECT& beside, const RECT& anchor, HWND owner, const std::string& theme,
              const ThemeCustom& custom);
    void hide();
    void destroy();

private:
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l);
    void paint(HDC dc);
    HWND hwnd_ = nullptr;
    HWND owner_ = nullptr;
    HFONT head_ = nullptr, body_ = nullptr;
    UINT dpi_ = 0;
    std::wstring face_;
    int font_scale_ = 0;
    std::wstring word_, text_;
    std::string theme_ = "auto";
    ThemeCustom custom_;
    int w_ = 0, h_ = 0, pad_ = 0, head_h_ = 0;
};

}  // namespace win
}  // namespace shunti
