#include "shunti.h"

#include <fcitx-config/iniparser.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/text.h>
#include <fcitx/userinterface.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>

#include "../../core/release_info.h"
#include "../../core/json.h"
#include <clipboard_public.h>
#include <ctime>


namespace fs = std::filesystem;

namespace shunti {
namespace fx {

namespace {

// 学習とユーザー辞書を置くフォルダ ($XDG_DATA_HOME/shunti-ime、無ければ ~/.local/share/shunti-ime)
fs::path user_dir() {
    const char* x = getenv("XDG_DATA_HOME");
    fs::path base = x && *x ? fs::path(x) : fs::path(getenv("HOME") ? getenv("HOME") : ".") / ".local" / "share";
    fs::path d = base / "shunti-ime";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

// 辞書とモデルのあるフォルダ ($SHUNTI_DATA_DIR → ~/.local/share/shunti-ime → /usr/local/share → /usr/share の順に探す)
fs::path data_dir() {
    std::vector<fs::path> cands;
    if (const char* d = getenv("SHUNTI_DATA_DIR")) cands.emplace_back(d);
    cands.push_back(user_dir());
    cands.emplace_back("/usr/local/share/shunti-ime");
    cands.emplace_back("/usr/share/shunti-ime");
    for (auto& d : cands) {
        std::error_code ec;
        if (fs::exists(d / "kkc_lex.bin", ec) && fs::exists(d / "kkc_model.bin", ec)) return d;
    }
    return {};
}

// ファイルを読み取り専用でメモリに写す (閉じない。プロセスが終わるまで使う)
const void* map_file(const fs::path& p, size_t& size) {
    int fd = open(p.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return nullptr;
    struct stat st{};
    const void* view = nullptr;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        void* m = mmap(nullptr, size_t(st.st_size), PROT_READ, MAP_SHARED, fd, 0);
        if (m != MAP_FAILED) {
            view = m;
            size = size_t(st.st_size);
        }
    }
    close(fd);
    return view;
}

// Fcitx5 のキー → Composer のキー。扱わないキーなら false
bool to_key(const fcitx::Key& k, KeyEvent& ev) {
    ev = KeyEvent();
    auto st = k.states();
    ev.shift = st.test(fcitx::KeyState::Shift);
    ev.ctrl = st.test(fcitx::KeyState::Ctrl);
    ev.alt = st.test(fcitx::KeyState::Alt);
    if (st.test(fcitx::KeyState::Super)) return false;
    switch (k.sym()) {
        case FcitxKey_space: ev.key = Key::Space; return true;
        case FcitxKey_Return:
        case FcitxKey_KP_Enter: ev.key = Key::Enter; return true;
        case FcitxKey_BackSpace: ev.key = Key::Backspace; return true;
        case FcitxKey_Delete:
        case FcitxKey_KP_Delete: ev.key = Key::Delete; return true;
        case FcitxKey_Escape: ev.key = Key::Escape; return true;
        case FcitxKey_Left:
        case FcitxKey_KP_Left: ev.key = Key::Left; return true;
        case FcitxKey_Right:
        case FcitxKey_KP_Right: ev.key = Key::Right; return true;
        case FcitxKey_Up:
        case FcitxKey_KP_Up: ev.key = Key::Up; return true;
        case FcitxKey_Down:
        case FcitxKey_KP_Down: ev.key = Key::Down; return true;
        case FcitxKey_Home: ev.key = Key::Home; return true;
        case FcitxKey_End: ev.key = Key::End; return true;
        case FcitxKey_Tab:
        case FcitxKey_ISO_Left_Tab: ev.key = Key::Tab; return true;
        case FcitxKey_Page_Up: ev.key = Key::PageUp; return true;
        case FcitxKey_Page_Down: ev.key = Key::PageDown; return true;
        case FcitxKey_F6: ev.key = Key::F6; return true;
        case FcitxKey_F7: ev.key = Key::F7; return true;
        case FcitxKey_F8: ev.key = Key::F8; return true;
        case FcitxKey_F9: ev.key = Key::F9; return true;
        case FcitxKey_F10: ev.key = Key::F10; return true;
        case FcitxKey_Henkan_Mode: ev.key = Key::Henkan; return true;
        case FcitxKey_Muhenkan: ev.key = Key::Muhenkan; return true;
        case FcitxKey_KP_Multiply: ev.ch = u'*'; break;
        case FcitxKey_KP_Add: ev.ch = u'+'; break;
        case FcitxKey_KP_Subtract: ev.ch = u'-'; break;
        case FcitxKey_KP_Decimal: ev.ch = u'.'; break;
        case FcitxKey_KP_Divide: ev.ch = u'/'; break;
        default:
            if (k.sym() >= FcitxKey_KP_0 && k.sym() <= FcitxKey_KP_9) ev.ch = char16_t(u'0' + (k.sym() - FcitxKey_KP_0));
            break;
    }
    ev.key = Key::Char;
    if (ev.ch) {   // テンキー: 打ったまま (かなや全角にしない)
        ev.raw = true;
        return true;
    }
    if (ev.ctrl || ev.alt) return false;
    uint32_t u = fcitx::Key::keySymToUnicode(k.sym());
    if (u < 0x20 || u == 0x7F || u > 0xFFFF) return false;
    ev.ch = char16_t(u);
    return true;
}

// 候補の窓の 1 つ (マウスで選んだとき)
class Candidate : public fcitx::CandidateWord {
public:
    Candidate(ShuntiEngine* engine, int index, const std::string& text)
        : fcitx::CandidateWord(fcitx::Text(text)), engine_(engine), index_(index) {}
    void select(fcitx::InputContext* ic) const override { engine_->state(ic)->selectCandidate(index_); }

private:
    ShuntiEngine* engine_;
    int index_;
};

// 新語追加の確認 (Linux には登録の画面が無いので、追加・キャンセルだけを候補の窓に出す)
class NoticeCandidate : public fcitx::CandidateWord {
public:
    NoticeCandidate(ShuntiEngine* engine, bool add)
        : fcitx::CandidateWord(fcitx::Text(add ? "追加" : "キャンセル")), engine_(engine), add_(add) {}
    void select(fcitx::InputContext* ic) const override { engine_->state(ic)->noticeAction(add_); }

private:
    ShuntiEngine* engine_;
    bool add_;
};

// クリップボードの履歴の 1 つ (マウスで選んだとき)
class ClipCandidate : public fcitx::CandidateWord {
public:
    ClipCandidate(ShuntiEngine* engine, int index, const std::string& text)
        : fcitx::CandidateWord(fcitx::Text(text)), engine_(engine), index_(index) {}
    void select(fcitx::InputContext* ic) const override { engine_->state(ic)->selectClip(index_); }

private:
    ShuntiEngine* engine_;
    int index_;
};

// 候補の窓に出す見本 (改行は ⏎ に、長ければ 40 字で切る)
std::string clip_preview(const std::string& t) {
    u16 s = from_utf8(t);
    u16 o;
    for (char16_t c : s) {
        if (c == u'\r') continue;
        o.push_back(c == u'\n' ? u'⏎' : c == u'\t' ? u' ' : c);
        if (o.size() >= 40) { o += u"…"; break; }
    }
    return to_utf8(o);
}

}  // namespace

Core::Core() : learning(user_dir() / "learned.json"), dict(user_dir() / "userdict.json"), style(user_dir() / "style.json") {
    flow.load(user_dir() / "flow.tsv");
    dir_ = data_dir();
    if (dir_.empty()) return;
    lex_ = map_file(dir_ / "kkc_lex.bin", lex_size_);
    std::string t;   // 言い換えと校正の表 (辞書と同じフォルダ。無ければ使わない)
    if (read_file(dir_ / "kkc_synonyms.tsv", t)) synonyms.load(t);
    if (read_file(dir_ / "kkc_proof.tsv", t)) proof.load(t);
    if (read_file(dir_ / "kkc_homophones.tsv", t)) homophones.load(t);
}

void Core::use_model(const std::string& name) {
    if (!lex_) return;
    std::string file = model_file_name(name);
    std::error_code ec;
    if (!fs::exists(dir_ / file, ec)) file = model_file_name("standard");
    if (file == model_file_) return;
    size_t ms = 0;
    const void* model = map_file(dir_ / file, ms);
    if (!model) return;
    // M5・PureXS・S9 (標準)・XS6 (軽量) は網 mid2 で学んでいる (Windows の globals.cpp と同じ)
    conv.set_latin_mid2(file == "kkc_model.bin" || file == "kkc_model_m5.bin" || file == "kkc_model_pure.bin" || file == "kkc_model_light.bin");
    if (!conv.open(lex_, lex_size_, model, ms, 2)) {
        munmap(const_cast<void*>(model), ms);
        return;
    }
    if (model_) munmap(const_cast<void*>(model_), model_size_);   // 前のモデル (エンジンは開き直したので、もう使っていない)
    model_ = model;
    model_size_ = ms;
    model_file_ = file;
    // 書き方の対の表と文の種類 (丁寧・崩れ) の判定器 (辞書と同じフォルダ。無ければ書き方の癖は使わない・文の種類を見ずに数える)
    std::string tsv, reg;
    if (read_file(dir_ / "kkc_variants.tsv", tsv)) conv.set_variants(tsv);
    if (read_file(dir_ / "kkc_register.bin", reg)) conv.set_register(reg);
}

// ---------------------------------------------------------------- 入力欄ごとの状態

ShuntiState::ShuntiState(ShuntiEngine* engine, fcitx::InputContext* ic)
    : engine_(engine), ic_(ic),
      composer_(engine->core().conv.ok() ? &engine->core().conv : nullptr, &engine->core().learning, &engine->core().dict, user_dir() / "unknown_words.json") {
    composer_.flow = &engine->core().flow;
    composer_.set_style_log(&engine->core().style);
    composer_.set_rephrase(&engine->core().synonyms, &engine->core().proof);
    composer_.set_homophones(&engine->core().homophones);
    // 変換の文脈 = 入力欄のカーソルの左 (アプリが教えてくれるときだけ。教えてくれなければこれまでに確定した文を使う)
    composer_.set_context_provider([this]() -> u16 {
        if (!ic_->capabilityFlags().test(fcitx::CapabilityFlag::SurroundingText)) return {};
        const auto& st = ic_->surroundingText();
        if (!st.isValid()) return {};
        const std::string& t = st.text();
        size_t bytes = fcitx::utf8::ncharByteLength(t.begin(), std::min<size_t>(st.cursor(), fcitx::utf8::length(t)));
        u16 left = from_utf8(t.substr(0, bytes));
        return left.size() > 40 ? left.substr(left.size() - 40) : left;
    });
}

// ---- キー配列 (Windows 版の layout_load・OnKeyDown・OnKeyUp・layout_apply と同じ決まり)

namespace {
uint64_t now_ms() {
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// X のキーコード (evdev + 8) → Windows のスキャンコード (配列の表のキーの名前はスキャンコードから決める)。
// 英数のキーは evdev とスキャンコードが同じ。JIS の 無変換・変換・ろ・¥ だけ番号が違う
unsigned scancode_of(int xcode) {
    const int ev = xcode - 8;
    switch (ev) {
        case 94: return 0x7B;    // KEY_MUHENKAN
        case 92: return 0x79;    // KEY_HENKAN
        case 89: return 0x73;    // KEY_RO
        case 124: return 0x7D;   // KEY_YEN
        default: return ev > 0 && ev < 0x59 ? unsigned(ev) : 0;
    }
}
}  // namespace

void ShuntiState::useLayout(const std::string& name) {
    if (name == layout_name_) return;
    layout_name_ = name;
    layout_ = Layout();
    layout_down_.clear();
    layout_timer_.reset();
    composer_.reset_romaji();
    if (name.empty() || name == "none") return;
    // 自分で足した配列 (~/.local/share/shunti-ime/layout_<名前>.bnz・.tsv) が先、次に配った表 (<名前>.bnz と、ローマ字系は .txt)
    std::vector<fs::path> dirs = {user_dir(), "/usr/share/shunti-ime/layouts", "/usr/local/share/shunti-ime/layouts"};
    for (auto& d : dirs) {
        std::string t;
        auto rd = [&](const std::string& f, std::string& out) { return read_file(d / f, out); };
        if (load_layout_files(rd, name, t) && layout_.load(t)) break;
    }
    if (layout_.loaded() && layout_.kind() == Layout::Kind::Romaji) {
        composer_.set_romaji_extended(true);
        if (layout_.romaji_base_empty()) composer_.clear_romaji_table();
        for (const auto& [k, v] : layout_.romaji_pairs()) composer_.add_romaji(k, v);
    }
}

bool ShuntiState::layoutKey(fcitx::KeyEvent& event) {
    if (!layout_.loaded() || layout_.kind() == Layout::Kind::Romaji) return false;
    const auto st = event.rawKey().states();
    if (st.testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt, fcitx::KeyState::Super})) return false;
    const std::string k = layout_.map_key(key_name_from_scancode(scancode_of(event.rawKey().code()), false));
    if (k.empty()) return false;
    const uint64_t t = now_ms();
    if (event.isRelease()) {
        if (!layout_down_.erase(k)) return false;
        layoutApply(layout_.up(k, t));
    } else {
        if (!layout_.handles(k)) return false;
        if (layout_down_.count(k) && !layout_.repeat) { event.filterAndAccept(); return true; }   // 押しっぱなしの繰り返しを止める
        layout_down_.insert(k);
        layoutApply(layout_.down(k, st.test(fcitx::KeyState::Shift), t));
    }
    layoutArm();
    event.filterAndAccept();
    return true;
}

void ShuntiState::layoutArm() {
    layout_timer_.reset();
    if (!layout_.waiting()) return;
    layout_timer_ = engine_->instance()->eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + layout_.window_ms * 1000, 1000, [this](fcitx::EventSourceTime*, uint64_t) {
            layoutApply(layout_.tick(now_ms()));
            if (layout_.waiting()) {   // まだ待つなら次の時間切れまで
                layout_timer_->setNextInterval(layout_.window_ms * 1000);
                layout_timer_->setOneShot();
            }
            return true;
        });
}

void ShuntiState::layoutApply(const std::vector<Layout::Out>& outs) {
    if (outs.empty()) return;
    const bool letters = layout_.kind() == Layout::Kind::Letters;   // ACT・SKY などの読み替えた字はローマ字として打つ
    for (const auto& o : outs) {
        if (!o.text.empty()) {
            if (letters) {
                for (char16_t c : o.text) {
                    KeyEvent ev;
                    ev.key = Key::Char;
                    ev.ch = c;
                    composer_.press(ev);
                }
            } else {
                composer_.type_kana(o.text);
            }
            continue;
        }
        KeyEvent ev;
        fcitx::Key fk;
        if (o.key == "bs") { ev.key = Key::Backspace; fk = fcitx::Key(FcitxKey_BackSpace); }
        else if (o.key == "enter") { ev.key = Key::Enter; fk = fcitx::Key(FcitxKey_Return); }
        else if (o.key == "left") { ev.key = Key::Left; fk = fcitx::Key(FcitxKey_Left); }
        else if (o.key == "right") { ev.key = Key::Right; fk = fcitx::Key(FcitxKey_Right); }
        else if (o.key == "space") { ev.key = Key::Space; fk = fcitx::Key(FcitxKey_space); }
        else if (o.key == "henkan") ev.key = Key::Henkan;
        else if (o.key == "muhenkan") ev.key = Key::Muhenkan;
        else continue;
        if (composer_.will_handle(ev)) composer_.press(ev);
        else if (fk.isValid()) { apply(); ic_->forwardKey(fk, false); ic_->forwardKey(fk, true); }   // 何も打っていないときはアプリへ
    }
    apply();
}

void ShuntiState::focusIn() {
    composer_.reset_history();
    engine_->recordClip(ic_);
}

bool ShuntiState::clipKey(fcitx::KeyEvent& event) {
    if (event.isRelease()) return clip_open_;
    auto& clips = engine_->clips();
    if (!clip_open_) {
        if (composer_.composing() || !engine_->clipEnabled() || !event.key().checkKeyList(engine_->clipKeys())) return false;
        engine_->recordClip(ic_);
        clip_open_ = true;
        clip_sel_ = 0;
        applyClip();
        event.filterAndAccept();
        return true;
    }
    const fcitx::Key k = event.key();
    const int n = int(clips.size());
    const int page = Composer::PAGE;
    if (k.check(FcitxKey_Escape) || k.checkKeyList(engine_->clipKeys())) clip_open_ = false;
    else if (k.check(FcitxKey_Down) || k.check(FcitxKey_Tab)) clip_sel_ = n ? (clip_sel_ + 1) % n : 0;
    else if (k.check(FcitxKey_Up) || k.check(FcitxKey_ISO_Left_Tab, fcitx::KeyState::Shift)) clip_sel_ = n ? (clip_sel_ + n - 1) % n : 0;
    else if (k.check(FcitxKey_Page_Down)) clip_sel_ = std::min(n - 1, (clip_sel_ / page + 1) * page);
    else if (k.check(FcitxKey_Page_Up)) clip_sel_ = std::max(0, (clip_sel_ / page - 1) * page);
    else if (k.check(FcitxKey_Return) || k.check(FcitxKey_KP_Enter) || k.check(FcitxKey_space)) { selectClip(clip_sel_); event.filterAndAccept(); return true; }
    else if (k.check(FcitxKey_Delete)) { if (clip_sel_ < n) engine_->removeClip(size_t(clip_sel_)); clip_sel_ = std::min(clip_sel_, int(clips.size()) - 1); }
    else if (k.check(FcitxKey_p, fcitx::KeyState::Ctrl)) { if (clip_sel_ < n) engine_->pinClip(size_t(clip_sel_)); }
    else if (k.sym() >= FcitxKey_1 && k.sym() <= FcitxKey_9 && !k.states().testAny(fcitx::KeyStates{fcitx::KeyState::Ctrl, fcitx::KeyState::Alt})) {
        const int i = clip_sel_ / page * page + int(k.sym() - FcitxKey_1);
        if (i < n && int(k.sym() - FcitxKey_1) < page) { selectClip(i); event.filterAndAccept(); return true; }
    } else if (k.isModifier()) {
        return true;   // Shift などだけでは閉じない
    } else {
        clip_open_ = false;   // ほかのキー: 閉じてから、そのキーはふつうに扱う
        applyClip();
        return false;
    }
    if (clip_sel_ < 0) clip_sel_ = 0;
    applyClip();
    event.filterAndAccept();
    return true;
}

void ShuntiState::selectClip(int index) {
    auto& clips = engine_->clips();
    clip_open_ = false;
    if (index >= 0 && index < int(clips.size())) {
        const std::string t = clips[size_t(index)].text;
        engine_->useClip(size_t(index));
        applyClip();
        ic_->commitString(t);
        return;
    }
    applyClip();
}

void ShuntiState::applyClip() {
    auto& panel = ic_->inputPanel();
    panel.reset();
    auto& clips = engine_->clips();
    if (clip_open_) {
        panel.setAuxUp(fcitx::Text(clips.empty() ? "クリップボードの履歴はまだありません" : "クリップボードの履歴"));
        if (!clips.empty()) {
            panel.setAuxDown(fcitx::Text("数字・Enter で入れる  Delete で消す  Ctrl+P で固定  Esc で閉じる"));
            auto list = std::make_unique<fcitx::CommonCandidateList>();
            list->setPageSize(Composer::PAGE);
            list->setLayoutHint(fcitx::CandidateLayoutHint::Vertical);
            std::vector<std::string> labels;
            for (int i = 1; i <= Composer::PAGE; i++) labels.push_back(std::to_string(i) + ". ");
            list->setLabels(labels);
            for (size_t i = 0; i < clips.size(); i++)
                list->append<ClipCandidate>(engine_, int(i), (clips[i].pinned ? "[固定] " : "") + clip_preview(clips[i].text));
            const int sel = std::clamp(clip_sel_, 0, int(clips.size()) - 1);
            list->setPage(sel / Composer::PAGE);
            list->setGlobalCursorIndex(sel);
            panel.setCandidateList(std::move(list));
        }
    }
    ic_->updatePreedit();
    ic_->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
}

// 再変換: 選んでいる文字を読みに戻して変換し直す (Windows 版の変換キーと同じ。#112)。
// 選んだ範囲はアプリが教えてくれる周りの文字から取る。読みが分からなければ何もしない。
// 選んだ文字は消さない: 変換中の文字を出すとアプリが置き換える。deleteSurroundingText で消すと、Wayland の
// text-input-v3 は消す長さを選択の外側から数えるので、選んでいない手前の文字まで消える
bool ShuntiState::reconvert() {
    if (!ic_->capabilityFlags().test(fcitx::CapabilityFlag::SurroundingText)) return false;
    const auto& st = ic_->surroundingText();
    if (!st.isValid() || st.cursor() == st.anchor()) return false;
    const unsigned a = std::min(st.cursor(), st.anchor()), b = std::max(st.cursor(), st.anchor());
    const std::string& t = st.text();
    if (b > fcitx::utf8::length(t)) return false;
    const size_t from = fcitx::utf8::ncharByteLength(t.begin(), a);
    const size_t len = fcitx::utf8::ncharByteLength(t.begin() + from, b - a);
    const u16 selected = from_utf8(t.substr(from, len));
    const u16 reading = composer_.reading_of(selected);
    if (reading.empty()) return false;
    if (!composer_.start_reconvert(reading, selected)) return false;
    ic_->surroundingText().invalidate();   // 使い終わった選択。アプリが新しい文を教えてくる前にもう一度押しても、同じ文を 2 度入れない
    apply();
    return true;
}

void ShuntiState::keyEvent(fcitx::KeyEvent& event) {
    if (clipKey(event)) return;
    if (!event.isRelease()) engine_->recordClip(ic_);
    if (!composer_.composing()) useLayout(engine_->layoutName());
    if (layoutKey(event)) return;
    if (event.isRelease()) return;
    composer_.options.secure_field = ic_->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive);   // パスワードの欄: 打った文を残さない
    KeyEvent ev;
    if (!to_key(event.key(), ev)) return;
    if (!composer_.composing()) {   // 設定の画面で変えた分
        engine_->applyConfig(composer_);
        engine_->useModel();
    }
    if (!composer_.composing() && ev.key == Key::Henkan && reconvert()) { event.filterAndAccept(); return; }
    if (!composer_.will_handle(ev)) {
        // 何も打っていないときにアプリへ渡すキー (Backspace・Enter・矢印): 文の流れに知らせる
        if (!composer_.composing() && ev.key != Key::Char) {
            const bool had = !composer_.view().post.empty();
            composer_.passthrough(ev);
            if (had) apply();
        }
        return;
    }
    composer_.press(ev);
    apply();
    event.filterAndAccept();
}

