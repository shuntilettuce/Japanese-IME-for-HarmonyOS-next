// TSF のテキストサービス本体。キーを受けて Composer (desktop/core) に渡し、入力中の文字 (composition) と
// 候補の窓を出し、確定した文を入力欄に入れる。
#pragma once
#include <windows.h>
#include <inputscope.h>
#include <msctf.h>
#include <wrl/client.h>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>

#include "../core/composer.h"
#include "../core/layout.h"
#include "../core/layout_import.h"
#include "../core/shortcut.h"
#include <set>
#include "cand_window.h"
#include "composer_api.h"
#include "voice_inline.h"

namespace shunti {
namespace win {

class LangBarButton;

class TextService : public ITfTextInputProcessorEx,
                    public ITfThreadMgrEventSink,
                    public ITfKeyEventSink,
                    public ITfCompositionSink,
                    public ITfDisplayAttributeProvider,
                    public ITfCompartmentEventSink {
public:
    TextService();
    ~TextService();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfTextInputProcessor(Ex)
    STDMETHODIMP Activate(ITfThreadMgr* tm, TfClientId cid) override;
    STDMETHODIMP Deactivate() override;
    STDMETHODIMP ActivateEx(ITfThreadMgr* tm, TfClientId cid, DWORD flags) override;

    // ITfThreadMgrEventSink
    STDMETHODIMP OnInitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
    STDMETHODIMP OnUninitDocumentMgr(ITfDocumentMgr*) override { return S_OK; }
    STDMETHODIMP OnSetFocus(ITfDocumentMgr* focus, ITfDocumentMgr* prev) override;
    STDMETHODIMP OnPushContext(ITfContext*) override { return S_OK; }
    STDMETHODIMP OnPopContext(ITfContext*) override { return S_OK; }

    // ITfKeyEventSink
    STDMETHODIMP OnSetFocus(BOOL) override { return S_OK; }
    STDMETHODIMP OnTestKeyDown(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) override;
    STDMETHODIMP OnKeyDown(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) override;
    STDMETHODIMP OnTestKeyUp(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) override;
    STDMETHODIMP OnKeyUp(ITfContext* ctx, WPARAM wp, LPARAM lp, BOOL* eaten) override;
    STDMETHODIMP OnPreservedKey(ITfContext* ctx, REFGUID guid, BOOL* eaten) override;

    // ITfCompositionSink
    STDMETHODIMP OnCompositionTerminated(TfEditCookie ec, ITfComposition* comp) override;

    // ITfDisplayAttributeProvider
    STDMETHODIMP EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** out) override;
    STDMETHODIMP GetDisplayAttributeInfo(REFGUID guid, ITfDisplayAttributeInfo** out) override;

    // ITfCompartmentEventSink
    STDMETHODIMP OnChange(REFGUID guid) override;

