// TextService から見た組み立ての窓口 (説明は composer_api.h)
#include "composer_api.h"

#include <windows.h>

#include <atomic>
#include <chrono>

#include "../core/composer_wire.h"
#include "globals.h"
#include "host_proto.h"
#include "input_log.h"

namespace shunti {
namespace win {

bool fill_layout_typo(const Layout* layout, const std::vector<std::string>& units_in, bool units_ok, const u16& raw, bool raw_valid,
                      Composer::LayoutTypo& lt) {
    if (!layout || !layout->loaded()) { lt.qwerty = true; return true; }   // 配列なし: 組み立てが打ったキーを QWERTY のローマ字の単位にする
    std::vector<std::string> units;
    if (layout->kind() == Layout::Kind::Romaji && !layout->has_key_map()) {
        if (!raw_valid) return false;
        for (char16_t c : raw) {
            if (c >= 0x80 || (c >= u'A' && c <= u'Z')) return false;   // 大文字 (英字のまま) は直さない
            units.push_back(std::string(1, char(c)));
        }
    } else {
        if (!units_ok) return false;
        units = units_in;
    }
    if (units.empty()) return false;
    lt.letters = layout->kind() == Layout::Kind::Letters || layout->kind() == Layout::Kind::Romaji;
    lt.orig.clear();
    for (auto& u : units) {
        lt.orig.push_back(layout->unit_text(u));
        if (lt.orig.back().empty()) return false;
    }
    lt.alts = layout->typo_variants(units);
    return true;
}

namespace {

// 入力の記録用のキーの名前: 字はそのまま、それ以外は {bs} {sp} のように (Shift つきは {S-left})
std::string key_name(const KeyEvent& ev) {
    if (ev.key == Key::Char) return to_utf8(u16(1, ev.ch));
    static const char* names[] = {"", "sp", "enter", "bs", "del", "esc", "left", "right", "up", "down", "home", "end", "tab",
                                  "pgup", "pgdn", "f6", "f7", "f8", "f9", "f10", "henkan", "muhenkan", "eisu", "commit_seg"};
    return std::string("{") + (ev.shift ? "S-" : "") + names[int(ev.key)] + "}";
}

bool process_restricted() {   // 管理者として動くアプリ・サンドボックス (AppContainer)
    HANDLE tok = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) return true;
    TOKEN_ELEVATION el{};
    DWORD ac = 0, n = 0;
    const bool elevated = GetTokenInformation(tok, TokenElevation, &el, sizeof el, &n) && el.TokenIsElevated;
    const bool container = GetTokenInformation(tok, TokenIsAppContainer, &ac, sizeof ac, &n) && ac;
    CloseHandle(tok);
    return elevated || container;
}

// ------------------------------------------------------------------ このプロセスの中の組み立て

class LocalComposer : public ComposerApi {
public:
    explicit LocalComposer(const std::string& app)
        : c_(core().conv.ok() ? &core().conv : nullptr, &core().learning, &core().dict, user_dir() / L"unknown_words.json"), pkg_(in_package()) {
        Core& k = core();
        if (const size_t kp = k.cached_keep()) { c_.set_keep(kp); keep_saved_ = true; }   // 前に測った打つ速さ
        if (INPUT_LOG_ENABLED) c_.perf_hook = [](const char* op, double ms) { perf_log(op, ms); };
        if (INPUT_LOG_ENABLED)
            c_.set_unk_trace([this](const char* what, const u16& r, const u16& s, const std::string& extra) {
                if (!c_.options.secure_field && !c_.options.private_mode) input_log_unk(what, r, s, extra);
            });
        c_.set_style_log(&k.style);
        c_.set_rephrase(&k.synonyms, &k.proof);
        c_.set_homophones(&k.homophones);
        c_.set_app(app);
        c_.flow = &k.flow;
        c_.set_context_provider([this] { return left_ctx ? left_ctx() : u16(); });
        c_.layout_typo = [this](Composer::LayoutTypo& lt) {
            static const std::vector<std::string> none;
            return fill_layout_typo(layout, layout_units ? *layout_units : none, layout_units_ok && *layout_units_ok, c_.raw_keys(),
                                    c_.raw_keys_valid(), lt);
        };
        if (INPUT_LOG_ENABLED)
            c_.on_log = [this](const LogEvent& e) {
                if (!c_.options.secure_field && !c_.options.private_mode) input_log(e);   // パスワードの欄・プライベートの間は残さない
            };
    }
    bool remote() const override { return false; }
    bool composing() const override { return c_.composing(); }
    bool converting() const override { return c_.converting(); }
    bool pending_unconverted() const override { return c_.pending_unconverted(); }
    bool live_waiting() const override { return c_.live_waiting(); }
    const View& view() const override { return c_.view(); }
    const std::pair<u16, u16>& undoable() const override { return c_.undoable(); }
    const u16& raw_keys() const override { return c_.raw_keys(); }
    bool raw_keys_valid() const override { return c_.raw_keys_valid(); }
    bool will_handle(const KeyEvent& ev) const override { return c_.will_handle(ev); }