void ShuntiState::apply() {
    u16 commit = composer_.take_commit();
    if (!commit.empty()) ic_->commitString(to_utf8(commit));
    const View& v = composer_.view();
    auto& panel = ic_->inputPanel();
    panel.reset();
    if (!v.text.empty()) {
        // 入力中の文字: 入力中・変換済みは下線、選んでいる文節は強調
        fcitx::Text t;
        int pos = 0;
        auto put = [&](int start, int len, fcitx::TextFormatFlags flags) {
            if (len > 0) t.append(to_utf8(v.text.substr(size_t(start), size_t(len))), flags);
        };
        for (const Span& sp : v.spans) {
            put(pos, sp.start - pos, fcitx::TextFormatFlag::Underline);
            put(sp.start, sp.len, sp.kind == SpanKind::Focused ? fcitx::TextFormatFlags{fcitx::TextFormatFlag::HighLight}
                                                                  : fcitx::TextFormatFlags{fcitx::TextFormatFlag::Underline});
            pos = sp.start + sp.len;
        }
        put(pos, int(v.text.size()) - pos, fcitx::TextFormatFlag::Underline);
        t.setCursor(int(to_utf8(v.text.substr(0, size_t(std::max(0, v.caret)))).size()));
        if (ic_->capabilityFlags().test(fcitx::CapabilityFlag::Preedit)) panel.setClientPreedit(t);
        else panel.setPreedit(t);
        // 読みの帯 (Windows 版の「入力中の字の上に読みを表示する」): ライブ変換で漢字になっているとき、打った読みを候補の窓の上の行に出す
        if (engine_->typedStrip() && !v.typed.empty() && v.typed != v.text) panel.setAuxUp(fcitx::Text(to_utf8(v.typed)));
    }
    // 文の流れの続き (確定した後。Tab で 1 つ目を入れる)
    if (v.text.empty() && !v.post.empty()) {
        std::string a = "続き (Tab):";
        for (size_t i = 0; i < v.post.size(); i++) a += "  " + to_utf8(v.post[i]);
        panel.setAuxUp(fcitx::Text(a));
    }
    // 提案 (候補の上の補助の行に。Shift+Enter で 1 つ目を確定)
    if (!v.sugg.empty()) {
        // 選んでいる提案は [ ] で囲む (Shift+↓ で列に入り ←→ で選ぶ)
        std::string a = "提案 (Shift+↓):";
        for (size_t i = 0; i < v.sugg.size() && i < 6; i++)
            a += int(i) == v.sugg_sel ? "  [" + to_utf8(v.sugg[i]) + "]" : "  " + to_utf8(v.sugg[i]);
        if (panel.auxUp().empty()) panel.setAuxUp(fcitx::Text(a));
        else panel.setAuxDown(fcitx::Text(a));
    }
    if (v.cand_open && !v.cands.empty()) {
        auto list = std::make_unique<fcitx::CommonCandidateList>();
        list->setPageSize(Composer::PAGE);
        list->setLayoutHint(fcitx::CandidateLayoutHint::Vertical);
        std::vector<std::string> labels;
        for (int i = 1; i <= Composer::PAGE; i++) labels.push_back(std::to_string(i) + ". ");
        list->setLabels(labels);
        // 提案の種類は候補の後ろに添える (もしかして・絵文字 …。2026-10-14)
        for (size_t i = 0; i < v.cands.size(); i++) {
            std::string t = to_utf8(v.cands[i]);
            if (i < v.cand_notes.size() && !v.cand_notes[i].empty()) t += "  " + to_utf8(v.cand_notes[i]);
            if (i < v.cand_inferred.size() && v.cand_inferred[i]) t += "  (推測)";
            list->append<Candidate>(engine_, int(i), t);
        }
        if (v.cand_sel >= 0 && v.cand_sel < int(v.cands.size())) {
            list->setPage(v.cand_sel / Composer::PAGE);   // 選んでいる候補のページを見せる (1〜9 の数字と同じページ)
            list->setGlobalCursorIndex(v.cand_sel);
        }
        panel.setCandidateList(std::move(list));
    }
    // 新語追加の確認 (推し量った読みの提案)。Linux にはユーザー辞書の登録画面が無いので、
    // 編集は出さず、追加・キャンセルだけを候補の窓に出す。時間切れは無く、次の打鍵でキャンセルになる。
    if (!v.notice.empty() && !(v.cand_open && !v.cands.empty())) {
        panel.setAuxUp(fcitx::Text("新語追加"));
        panel.setAuxDown(fcitx::Text(to_utf8(v.notice)));
        auto list = std::make_unique<fcitx::CommonCandidateList>();
        list->setPageSize(2);
        list->setLayoutHint(fcitx::CandidateLayoutHint::Horizontal);
        list->setLabels({"", ""});
        list->append<NoticeCandidate>(engine_, false);
        list->append<NoticeCandidate>(engine_, true);
        panel.setCandidateList(std::move(list));
    }
    ic_->updatePreedit();
    ic_->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
}