    // 日本語入力のオン・オフ
    bool is_open();
    void set_open(bool open);
    static std::wstring app_name();
    bool app_open_state(bool def);
    void remember_app_open(bool open, bool keep_newer = false);
    bool clip_wanted_ = false;   // クリップボードの履歴か書き換えを使う (常駐を起こす)
    bool no_shortcuts_ = false;   // このソフトではショートカットを使わない (app_open.tsv の印。Java のソフトは最初から)
    int saved_open_ = -1;         // app_open.tsv に書いてある (読んだ) このソフトのオン・オフ。-1 = まだ
    std::filesystem::file_time_type app_open_seen_{};   // 最後に読み書きしたときの app_open.tsv の更新時刻
    void sync_app_open();
    u16 reconvert_reading(ITfContext* ctx, bool romaji = false, u16* selected = nullptr);
    std::filesystem::file_time_type romaji_stamp_{};   // romaji.tsv を読んだときの更新時刻
    bool romaji_layout_dirty_ = false;   // 配列を替えた: ローマ字の表を作り直す (AZIK など kind romaji の配列は表に綴りを足す)
    // 候補の窓をマウスで選んだ
    void on_candidate_clicked(int index);
    void on_suggestion_clicked(int index);
    // 新語追加の確認 (0 = キャンセル, 1 = 追加, 2 = 編集)
    void notice_action(int kind);

private:
    enum class Action { None, Compose, Open, Close, Toggle, Private, Reconvert, RomajiReconvert, Undo, Layout, OpenSettings, ClearAll,
                        SpaceFull, SpaceHalf, OpenDict, RegisterWord, ModelToggle, ClipHistory, VoiceInput, VoiceConvert, PressManaged };
    // キー配列 (大西・Dvorak・JIS かな・NICOLA・薙刀式。core/layout.h)
    shunti::Layout layout_;
    std::string layout_name_;              // 読み込んだ配列 (設定の値)
    std::set<std::string> layout_down_;    // 配列で受け持って食べたキー (離したときも食べる)
    Microsoft::WRL::ComPtr<ITfContext> layout_ctx_;   // 待っているキーを時間切れで出すときの入力欄
    UINT_PTR layout_timer_ = 0;
    std::string layout_key(LPARAM lp);   // スキャンコードから物理キーの名前 (親指キーの割り当てで読み替え)
    void layout_load(const std::string& name);
    void layout_apply(ITfContext* ctx, const std::vector<shunti::Layout::Out>& outs);
    // 配列で打った打鍵の単位 (Layout::Out::unit) の記録。打ち間違いの直しに使う (入力を始めたら空に、Backspace で 1 つ戻す)
    std::vector<std::string> layout_units_;
    bool layout_units_ok_ = false;
    void layout_arm_timer();
    static void CALLBACK layout_timer_proc(HWND, UINT, UINT_PTR, DWORD);
    Microsoft::WRL::ComPtr<ITfContext> live_ctx_;     // 手が止まったら変換する入力欄
    UINT_PTR live_timer_ = 0;
    void live_arm(ITfContext* ctx);
    void live_stop();
    static void CALLBACK live_timer_proc(HWND, UINT, UINT_PTR, DWORD);
    // 配置待ち (GetTextExt が TS_E_NOLAYOUT) のとき、少し待って窓の位置を取り直す (12/15 Discord の新しいクライアント)
    UINT_PTR pos_timer_ = 0;
    int pos_tries_ = 0;
    Microsoft::WRL::ComPtr<ITfContext> pos_ctx_;
    void pos_retry(ITfContext* ctx);
    void pos_stop();
    static void CALLBACK pos_timer_proc(HWND, UINT, UINT_PTR, DWORD);
    void apply_settings();
    void begin_input(TfEditCookie ec, ITfContext* ctx);
    bool keyboard_disabled(ITfContext* ctx);
    bool undo_matches(ITfContext* ctx);
    void layout_stop();
    bool is_kana_field(TfEditCookie ec, ITfContext* ctx);   // 読みの欄など、ひらがなだけを入れる欄か
    std::vector<InputScope> field_scopes(TfEditCookie ec, ITfContext* ctx);
    bool is_secure_field(TfEditCookie ec, ITfContext* ctx);   // パスワードの欄か (打った文を残さない)
    Action classify(WPARAM vk, LPARAM lp, KeyEvent& ev, ITfContext* ctx);
    bool resolve_shortcut(const std::string& func, bool open, bool composing, ITfContext* ctx, KeyEvent& ev, Action& out);
    bool to_key_event(WPARAM vk, LPARAM lp, KeyEvent& ev);
    // ショートカットの押し方 (2 回・3 回・長押し・修飾キー単独。core/shortcut.h)
    shunti::PressDetector press_;
    std::string press_sig_;
    bool press_synced_ = false;
    UINT_PTR press_timer_ = 0;
    Microsoft::WRL::ComPtr<ITfContext> press_ctx_;
    std::set<uint32_t> press_eaten_keys_;
    bool voice_hold_active_ = false;
    ULONGLONG voice_long_tick_ = 0;   // 声の長押しで始めた時刻 (IME の中と常駐のプロセスの両方から来るので 2 度始めない)
    void on_hook_hold(bool start);
    void press_sync();
    void press_arm_timer();
    void press_stop_timer();
    void press_reset();
    void press_tick();
    static void CALLBACK press_timer_proc(HWND, UINT, UINT_PTR, DWORD);
    bool shortcut_trigger_action(const shunti::PressKey& key, shunti::PressKind kind, ITfContext* ctx, KeyEvent& ev, Action& out);
    void run_press_triggers(const std::vector<shunti::PressDetector::Trigger>& trigs, ITfContext* ctx);
    void execute_action(Action a, ITfContext* ctx, KeyEvent ev, WPARAM wp, LPARAM lp, std::chrono::steady_clock::time_point perf_t0);
    void run_voice_input(ITfContext* ctx, int mode);   // 0 = 切替、1 = 長押しで開始、2 = 長押しを離して停止
    HRESULT edit(ITfContext* ctx, DWORD flags, std::function<void(TfEditCookie)> fn);
    void apply(TfEditCookie ec, ITfContext* ctx);
    u16 read_left_context(TfEditCookie ec, ITfContext* ctx);
    void set_attributes(TfEditCookie ec, ITfContext* ctx, ITfRange* comp_range, const View& v);
    void update_strip(TfEditCookie ec, ITfContext* ctx, const View& v);
    void update_candidates(TfEditCookie ec, ITfContext* ctx, const View& v);
    void end_composition(TfEditCookie ec, ITfContext* ctx);
    void finish_composition(DWORD when = TF_ES_ASYNCDONTCARE);
    HWND context_root(ITfContext* ctx);
    bool context_carry_ok(ITfContext* ctx, HWND old_root);
    void drop_composition(bool clear_text);
    void expire_carry(ITfContext* ctx);
    bool focus_wait();        // 打ちかけなら、同じ入力欄に戻るのを待ち始める
    bool focus_wait_stop();   // 待っていたか
    static void CALLBACK focus_timer_proc(HWND, UINT, UINT_PTR id, DWORD);
    void carry_log(const char* where, bool ok, ULONGLONG age_ms);
    bool init_key_sink();
    void uninit_key_sink();
    bool init_preserved_keys();
    void uninit_preserved_keys();
    bool advise_compartment(const GUID& g, DWORD& cookie);
    void unadvise_compartment(const GUID& g, DWORD& cookie);
    void set_compartment(const GUID& g, DWORD v);
    DWORD get_compartment(const GUID& g, bool* ok = nullptr);
    void update_mode_ui();
    void show_mode_tip(ITfContext* ctx);