    bool press(const KeyEvent& ev) override {
        sync();
        const bool r = c_.press(ev);
        if (!keep_saved_ && c_.calibrated()) { core().save_keep(c_.keep()); keep_saved_ = true; }
        if (INPUT_LOG_ENABLED && !c_.options.secure_field && !c_.options.private_mode) input_log_key(key_name(ev), c_.view().text);
        return r;
    }
    void passthrough(const KeyEvent& ev) override { sync(); c_.passthrough(ev); }
    void type_kana(const u16& s) override { sync(); c_.type_kana(s); }
    void select_candidate(int i) override { sync(); c_.select_candidate(i); }
    void select_suggestion(int i) override { sync(); c_.select_suggestion(i); }
    void select_post(int i) override { sync(); c_.select_post(i); }
    void finish() override { sync(); c_.finish(); }
    void cancel() override { sync(); c_.cancel(); }
    bool confirm_inferred() override { sync(); return c_.confirm_inferred(); }
    void cancel_inferred() override { sync(); c_.cancel_inferred(); }
    bool edit_inferred(const u16& r, const u16& s) override { sync(); return c_.edit_inferred(r, s); }
    bool flush_live() override { sync(); return c_.flush_live(); }
    bool undo_commit() override { sync(); return c_.undo_commit(); }
    bool start_reconvert(const u16& r, const u16& o) override { sync(); return c_.start_reconvert(r, o); }
    void reset_history() override { c_.reset_history(); }
    void clear_recent() override { c_.clear_recent(); }
    u16 take_commit() override { return c_.take_commit(); }
    u16 romaji_reading(const u16& t) override { return c_.romaji_reading(t); }
    u16 reading_of(const u16& t) override { return c_.reading_of(t); }
    void set_romaji(bool extended, bool clear_base, const std::vector<std::pair<u16, u16>>& pairs) override {
        c_.reset_romaji();
        if (extended) c_.set_romaji_extended(true);
        if (clear_base) c_.clear_romaji_table();
        for (auto& [k, v] : pairs) c_.add_romaji(k, v);
    }
    void log_simple(const char* kind, const std::string& extra) override {
        if (INPUT_LOG_ENABLED && !options.private_mode && !options.secure_field) input_log_simple(kind, extra);
    }

private:
    void sync() {
        c_.options = options;
        if (pkg_) c_.options.private_mode = true;   // ストア形式のアプリの中では学習を書かない (書くとアプリ専用の写しができる)
    }
    Composer c_;
    bool pkg_;
    bool keep_saved_ = false;
};

// ------------------------------------------------------------------ 常駐のプロセスの組み立て

void launch_host();

enum class ConnectResult { Ok, Unavailable, Incompatible };

// 版が合わない常駐とつながったら、このプロセスではもうつながない (入力欄に移るたびに待たない)
std::atomic<bool> g_remote_incompatible{false};
bool remote_incompatible() { return g_remote_incompatible.load(std::memory_order_relaxed); }
void mark_remote_incompatible() { g_remote_incompatible.store(true, std::memory_order_relaxed); }

// つないだ相手が、この DLL と同じフォルダの shunti_host.exe か (同じ名前のパイプを作った別のプロセスに、打った字を渡さない)
bool is_our_host(HANDLE pipe) {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    std::wstring exe(32768, L'\0');
    DWORD n = DWORD(exe.size());
    const bool ok = QueryFullProcessImageNameW(p, 0, exe.data(), &n);
    CloseHandle(p);
    if (!ok) return false;
    exe.resize(n);
    std::error_code ec;   // 別の書き方のパス (リンクなど) でも同じファイルなら通す
    return std::filesystem::equivalent(exe, module_dir() / L"shunti_host.exe", ec) && !ec;
}

class RemoteComposer : public ComposerApi {
public:
    ~RemoteComposer() override {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        if (ev_) CloseHandle(ev_);
    }
    // つないで版を決め、組み立てを 1 つ作る
    ConnectResult connect(const std::string& app, DWORD wait_ms) {
        if (remote_incompatible()) return ConnectResult::Incompatible;
        const std::wstring name = host::pipe_name();
        const auto until = GetTickCount64() + wait_ms;
        for (;;) {
            pipe_ = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (pipe_ != INVALID_HANDLE_VALUE) break;
            const DWORD e = GetLastError();
            if (GetTickCount64() >= until) return ConnectResult::Unavailable;
            if (e == ERROR_PIPE_BUSY) WaitNamedPipeW(name.c_str(), 200);
            else if (e == ERROR_FILE_NOT_FOUND) Sleep(50);
            else return ConnectResult::Unavailable;   // 入れない (サンドボックスの中など)
        }
        if (!is_our_host(pipe_)) {
            close_pipe();
            return ConnectResult::Unavailable;
        }
        if (!ev_) ev_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        app_ = app;
        wire::Writer w;
        w.u8(host::Hello);
        w.u32(uint32_t(host::PROTO));
        w.u32(uint32_t(host::PROTO));   // 新しい DLL は今の版だけ話す (古い常駐とはつながらず予備に替える)
        w.bytes(app);
        std::string in;
        if (!exchange(w, in, 8000)) {   // 常駐のプロセスが辞書とモデルを開くのを待つことがある
            close_pipe();
            return ConnectResult::Unavailable;
        }
        wire::Reader r(in.data(), in.size());
        const uint8_t status = r.u8();
        const uint32_t host_proto = r.u32(), host_min = r.u32(), host_max = r.u32(), agreed = r.u32();
        if (!r.ok()) {   // 手順が違う (版が合わない)
            close_pipe();
            mark_remote_incompatible();
            return ConnectResult::Incompatible;
        }
        if (status != 0 || int(agreed) < host::MIN_PROTO || int(agreed) > host::PROTO || agreed < host_min ||
            agreed > host_max || host_min > host_max || host_proto < host_min || host_proto > host_max) {
            close_pipe();
            mark_remote_incompatible();
            return ConnectResult::Incompatible;
        }
        proto_ = int(agreed);
        if (!read_state(r)) {
            close_pipe();
            return ConnectResult::Unavailable;
        }
        return ConnectResult::Ok;
    }