void ShuntiState::finish() {
    if (composer_.composing()) composer_.finish();
    apply();
}

void ShuntiState::cancel() {
    if (composer_.composing()) composer_.cancel();
    apply();
}

void ShuntiState::selectCandidate(int index) {
    composer_.select_candidate(index);
    apply();
}

void ShuntiState::noticeAction(bool add) {
    if (add) composer_.confirm_inferred();
    else composer_.cancel_inferred();
    apply();
}

// ---------------------------------------------------------------- エンジン

ShuntiEngine::ShuntiEngine(fcitx::Instance* instance)
    : instance_(instance), factory_([this](fcitx::InputContext& ic) { return new ShuntiState(this, &ic); }) {
    instance_->inputContextManager().registerProperty("shuntiState", &factory_);
    reloadConfig();
}

Core& ShuntiEngine::core() {
    if (!core_) {
        core_ = std::make_unique<Core>();   // 辞書とモデルは最初に使うときに開く
        useModel();
    }
    return *core_;
}

void ShuntiEngine::useModel() {
    if (core_) core_->use_model(*config_.model == ModelSize::Light ? "light" : "standard");
    if (core_) core_->conv.set_suggest(true);   // 提案は候補に混ぜて種類を添える (分けて出す設定は廃止、2026-10-23)
}