    LONG refs_ = 1;
    ITfThreadMgr* tm_ = nullptr;
    TfClientId cid_ = TF_CLIENTID_NULL;
    DWORD tm_sink_cookie_ = TF_INVALID_COOKIE;
    DWORD open_cookie_ = TF_INVALID_COOKIE;
    DWORD conv_cookie_ = TF_INVALID_COOKIE;
    ITfComposition* comp_ = nullptr;
    ITfContext* comp_ctx_ = nullptr;
    TfGuidAtom atom_input_ = TF_INVALID_GUIDATOM, atom_converted_ = TF_INVALID_GUIDATOM, atom_focused_ = TF_INVALID_GUIDATOM, atom_corrected_ = TF_INVALID_GUIDATOM;
    std::unique_ptr<shunti::win::ComposerApi> composer_;   // 常駐のプロセスの組み立て (つながらなければこのプロセスの中)
    bool ensure_composer();
    void place_fallback(bool ok, RECT& rc, HWND hwnd);   // 候補の窓の位置が取れないとき
    // 入力中 (TS_E_NOLAYOUT) はアプリが位置を返さないので、入力前・確定後に取った選択範囲 (キャレット) の四角を窓ごとに覚える
    void cache_caret(ITfContext* ctx);
    void remember_caret(TfEditCookie ec, ITfContext* ctx, ITfContextView* view, const RECT& rc);
    RECT caret_rc_ = {};
    HWND caret_root_ = nullptr;
    ULONGLONG last_key_tick_ = 0;
    HWND last_key_root_ = nullptr;
    bool carry_pending_ = false;
    HWND carry_root_ = nullptr;
    UINT_PTR focus_timer_ = 0;
    bool focus_gone_ = false;   // 待っても入力欄に戻らなかった
    size_t caret_text_len_ = 0;   // 覚えたときのキャレットの左の文の長さ
    ULONGLONG caret_at_ = 0;      // 覚えた時刻 (GetTickCount64)
    RECT last_rc_ = {};
    HWND last_rc_root_ = nullptr;   // 最初にキーを打ったときに Composer と Core を作る
    u16 left_ctx_;
    bool secure_ = false;   // いまの入力欄がパスワードの欄
    CandWindow cand_;
    KeyStrip strip_;   // 打った綴りの帯
    Microsoft::WRL::ComPtr<ITfContext> post_ctx_;   // 文の流れの続きを出した入力欄 (クリックで入れるとき)
    Microsoft::WRL::ComPtr<ITfContext> notice_ctx_;   // 新語追加の確認を出した入力欄 (クリックで覚えるとき)
    Microsoft::WRL::ComPtr<ITfContext> focus_ctx_;   // いまフォーカスのある入力欄 (OnSetFocus)
    // 声の入力 (ショートカットから): 声の窓からの結果を受け取り、IME の中で変換中の状態を作る
    struct VoiceConv {
        bool active = false;
        uint32_t request_id = 0;
        struct Seg { u16 text; std::vector<u16> cands; int sel = 0; };
        std::vector<Seg> segs;
        int focused = 0;
    };
    VoiceConv voice_;
    HWND voice_inbox_ = nullptr;
    bool voice_ending_ = false;
    Microsoft::WRL::ComPtr<ITfContext> voice_target_ctx_;
    HWND voice_target_root_ = nullptr;
    bool create_voice_inbox();
    void destroy_voice_inbox();
    static LRESULT CALLBACK voice_inbox_proc(HWND h, UINT m, WPARAM w, LPARAM l);
    void on_voice_result(const voice_inline::Result& r);
    bool voice_apply(TfEditCookie ec, ITfContext* ctx);
    void voice_update_candidates(TfEditCookie ec, ITfContext* ctx);
    int voice_key_command(WPARAM vk, LPARAM lp);
    void voice_handle_key(ITfContext* ctx, WPARAM vk, LPARAM lp);
    void voice_commit(ITfContext* ctx);
    void voice_cancel(ITfContext* ctx);
    void voice_select_candidate(int index);
    void voice_finish_edit(ITfContext* ctx, bool commit);
    void voice_send_feedback(uint32_t request_id, voice_inline::FeedbackKind kind, const std::vector<uint32_t>& chosen, const u16& text);
    void voice_fallback_send(const u16& text);
    void voice_drop_state(bool send_cancel);
    LangBarButton* langbar_ = nullptr;
};

}  // namespace win
}  // namespace shunti
