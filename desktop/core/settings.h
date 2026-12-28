// PC 版の設定 (設定画面が書き、IME が読む。%APPDATA%\shunti IME\settings.json)。
// IME はアプリごとのプロセスに読み込まれるので、入力を始めるたびにファイルの更新を見て読み直す。
#pragma once
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "shortcut.h"

namespace shunti {

// 型ごとの Ctrl+字 (ひらがな・カタカナ・半角カナ・全角英数・半角英数)
inline const char* keymap_ctrl_chars(const std::string& keymap) {
    if (keymap == "atok") return "UIOP@";
    if (keymap == "kotoeri") return "JK;L:";
    return "UIOPT";
}

// 版 5 で増えた既定 (古い設定にも 1 回だけ足す): 部分確定 (ATOK・MS-IME と同じ Ctrl+↓・Ctrl+N)・単語登録 (ATOK・MS-IME と同じ Ctrl+F7)
inline std::vector<std::pair<std::string, std::string>> shortcuts_added_v5(const std::string& keymap) {
    std::vector<std::pair<std::string, std::string>> out = {{"Ctrl+Down", "seg_commit"}};
    if (keymap != "kotoeri") out.push_back({"Ctrl+N", "seg_commit"});
    out.push_back({"Ctrl+F7", "register_word"});
    return out;
}

// 既定のショートカットキーの一覧。ctrl は型ごとの 5 字、ctrl_space・muhenkan_off・reconvert が false の機能は
// 入れない (古い settings.json を読み替えるときに、オフにしていた機能をそのままにするため)。
inline std::vector<std::pair<std::string, std::string>> build_default_shortcuts(
    const std::string& keymap, const std::string& ctrl, bool ctrl_space, bool muhenkan_off, bool reconvert) {
    std::vector<std::pair<std::string, std::string>> out;
    static const char* f[5] = {"hiragana", "katakana", "halfkana", "zen_alpha", "han_alpha"};
    for (int i = 0; i < 5 && i < int(ctrl.size()); i++) {
        if (ctrl[size_t(i)] == '-') continue;   // 割り当て無し
        out.push_back({"Ctrl+" + std::string(1, ctrl[size_t(i)]), f[i]});
    }
    out.push_back({"Ctrl+M", "confirm"});
    if (keymap == "kotoeri") {
        out.push_back({"Ctrl+I", "seg_shrink"});
        out.push_back({"Ctrl+Q", "seg_shrink"});
        out.push_back({"Ctrl+O", "seg_grow"});
        out.push_back({"Ctrl+W", "seg_grow"});
    } else {
        out.push_back({"Ctrl+K", "seg_shrink"});
        out.push_back({"Ctrl+L", "seg_grow"});
    }
    out.push_back({"Ctrl+Delete", "cand_delete"});
    out.push_back({"Ctrl+Backspace", "undo_commit"});
    out.push_back({"Ctrl+Shift+F10", "private_toggle"});
    out.push_back({"Ctrl+Shift+Space", "voice_input"});   // 声の入力 (12/09)
    out.push_back({press_kind_key("Ctrl", PressKind::Long), "voice_input"});   // Ctrl 長押しで声の入力 (押している間だけ)
    if (ctrl_space) out.push_back({"Ctrl+Space", "ime_toggle"});
    out.push_back({"Henkan", "ime_on"});
    out.push_back({"Hiragana", "ime_on"});
    if (muhenkan_off) out.push_back({"Muhenkan", "ime_off"});
    if (reconvert) {
        if (keymap == "atok") out.push_back({"Shift+Henkan", "reconvert"});
        else if (keymap == "kotoeri") out.push_back({"Ctrl+Shift+R", "reconvert"});
        else out.push_back({"Henkan", "reconvert"});
    }
    for (auto& p : shortcuts_added_v5(keymap)) out.push_back(p);
    return out;
}

// 既定のショートカットキー (型ごと)。Settings の既定・古い設定の移し替え・詳細設定の「初期状態に戻す」に使う。
inline std::vector<std::pair<std::string, std::string>> default_shortcuts(const std::string& keymap) {
    return build_default_shortcuts(keymap, keymap_ctrl_chars(keymap), true, true, true);
}

inline bool shortcut_active(const std::string& func, bool open, bool composing) {
    if (func == "ime_on") return !open;
    if (func == "ime_off") return open && !composing;
    return true;
}

// 候補の窓・読みの帯・モードの表示の色と形 (1 組 = ライトまたはダーク)。
// 既定は Windows 版の元の見た目 (084ca84 以前) の色と寸法に合わせる
struct ThemeSet {
    std::string bg = "#FBFBFC";          // 窓の地 (旧 light)
    std::string chip = "#FBFBFC";        // 選んでいない候補の行の地 (旧来は窓の地と同じ)
    std::string strip_bg = "#FBFBFC";    // 読みの帯の地 (旧来は窓の地と同じ)
    std::string card = "#FBFBFC";        // 新語追加の副ボタンの地 (旧来は窓の地と同じ)
    std::string accent = "#1E54C7";      // アクセント (旧 light)
    std::string accent_soft = "#DCE7FD"; // アクセントの薄い色
    std::string accent_strong = "#2F6FED"; // 候補の木の配線・強さの青 (旧来の shunti IME の青)
    std::string text = "#1C1C1E";        // 本文 (旧 light)
    std::string sub = "#7A7F87";         // 補助の字 (旧 light)
    std::string sel_bg = "#DCE7FD";      // 選んだ候補の地 (旧 light)
    std::string sel_text = "#1C1C1E";    // 選んだ候補の字 (旧 light)
    std::string border = "#D7D8DB";      // 枠・区切り (旧 light)
    std::string tip_bg = "#FFFFFF";      // あ/A の表示の地 (旧 light)
    std::string tip_border = "#C8C8CC";  // あ/A の表示の枠 (旧 light)
    std::string tip_text = "#202020";    // あ/A の表示の字 (旧 light)
    std::string font;                    // フォントの名前 (空 = 既定の BIZ UDPGothic / モード表示は Yu Gothic UI)
    int radius = 8;                      // 角の丸みの基準 (96 dpi の px。旧来の 8)
    int font_scale = 100;                // 字の大きさ (%)
    int opacity = 100;                   // 窓の不透明さ (%)
    int row_spacing = 8;                 // 候補の行の間 (96 dpi の px。旧来の 8)
    // 設定の画面の色 (12/25)。空 = Windows に合わせる
    std::string win_bg, win_ctrl, win_text, win_sel;
};
inline ThemeSet theme_default_light() { return ThemeSet(); }
inline ThemeSet theme_default_dark() {
    ThemeSet t;
    t.bg = "#2A2A2A";
    t.chip = "#2A2A2A";
    t.strip_bg = "#2A2A2A";
    t.card = "#2A2A2A";
    t.accent = "#5B9BFF";
    t.accent_soft = "#274070";
    t.accent_strong = "#2F6FED";
    t.text = "#F2F2F7";
    t.sub = "#9A9AA0";
    t.sel_bg = "#274070";
    t.sel_text = "#FFFFFF";
    t.border = "#414141";
    t.tip_bg = "#2A2A2A";
    t.tip_border = "#555555";
    t.tip_text = "#F2F2F7";
    return t;
}
struct ThemeCustom {
    ThemeSet light = theme_default_light();
    ThemeSet dark = theme_default_dark();
};
bool theme_parse_color(const std::string& s, int& r, int& g, int& b);
std::string theme_color_hex(int r, int g, int b);
// theme の値 (auto・light・dark・custom) から明暗を決める。custom は Windows の設定に合わせる
bool theme_is_dark(const std::string& theme, bool system_dark);
const ThemeSet& default_theme_set(bool dark);
// 実際に使う組。custom のときだけ theme_custom の組を使う
const ThemeSet& active_theme_set(const std::string& theme, const ThemeCustom& custom, bool system_dark);
// テーマのファイル (書き出し・読み込み): {"theme_custom":{"light":{...},"dark":{...}}}
std::string theme_custom_json(const ThemeCustom& c);
bool parse_theme_custom(const std::string& text, ThemeCustom& out);

struct Settings {
    std::string theme = "auto";      // 候補の窓の色: auto (Windows に合わせる)・light・dark・custom (theme_custom)
    ThemeCustom theme_custom;        // 自分で作った見た目 (既定は旧来の見た目と同じ)
    bool space_fullwidth = true;     // 何も打っていないときの空白を全角に (Shift で逆)
    int punct = 0;                   // 句読点: 0 = 、。 1 = ，． 2 = 、． 3 = ，。
    bool digits_fullwidth = false;   // 数字を全角で入れる
    bool live = true;                // 打っている間も候補を出す
    bool live_commit = true;         // リアルタイム確定
    bool live_display = false;       // ライブ変換: 入力中の文字を、空白を押す前から変換して見せる
    bool live_wait = false;          // ライブ変換を打つ手が止まってから行う
    bool caps_alpha = false;         // 大文字で打ち始めたら英字のまま (ComposerOptions::caps_alpha)。既定はオフ (2026-11-11)
    bool learn_log = false;          // 確定した文を手元に残す (設定の「学習を始める」で同意した人だけ)
    bool consent_asked = false;      // 同意を聞く画面を出した (更新の後に 1 度だけ出す)
    bool typed_strip = true;         // 入力中の字の上に読みの帯を出す
    int typo_level = 1;              // 打ち間違いの直しの強さ (詳細設定): 0 控えめ・1 普通・2 強め (typo_bias_of)
    int ctx_left = 40;               // 文脈を読む字数 (詳細設定、0〜CTX_LIMIT): 左 (確定した文)。40 字より長くしても点は変わらなかった (dev6 89.5)
    int ctx_right = 80;              // 後ろ (固定した前の方を直すときの、後で打った文)
    bool typo_fix = true;            // ローマ字の打ち間違いを直す (オフなら打ったとおり。ブログの要望 2026-10-26)
    bool latin_auto = true;          // 英字の打ち分け (ローマ字で打った英単語を文脈で英字にする)。暴発が嫌ならオフ
    bool space_literal = false;      // 空白キーで変換しない (空白も読みに入れて変換を続ける。ComposerOptions::space_literal)
    bool punct_commit = false;       // 句読点 (、。！？) を打ったら確定する (ComposerOptions::punct_commit)
    bool voice_learn = false;        // 声の入力の学習 (β、12/09。候補の選び直しから語と聞き間違いの癖を覚える)。既定はオフ
    bool mode_tip = true;            // かな・英数を切り替えた時にカーソルの下へ「あ」「A」を出す (12/10)
    bool voice_enabled = false;      // 音声入力を使う (12/28 既定はオフ。オフならショートカットも長押しの見張りも止める。Ctrl 長押しがゲームのダッシュとぶつかった)
    bool voice_auto_commit = true;   // 音声入力終了の自動検知: 話した後 1 秒ほど黙ると録音を止めて変換する (12/09。12/26 既定をオンに)
    std::string voice_hold_mode = "hold";   // 声の入力の長押し: hold = 押している間だけ録音、toggle = 長押しで始め、もう一度押すか無音で止める
    bool clip_history = true;        // クリップボードの履歴を残す (Windows: shunti_clip.exe が常駐して記録する。2026-11-05)
    bool ai_learn = false;           // AI学習: 確定した文から変換の点に上乗せする小さいモデルを育てる (Converter::set_ai_learn)。既定はオフ
    bool rephrase = true;            // 言い換え: 変換中の文節の候補に類義語を足す (2026-11-28)
    bool proofread = true;           // 校正: 二重敬語・慣用句の誤り・重言を直した文を候補に足す (2026-11-28)
    bool cand_tree = false;          // ツリー状の候補バー (文節の札・強さの色・別の区切り)。12/10 から既定はオン、12/26 オフに戻す (好まない人が多い)
    bool learn_unknown_words = true; // 未知語を覚える (組み立てた未知語・推し量った読み・新語追加・準候補)
    bool infer_readings = true;      // 読みを推し量って覚える (消した読み・消した文の続きから推し量る)
    bool ctrl_space = false;         // Ctrl+Space でも日本語入力のオン・オフ (shortcuts に移した。古い設定の読み替え用)
    std::string model = "standard";  // 変換モデル: light (XS3・メモリの少ない PC 向け)・standard (S7)
    std::string dict = "standard";   // 辞書: standard・clean (Mozc + CC0 の語、2026-11-19。モデルとは別に選ぶ。pure のモデルはいつも clean)
    // ---- 詳細設定 (2026-10-15。MS-IME・Beki IME などにある設定) ----
    std::string half_symbols;        // 半角で入れる記号 (! ? ( ) @ など。ここに無い記号は全角。, . / - [ ] は 、。・ー「」 の代わりに半角)
    int numpad = 0;                  // テンキー: 0 = いつも半角、1 = 数字の設定に合わせる、2 = いつも全角、3 = 直接入力
    int page_size = 9;               // 候補の窓の 1 ページの数 (5〜9)
    bool date_full_paren = false;    // 日付の候補の曜日のカッコを全角 （木） に (issue #92)
    int date_top = -1;               // 日付の候補の先頭に出す形 (datetime.cpp の date_forms の番号、-1 = 決めない)
    bool muhenkan_off = true;        // 無変換キーで日本語入力をオフ (打っていないとき。shortcuts に移した。読み替え用)
    bool reconvert = true;           // 選んだ文字を変換キーで変換し直す (再変換。shortcuts に移した。読み替え用)
    bool app_default_open = true;    // 初めて使うソフトでの日本語入力 (以後はソフトごとに前の状態を覚える。ブログの要望 2026-10-18)
    bool private_mode = false;       // プライベート: 学習・文の流れ・提案の学習を残さない (Ctrl+Shift+F10 でも切り替え)
    // 打っている間の Ctrl + 字: ひらがな・カタカナ・半角カタカナ・全角英数・半角英数 (- は割り当て無し。英字か @ ; :)
    // (shortcuts に移した。古い設定の読み替え用)
    std::string ctrl_keys = "UIOPT";
    // キー割り当ての型 (Google 日本語入力 = Mozc の keymap に合わせた): msime / atok / kotoeri。
    // 文節の伸び縮み (msime・atok は Ctrl+K/L、kotoeri は Ctrl+I/O)、ATOK は ←→ だけで伸び縮み (Shift+←→ で文節を移る)、
    // 再変換のキー (msime 変換 / atok Shift+変換 / kotoeri Ctrl+Shift+R)。Ctrl+M で確定はどれも
    std::string keymap = "msime";
    // キー配列 (PC の物理キーを別の配列として読む。layouts/*.tsv、core/layout.h)。空 = ふつうのローマ字入力。
    // 名前は layout_<名前>.tsv の <名前> (設定のフォルダ → インストール先の順に探す): onishi・dvorak・jis_kana・nicola・naginata
    std::string layout;
    int layout_window = 100;  // 1 つだけ押していて この時間ほかと重ならなければ単打に (ms。実際のキーの届く遅れ 15〜30ms の余裕込み)
    int layout_overlap = 50;
    int layout_thumbs = 0;           // 親指キー: 0 無変換・変換 / 1 無変換・空白 / 2 空白・変換
    bool layout_continuous = true;   // 連続シフト
    bool layout_thumb_tap = true;    // 親指キーの単独打鍵を本来のキーとして
    bool layout_repeat = true;       // 押しっぱなしで繰り返す  // 同時押しとみなす重なり (短い方の押していた時間の %。速く打つ人は大きく)
    // ショートカットキー (既定も自分で追加も同じ一覧)。(キー "Ctrl+Shift+K"、機能 id "katakana")。
    // settings.json には "Ctrl+Shift+K=katakana" の形。上から順に見て、使える状態のものが効く
    std::vector<std::pair<std::string, std::string>> shortcuts = default_shortcuts("msime");
};

// 変換モデルの設定の値 -> モデルのファイル名 (辞書と同じフォルダ)。知らない値は standard
const char* model_file_name(const std::string& model);
// モデルと組になる辞書・書き方の対の表 (クリーン版 pure だけ別の辞書。2026-11-12)
const char* lex_file_name(const std::string& model, const std::string& dict = "standard");
const char* variants_file_name(const std::string& model, const std::string& dict = "standard");

// 読む (無い・壊れていれば既定のまま)。書く (一時ファイルから置き換える)
bool load_settings(const std::filesystem::path& p, Settings& s);
// 打ち間違いの直しの強さの段 -> 打ち間違いの辺の点数から引く値 (控えめ 1・普通 0・強め -1)。
// 2026-11-06 にエンジンで測った (S8): 1 で AJIMEE 81.3 -> 82.4・誤字_wiki 42.8 -> 29.9、-1 で AJIMEE 79.7・誤字_wiki 52.6
float typo_bias_of(int level);
constexpr int CTX_LIMIT = 80;   // 文脈を読む字数の上限 (Windows は入力欄から左をこの字数まで読む)
bool save_settings(const std::filesystem::path& p, const Settings& s);
std::string settings_json(const Settings& s);   // save_settings が書く中身

// ファイルが変わっていたら読み直すための控え
class SettingsFile {
public:
    explicit SettingsFile(std::filesystem::path p) : path_(std::move(p)) {}
    // 変わっていれば読み直して true
    bool refresh();
    const Settings& get() const { return s_; }

private:
    std::filesystem::path path_;
    std::filesystem::file_time_type stamp_{};
    bool loaded_ = false;
    Settings s_;
};

}  // namespace shunti