void ShuntiEngine::applyConfig(Composer& c) const {
    c.options.live = *config_.live;
    c.options.live_commit = *config_.liveCommit;
    c.options.live_display = *config_.liveDisplay;
    c.options.space_fullwidth = *config_.spaceFullwidth;
    c.options.digits_fullwidth = *config_.digitsFullwidth;
    c.options.punct = int(*config_.punct);
    c.options.punct_commit = *config_.punctCommit;
    c.options.space_literal = *config_.spaceLiteral;
    c.options.caps_alpha = *config_.capsAlpha;
    c.options.numpad = int(*config_.numpad);
    c.options.rephrase = *config_.rephrase;
    c.options.proofread = *config_.proofread;
    c.options.private_mode = *config_.privateMode;
    Composer::PAGE = std::clamp(*config_.pageSize, 5, 9);
    c.options.learn_unknown_words = *config_.learnUnknownWords;
    c.options.infer_readings = *config_.inferReadings && *config_.learnUnknownWords;
    // AI学習 (既定オフ)。変わらなければ何もしない
    if (core_) core_->conv.set_ai_learn(*config_.aiLearn ? user_dir() / "ai_learn.bin" : fs::path());
}

// ---------------------------------------------------------------- クリップボードの履歴

namespace {
constexpr size_t CLIP_MAX_ITEMS = 50;
constexpr int64_t CLIP_MAX_AGE = 30LL * 24 * 3600;
constexpr size_t CLIP_MAX_BYTES = 64 * 1024;   // これより長い文は残さない
}  // namespace

