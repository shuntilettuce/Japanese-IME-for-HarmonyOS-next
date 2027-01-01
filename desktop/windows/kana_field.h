// 設定の画面の「読み」の欄に付ける印 (ウィンドウのプロパティ)。IME はこの欄でライブ変換をせず、打ったかなのまま入れる (text_service.cpp の is_kana_field)
#pragma once

namespace shunti {
constexpr wchar_t KANA_FIELD_PROP[] = L"shunti_kana_field";
}
