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

#include <spawn.h>
#include <sys/wait.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>

#include "../../core/release_info.h"

extern char** environ;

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

}  // namespace

Core::Core() : learning(user_dir() / "learned.json"), dict(user_dir() / "userdict.json"), style(user_dir() / "style.json") {
    flow.load(user_dir() / "flow.tsv");
    dir_ = data_dir();
    if (dir_.empty()) return;
    lex_ = map_file(dir_ / "kkc_lex.bin", lex_size_);
    std::string t;   // 言い換えと校正の表 (辞書と同じフォルダ。無ければ使わない)
    if (read_file(dir_ / "kkc_synonyms.tsv", t)) synonyms.load(t);
    if (read_file(dir_ / "kkc_proof.tsv", t)) proof.load(t);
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
    // 自分で足した配列 (~/.local/share/shunti-ime/layout_<名前>.tsv) が先、次に配った表
    std::vector<fs::path> dirs = {user_dir(), "/usr/share/shunti-ime/layouts", "/usr/local/share/shunti-ime/layouts"};
    for (auto& d : dirs) {
        std::string t;
        if ((read_file(d / ("layout_" + name + ".tsv"), t) || read_file(d / (name + ".tsv"), t)) && layout_.load(t)) break;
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

void ShuntiState::keyEvent(fcitx::KeyEvent& event) {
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

std::string ShuntiEngine::layoutName() const { return LayoutChoiceToString(*config_.layout); }

void ShuntiEngine::setConfig(const fcitx::RawConfig& raw) {
    config_.load(raw, true);
    fcitx::safeSaveAsIni(config_, "conf/shunti.conf");
}

void ShuntiEngine::reloadConfig() { fcitx::readAsIni(config_, "conf/shunti.conf"); }

void ShuntiEngine::keyEvent(const fcitx::InputMethodEntry&, fcitx::KeyEvent& event) { state(event.inputContext())->keyEvent(event); }

void ShuntiEngine::activate(const fcitx::InputMethodEntry&, fcitx::InputContextEvent& event) {
    state(event.inputContext())->focusIn();
    checkUpdate();
}

// 更新の確認 (Windows 版の設定画面の「更新を確認」と同じ Release を見る)。.deb の入れ直しには管理者の権限が要るので、
// 入れ直しはせず、新しい版と主な変更点・Release のページを通知 (notify-send) で知らせる。
// 調べるのは 1 日 1 回まで (~/.local/share/shunti-ime/update_check.txt の時刻)。取りに行くのは curl (無ければ wget)、裏のスレッドで
void ShuntiEngine::checkUpdate() {
    if (getenv("SHUNTI_NO_UPDATE_CHECK")) return;
    const fs::path stamp = user_dir() / "update_check.txt";
    std::error_code ec;
    const auto t = fs::last_write_time(stamp, ec);
    if (!ec && fs::file_time_type::clock::now() - t < std::chrono::hours(24)) return;
    write_file_atomic(stamp, "checked\n");
    std::thread([] {
        std::string body;
        if (FILE* p = popen("curl -fsSL --max-time 15 'https://api.github.com/repos/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases?per_page=30' 2>/dev/null"
                            " || wget -qO- --timeout=15 'https://api.github.com/repos/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases?per_page=30' 2>/dev/null",
                            "r")) {
            char buf[65536];
            size_t n;
            while ((n = fread(buf, 1, sizeof buf, p)) > 0) body.append(buf, n);
            pclose(p);
        }
        const ReleaseInfo r = latest_release(body, "linux-v", "fcitx5-shunti_", ".deb");
        if (r.version.empty() || !version_older(SHUNTI_VERSION, r.version)) return;
        std::string msg;
        if (!r.changes.empty()) {
            msg = "主な変更点:\n";
            for (auto& c : r.changes) msg += "・" + c + "\n";
            msg += "\n";
        }
        msg += r.page_url;
        const std::string title = "shunti IME の新しい版 " + r.version + " があります (今は " SHUNTI_VERSION ")";
        const char* argv[] = {"notify-send", "-a", "shunti IME", "-i", "shunti-ime", title.c_str(), msg.c_str(), nullptr};
        pid_t pid;
        if (posix_spawnp(&pid, "notify-send", nullptr, nullptr, const_cast<char* const*>(argv), environ) == 0) waitpid(pid, nullptr, 0);
    }).detach();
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