    bool remote() const override { return !fb_; }
    bool composing() const override { return fb_ ? fb_->composing() : state_ != 0; }
    bool converting() const override { return fb_ ? fb_->converting() : state_ == 2; }
    bool pending_unconverted() const override { return fb_ ? fb_->pending_unconverted() : state_ == 1 && !view_.text.empty(); }
    bool live_waiting() const override { return fb_ ? fb_->live_waiting() : live_wait_; }
    const View& view() const override { return fb_ ? fb_->view() : view_; }
    const std::pair<u16, u16>& undoable() const override { return fb_ ? fb_->undoable() : undo_; }
    const u16& raw_keys() const override { return fb_ ? fb_->raw_keys() : raw_; }
    bool raw_keys_valid() const override { return fb_ ? fb_->raw_keys_valid() : raw_valid_; }
    bool will_handle(const KeyEvent& ev) const override {
        return fb_ ? fb_->will_handle(ev) : Composer::will_handle_for(state_, view_.post.empty(), ev);
    }

    bool press(const KeyEvent& ev) override {
        if (fb()) return fb_->press(ev);
        wire::Writer w = begin(host::Press);
        wire::put(w, ev);
        return call(w) && ret_;
    }
    void passthrough(const KeyEvent& ev) override {
        if (fb()) return fb_->passthrough(ev);
        wire::Writer w = begin(host::Passthrough);
        wire::put(w, ev);
        call(w);
    }
    void type_kana(const u16& s) override {
        if (fb()) return fb_->type_kana(s);
        wire::Writer w = begin(host::TypeKana);
        w.str(s);
        call(w);
    }
    void select_candidate(int i) override { if (fb()) return fb_->select_candidate(i); index_op(host::SelectCandidate, i); }
    void select_suggestion(int i) override { if (fb()) return fb_->select_suggestion(i); index_op(host::SelectSuggestion, i); }
    void select_post(int i) override { if (fb()) return fb_->select_post(i); index_op(host::SelectPost, i); }
    void finish() override { if (fb()) return fb_->finish(); wire::Writer w = begin(host::Finish); call(w); }
    void cancel() override { if (fb()) return fb_->cancel(); wire::Writer w = begin(host::Cancel); call(w); }
    bool confirm_inferred() override {
        if (fb()) return fb_->confirm_inferred();
        wire::Writer w = begin(host::ConfirmInferred);
        return call(w) && ret_;
    }
    void cancel_inferred() override {
        if (fb()) return fb_->cancel_inferred();
        wire::Writer w = begin(host::CancelInferred);
        call(w);
    }
    bool edit_inferred(const u16& r, const u16& s) override {
        if (fb()) return fb_->edit_inferred(r, s);
        wire::Writer w = begin(host::EditInferred);
        w.str(r);
        w.str(s);
        return call(w) && ret_;
    }
    bool flush_live() override { if (fb()) return fb_->flush_live(); wire::Writer w = begin(host::FlushLive); return call(w) && ret_; }
    bool undo_commit() override { if (fb()) return fb_->undo_commit(); wire::Writer w = begin(host::UndoCommit); return call(w) && ret_; }
    bool start_reconvert(const u16& r, const u16& o) override {
        if (fb()) return fb_->start_reconvert(r, o);
        wire::Writer w = begin(host::StartReconvert);
        w.str(r);
        w.str(o);
        return call(w) && ret_;
    }
    void reset_history() override { if (fb()) return fb_->reset_history(); wire::Writer w = begin(host::ResetHistory); call(w); }
    void clear_recent() override { if (fb()) return fb_->clear_recent(); wire::Writer w = begin(host::ClearRecent); call(w); }
    u16 take_commit() override {
        if (fb_) return fb_->take_commit();
        u16 c;
        c.swap(commit_);
        return c;
    }
    u16 romaji_reading(const u16& t) override { return text_op(host::RomajiReading, t); }
    u16 reading_of(const u16& t) override { return text_op(host::ReadingOf, t); }
    void set_romaji(bool extended, bool clear_base, const std::vector<std::pair<u16, u16>>& pairs) override {
        romaji_ = {extended, clear_base, pairs};   // 切れて予備に替えたときにも使う
        if (fb()) return fb_->set_romaji(extended, clear_base, pairs);
        wire::Writer w = begin(host::SetRomaji);
        w.b(extended);
        w.b(clear_base);
        w.u32(uint32_t(pairs.size()));
        for (auto& [k, v] : pairs) { w.str(k); w.str(v); }
        call(w);
    }
    // 予備に替えずに、設定のフォルダのファイルを常駐のプロセスに書かせる
    bool write_file_only(const std::wstring& name, const std::string& data) {
        wire::Writer w = begin(host::WriteUserFile);
        w.str(u16(name.begin(), name.end()));
        w.bytes(data);
        return roundtrip(w, 4000) && ret_;
    }
    void log_simple(const char* kind, const std::string& extra) override {
        if (!INPUT_LOG_ENABLED) return;
        if (fb()) return fb_->log_simple(kind, extra);
        wire::Writer w = begin(host::LogSimple);
        w.bytes(kind);
        w.bytes(extra);
        call(w);
    }

private:
    struct Romaji { bool extended = false, clear_base = false; std::vector<std::pair<u16, u16>> pairs; bool set = false;
                    Romaji() = default;
                    Romaji(bool e, bool c, std::vector<std::pair<u16, u16>> p) : extended(e), clear_base(c), pairs(std::move(p)), set(true) {} };