void ShuntiEngine::loadClips() {
    if (clips_loaded_) return;
    clips_loaded_ = true;
    std::string s;
    json::Value v;
    if (!read_file(user_dir() / "clips.json", s) || !json::Parser(s).parse(v)) return;
    const json::Value* items = v.get("items");
    if (!items || items->type != json::Value::Array) return;
    for (const auto& e : items->arr) {
        ClipItem c;
        c.text = e.get_str("text");
        if (const json::Value* t = e.get("time"); t && t->type == json::Value::Number) c.time = int64_t(t->num);
        if (const json::Value* p = e.get("pinned"); p && p->type == json::Value::Bool) c.pinned = p->b;
        if (!c.text.empty()) clips_.push_back(std::move(c));
    }
    if (!clips_.empty()) last_clip_ = clips_.front().text;
    trimClips();
}

void ShuntiEngine::saveClips() {
    std::string o = "{\"items\": [";
    for (size_t i = 0; i < clips_.size(); i++) {
        if (i) o += ",";
        o += "\n  {\"text\": " + json::quote(clips_[i].text) + ", \"time\": " + std::to_string(clips_[i].time) +
             ", \"pinned\": " + (clips_[i].pinned ? "true" : "false") + "}";
    }
    o += "\n]}\n";
    write_file_atomic(user_dir() / "clips.json", o);
}