    // 予備 (このプロセスの中の組み立て) に替えてあれば、それを返す。TextService が書くのはこちらの options なので、
    // 使うたびに写す (写さないと、替えた後のプライベート・パスワードの欄・設定の変更が届かない)
    ComposerApi* fb() {
        if (fb_) {
            fb_->options = options;
            fb_->layout_name = layout_name;
        }
        return fb_.get();
    }

    // 要求の頭: 命令と手元の文脈 (左の文・配列・設定は変わったときだけ)
    wire::Writer begin(host::Op op) {
        wire::Writer w;
        w.u8(op);
        w.str(left_ctx ? left_ctx() : u16());
        w.bytes(layout_name);
        const bool ok = layout_units_ok && *layout_units_ok;
        w.b(ok);
        const uint32_t n = layout_units ? uint32_t(layout_units->size()) : 0;
        w.u32(n);
        for (uint32_t i = 0; i < n; i++) w.bytes((*layout_units)[i]);
        wire::Writer o;
        wire::put(o, options, proto_);
        const bool changed = o.buf != sent_opts_;
        w.b(changed);
        if (changed) { w.raw(o.buf.data(), o.buf.size()); sent_opts_ = o.buf; }
        return w;
    }
    void index_op(host::Op op, int i) {
        wire::Writer w = begin(op);
        w.i32(i);
        call(w);
    }
    u16 text_op(host::Op op, const u16& t) {
        if (fb()) return op == host::RomajiReading ? fb_->romaji_reading(t) : fb_->reading_of(t);
        wire::Writer w = begin(op);
        w.str(t);
        return call(w) ? ret_str_ : u16();
    }
    bool call(const wire::Writer& w) {
        if (roundtrip(w, 4000)) return true;
        // 常駐のプロセスが止まった・応答しない (入れ直しなど): 起動し直してつなぎ直す。だめならこのプロセスの中の組み立てに替える。
        // どちらでも入力中のものは失う
        if (!reconnect()) fall_back();
        return false;
    }
    bool reconnect() {
        if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
        state_ = 0;
        view_ = View();
        live_wait_ = false;
        raw_.clear();
        raw_valid_ = false;
        commit_.clear();
        sent_opts_.clear();   // 新しい組み立てには設定を送り直す
        ConnectResult res = connect(app_, 300);
        if (res == ConnectResult::Unavailable) {
            if (in_package() || process_restricted()) return false;
            launch_host();
            res = connect(app_, 5000);
        }
        if (res != ConnectResult::Ok) return false;   // 版が合わなければ起動し直さずに予備へ
        if (romaji_.set) {   // ローマ字の表も送り直す (call を使うと、失敗したときにまた reconnect に来る)
            wire::Writer w = begin(host::SetRomaji);
            w.b(romaji_.extended);
            w.b(romaji_.clear_base);
            w.u32(uint32_t(romaji_.pairs.size()));
            for (auto& [k, v] : romaji_.pairs) { w.str(k); w.str(v); }
            if (!roundtrip(w, 4000)) return false;
        }
        return true;
    }
    void fall_back() {
        if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
        auto f = std::make_unique<LocalComposer>(app_);
        f->left_ctx = left_ctx;
        f->layout = layout;
        f->layout_name = layout_name;
        f->layout_units = layout_units;
        f->layout_units_ok = layout_units_ok;
        if (romaji_.set) f->set_romaji(romaji_.extended, romaji_.clear_base, romaji_.pairs);
        fb_ = std::move(f);
        state_ = 0;
        view_ = View();
    }