void ShuntiEngine::trimClips() {
    const int64_t old = int64_t(std::time(nullptr)) - CLIP_MAX_AGE;
    std::vector<ClipItem> keep;
    size_t n = 0;
    for (auto& c : clips_) {
        if (c.pinned || (c.time >= old && n < CLIP_MAX_ITEMS)) {
            if (!c.pinned) n++;
            keep.push_back(std::move(c));
        }
    }
    clips_ = std::move(keep);
}

void ShuntiEngine::recordClip(fcitx::InputContext* ic) {
    if (!*config_.clipHistory || *config_.privateMode) return;
    loadClips();
    auto* cb = clipboard();
    if (!cb) return;
    std::string t = cb->call<fcitx::IClipboard::clipboard>(ic);
    if (t.empty() || t == last_clip_ || t.size() > CLIP_MAX_BYTES) return;
    last_clip_ = t;
    bool pinned = false;
    for (size_t i = 0; i < clips_.size(); i++)
        if (clips_[i].text == t) { pinned = clips_[i].pinned; clips_.erase(clips_.begin() + long(i)); break; }
    clips_.insert(clips_.begin(), ClipItem{t, int64_t(std::time(nullptr)), pinned});
    trimClips();
    saveClips();
}

void ShuntiEngine::useClip(size_t i) {
    if (i >= clips_.size()) return;
    ClipItem c = clips_[i];
    clips_.erase(clips_.begin() + long(i));
    c.time = int64_t(std::time(nullptr));
    clips_.insert(clips_.begin(), c);
    saveClips();
}

void ShuntiEngine::removeClip(size_t i) {
    if (i >= clips_.size()) return;
    clips_.erase(clips_.begin() + long(i));
    saveClips();
}

void ShuntiEngine::pinClip(size_t i) {
    if (i >= clips_.size()) return;
    clips_[i].pinned = !clips_[i].pinned;
    saveClips();
}

std::string ShuntiEngine::layoutName() const { return LayoutChoiceToString(*config_.layout); }

void ShuntiEngine::setConfig(const fcitx::RawConfig& raw) {
    config_.load(raw, true);
    fcitx::safeSaveAsIni(config_, "conf/shunti.conf");
}

void ShuntiEngine::reloadConfig() { fcitx::readAsIni(config_, "conf/shunti.conf"); }

void ShuntiEngine::keyEvent(const fcitx::InputMethodEntry&, fcitx::KeyEvent& event) { state(event.inputContext())->keyEvent(event); }

void ShuntiEngine::activate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) {
    state(event.inputContext())->focusIn();
}

void ShuntiEngine::deactivate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) {
    state(event.inputContext())->finish();   // 別の入力方法に切り替えた: 見えているまま確定
}

void ShuntiEngine::reset(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) {
    // 入力欄から離れた: 見えているまま確定 (Windows 版と同じ)。アプリが入力欄を作り直した: 捨てる
    if (event.type() == fcitx::EventType::InputContextFocusOut) state(event.inputContext())->finish();
    else state(event.inputContext())->cancel();
}

}  // namespace fx
}  // namespace shunti

FCITX_ADDON_FACTORY(shunti::fx::ShuntiEngineFactory);