    // 送って、応答を受け取る (ヘッダの u8 無しの [u32 長さ][中身])
    bool exchange(const wire::Writer& w, std::string& in, DWORD timeout_ms) {
        if (pipe_ == INVALID_HANDLE_VALUE) return false;
        const uint32_t len = uint32_t(w.buf.size());
        std::string out(reinterpret_cast<const char*>(&len), 4);
        out += w.buf;
        if (!io(true, out.data(), out.size(), timeout_ms)) return false;
        uint32_t rlen = 0;
        if (!io(false, reinterpret_cast<char*>(&rlen), 4, timeout_ms) || rlen > (64u << 20)) return false;
        in.assign(rlen, '\0');
        if (rlen && !io(false, in.data(), rlen, timeout_ms)) return false;
        return true;
    }
    void close_pipe() {
        if (pipe_ != INVALID_HANDLE_VALUE) { CloseHandle(pipe_); pipe_ = INVALID_HANDLE_VALUE; }
    }
    // 応答の中身 (先頭の u8 のあと): 戻り値と状態の写し (版 proto_ の見せ方)
    bool read_state(wire::Reader& r) {
        ret_ = r.b();
        ret_str_ = r.str();
        state_ = r.i32();
        live_wait_ = r.b();
        undo_.first = r.str();
        undo_.second = r.str();
        raw_ = r.str();
        raw_valid_ = r.b();
        commit_ += r.str();
        view_ = wire::get_view(r, proto_);
        return r.ok();
    }
    // 送って、応答を読んで状態を写す
    bool roundtrip(const wire::Writer& w, DWORD timeout_ms) {
        std::string in;
        if (!exchange(w, in, timeout_ms)) return false;
        wire::Reader r(in.data(), in.size());
        if (r.u8() != 0) return false;
        return read_state(r);
    }
    bool io(bool write, char* p, size_t n, DWORD timeout_ms) {
        while (n > 0) {
            OVERLAPPED ov{};
            ov.hEvent = ev_;
            ResetEvent(ev_);
            DWORD got = 0;
            const BOOL ok = write ? WriteFile(pipe_, p, DWORD(n), &got, &ov) : ReadFile(pipe_, p, DWORD(n), &got, &ov);
            if (!ok) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                if (WaitForSingleObject(ev_, timeout_ms) != WAIT_OBJECT_0) {
                    CancelIo(pipe_);
                    GetOverlappedResult(pipe_, &ov, &got, TRUE);
                    return false;
                }
                if (!GetOverlappedResult(pipe_, &ov, &got, FALSE)) return false;
            }
            if (got == 0) return false;
            p += got;
            n -= got;
        }
        return true;
    }

    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    HANDLE ev_ = nullptr;
    std::string app_;
    int proto_ = host::PROTO;
    std::string sent_opts_;
    Romaji romaji_;
    std::unique_ptr<ComposerApi> fb_;
    // 直前の応答の写し
    bool ret_ = false;
    u16 ret_str_;
    int state_ = 0;
    bool live_wait_ = false;
    std::pair<u16, u16> undo_;
    u16 raw_;
    bool raw_valid_ = false;
    u16 commit_;
    View view_;
};

void launch_host() {
    static ULONGLONG last = 0;   // 起動できない時に打鍵のたびに起動しないように、10 秒に 1 回まで
    const ULONGLONG now = GetTickCount64();
    if (last && now - last < 10000) return;
    last = now;
    std::wstring cmd = L"\"" + (module_dir() / L"shunti_host.exe").wstring() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    // 起動したアプリが閉じても残るように、アプリのジョブから外して起動する (外せなければそのまま)
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_BREAKAWAY_FROM_JOB | DETACHED_PROCESS, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
        return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

}  // namespace

bool save_user_file(const std::wstring& name, const std::string& data) {
    if (!in_package()) return write_file_atomic(user_dir() / name, data);
    if (remote_incompatible()) return false;
    RemoteComposer r;
    return r.connect("", 1000) == ConnectResult::Ok && r.write_file_only(name, data);
}

std::unique_ptr<ComposerApi> make_composer(const std::string& app) {
    if (!_wgetenv(L"SHUNTI_IME_DATA_DIR") && !remote_incompatible()) {   // ベンチの素の置き場で測るときは、このプロセスの中で組み立てる
        auto r = std::make_unique<RemoteComposer>();
        ConnectResult res = r->connect(app, 300);
        if (res == ConnectResult::Ok) return r;
        // 常駐のプロセスが無い: ストア形式のアプリ・管理者・サンドボックスの中から起動すると、起動したプロセスも同じ制限を受けるので起動しない
        // 版が合わないときは起動し直さず、そのまま予備に替える (覚えたことはプロセス全体で残す)
        if (res == ConnectResult::Unavailable && !in_package() && !process_restricted()) {
            launch_host();
            auto r2 = std::make_unique<RemoteComposer>();
            res = r2->connect(app, 5000);
            if (res == ConnectResult::Ok) return r2;
        }
    }
    return std::make_unique<LocalComposer>(app);
}

}  // namespace win
}  // namespace shunti
