// Linux 版 (Fcitx5 の入力メソッドのアドオン)。変換の動きはすべて共通部分 (desktop/core の Composer) で、
// ここは Fcitx5 との受け渡し (キー → Composer、入力中の文字・候補の窓・確定する文 → Fcitx5) だけ。Windows 版の text_service と同じ役目。
#pragma once
#include <fcitx-config/configuration.h>
#include <fcitx-config/option.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontextproperty.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/instance.h>
#include <fcitx/addoninstance.h>
#include <fcitx-config/option.h>

#include <cstdint>
#include <set>
#include <string>
#include <fcitx-utils/event.h>
#include <memory>

#include "../../core/composer.h"
#include "../../core/converter.h"
#include "../../core/layout.h"
#include "../../core/layout_import.h"
#include "../../core/settings.h"
#include "../../core/store.h"

namespace shunti {
namespace fx {

// キー配列 (desktop/layouts/*.tsv と同じ名前。none = ふつうのローマ字)。Windows 版の設定「キー配列」と同じ
enum class LayoutChoice { None, L_act, L_asuka123, L_azik, L_dvorak, L_dvorakjp, L_gact10, L_geta, L_hachimitsu, L_hana, L_jis_kana, L_jis_kana_ext, L_kaede_asuka, L_kana_kai, L_kawasemi, L_naginata, L_nara, L_nicola, L_nicola_f, L_nicola_handaku, L_nicola_naka, L_onishi, L_orz, L_qwerty_chord, L_shin_50on, L_shin_geta, L_shin_hachimitsu, L_shin_jis, L_sky, L_tomisuke, L_tron, L_tsuki_u9, L_tuinazik, L_yodaka };
FCITX_CONFIG_ENUM_NAME(LayoutChoice, "none", "act", "asuka123", "azik", "dvorak", "dvorakjp", "gact10", "geta", "hachimitsu", "hana", "jis_kana", "jis_kana_ext", "kaede_asuka", "kana_kai", "kawasemi", "naginata", "nara", "nicola", "nicola_f", "nicola_handaku", "nicola_naka", "onishi", "orz", "qwerty_chord", "shin_50on", "shin_geta", "shin_hachimitsu", "shin_jis", "sky", "tomisuke", "tron", "tsuki_u9", "tuinazik", "yodaka");

// 選ぶ項目は、設定の画面にそのまま出る名前で持つ (数字で選ばせない。2026-12-26)
enum class PunctStyle { A, B, C, D };
FCITX_CONFIG_ENUM_NAME(PunctStyle, "、。", "，．", "、．", "，。");
enum class NumpadMode { Half, Follow, Full, Direct };
FCITX_CONFIG_ENUM_NAME(NumpadMode, "半角", "数字の設定に合わせる", "全角", "直接入力");
enum class ModelSize { Light, Standard };
FCITX_CONFIG_ENUM_NAME(ModelSize, "軽量", "標準");

// 設定 (Fcitx5 の設定の画面から変える。~/.config/fcitx5/conf/shunti.conf)。Windows 版の設定画面と同じ項目
FCITX_CONFIGURATION(
    ShuntiConfig,
    fcitx::Option<bool> live{this, "Live", "打っている間も候補を出す", true};
    fcitx::Option<bool> liveDisplay{this, "LiveDisplay", "ライブ変換", false};
    fcitx::Option<bool> typedStrip{this, "TypedStrip", "ライブ変換のとき、打った読みを候補の窓に出す", false};
    fcitx::Option<bool> liveCommit{this, "LiveCommit", "長い文は前の方の変換を固定して軽くする", true};
    fcitx::Option<bool> spaceFullwidth{this, "SpaceFullwidth", "スペースを全角にする (Shift を押すと半角)", true};
    fcitx::Option<bool> digitsFullwidth{this, "DigitsFullwidth", "数字を全角にする", false};
    fcitx::Option<PunctStyle> punct{this, "PunctStyle", "句読点", PunctStyle::A};
    fcitx::Option<bool> punctCommit{this, "PunctCommit", "句読点を打ったら確定する", false};
    fcitx::Option<LayoutChoice> layout{this, "Layout", "キー配列 (none はローマ字)", LayoutChoice::None};
    fcitx::Option<bool> spaceLiteral{this, "SpaceLiteral", "スペースで空白を入れる (変換は変換キーか Shift+スペース)", false};
    fcitx::Option<bool> capsAlpha{this, "CapsAlpha", "大文字の後は英字のまま入れる", false};
    fcitx::Option<NumpadMode> numpad{this, "NumpadMode", "テンキー", NumpadMode::Half};
    fcitx::Option<int, fcitx::IntConstrain> pageSize{this, "PageSize", "1 ページに出す候補の数", 9, fcitx::IntConstrain(5, 9)};
    fcitx::Option<bool> rephrase{this, "Rephrase", "言い換えの候補を出す", true};
    fcitx::Option<bool> proofread{this, "Proofread", "校正の候補を出す (二重敬語・慣用句の誤りなど)", true};
    fcitx::Option<bool> privateMode{this, "PrivateMode", "プライベートモード (学習しない)", false};
    fcitx::ExternalOption openUserDict{this, "OpenUserDict", "ユーザー辞書を編集する", "shunti-ime-dict"};
    fcitx::ExternalOption openExtraDicts{this, "OpenExtraDicts", "追加の辞書のフォルダを開く", "shunti-ime-open extra"};
    fcitx::Option<bool> learnUnknownWords{this, "LearnUnknownWords", "未知語を覚える", true};
    fcitx::Option<bool> inferReadings{this, "InferReadings", "読みを推し量って覚える", true};
    fcitx::Option<bool> aiLearn{this, "AiLearn", "AI学習を使う", false};
    fcitx::Option<ModelSize> model{this, "ModelSize", "変換モデル (軽量はメモリの少ない PC 向け)", ModelSize::Standard};
    fcitx::Option<bool> clipHistory{this, "ClipHistory", "クリップボードの履歴を残す", true};
    fcitx::KeyListOption clipKey{this, "ClipHistoryKey", "クリップボードの履歴を開くキー",
                                 {fcitx::Key("Control+Alt+V")}, fcitx::KeyListConstrain()};);

// クリップボードの履歴の 1 つ (Linux は文だけ。Fcitx5 のクリップボードの機能から受け取る)
struct ClipItem {
    std::string text;
    int64_t time = 0;   // UNIX 時刻 (秒)
    bool pinned = false;
};

// 変換エンジン・学習・ユーザー辞書 (Fcitx5 のプロセスに 1 つ)
struct Core {
    Converter conv;
    Learning learning;
    UserDict dict;
    SentenceFlow flow;   // 文の流れの予測 (flow.tsv)
    StyleLog style;      // 書き方の記録 (style.json)
    Synonyms synonyms;   // 言い換えの表 (kkc_synonyms.tsv)
    Proofreader proof;   // 校正の表 (kkc_proof.tsv)
    Homophones homophones;   // 取り違えやすい同じ読みの語の表 (kkc_homophones.tsv)
    Core();
    // 変換モデルを設定の値 (light・standard・high) のものにする。今と同じなら何もしない。
    // ファイルが無ければ standard (kkc_model.bin)。前のモデルはメモリから外す
    void use_model(const std::string& name);

private:
    std::filesystem::path dir_;
    const void* lex_ = nullptr;
    size_t lex_size_ = 0;
    const void* model_ = nullptr;
    size_t model_size_ = 0;
    std::string model_file_;
};

class ShuntiEngine;

// 入力欄ごとの状態 (Composer を 1 つずつ持つ)
class ShuntiState : public fcitx::InputContextProperty {
public:
    ShuntiState(ShuntiEngine* engine, fcitx::InputContext* ic);
    void keyEvent(fcitx::KeyEvent& event);
    bool reconvert();   // 選んだ文字の再変換 (変換キー)
    void apply();                   // 確定する文・入力中の文字・候補の窓を Fcitx5 へ
    void finish();                  // 入力中のものを見えているまま確定する (入力欄を離れたとき・切り替えたとき)
    void cancel();                  // 入力中のものを捨てる (アプリが入力欄を作り直したとき)
    void selectCandidate(int index);
    void noticeAction(bool add);   // 新語追加の確認: 追加 (true) / キャンセル (false)
    void focusIn();

    // クリップボードの履歴 (設定のキーで候補の窓に出す。数字・Enter で入れ、Delete で消し、Esc で閉じる)
    bool clipKey(fcitx::KeyEvent& event);   // 受け持ったら true
    void applyClip();
    void selectClip(int index);

private:
    ShuntiEngine* engine_;
    fcitx::InputContext* ic_;
    Composer composer_;
    bool clip_open_ = false;
    int clip_sel_ = 0;
    // キー配列 (Windows 版の layout_ と同じ。ローマ字に綴りを足す配列は Composer の表に、キーを読み替える配列はここで判定)
    Layout layout_;
    std::string layout_name_ = "none";
    std::set<std::string> layout_down_;          // 配列が受け持って押したままのキー (離したときも食べる)
    std::unique_ptr<fcitx::EventSourceTime> layout_timer_;   // 同時押しの待ちの時間切れ
    void useLayout(const std::string& name);
    bool layoutKey(fcitx::KeyEvent& event);       // 配列が受け持ったら true
    void layoutApply(const std::vector<Layout::Out>& outs);
    void layoutArm();
};

class ShuntiEngine : public fcitx::InputMethodEngineV2 {
public:
    explicit ShuntiEngine(fcitx::Instance* instance);
    void keyEvent(const fcitx::InputMethodEntry& entry, fcitx::KeyEvent& event) override;
    void activate(const fcitx::InputMethodEntry& entry, fcitx::InputContextEvent& event) override;
    void deactivate(const fcitx::InputMethodEntry& entry, fcitx::InputContextEvent& event) override;
    void reset(const fcitx::InputMethodEntry& entry, fcitx::InputContextEvent& event) override;

    const fcitx::Configuration* getConfig() const override { return &config_; }
    void setConfig(const fcitx::RawConfig& raw) override;
    void reloadConfig() override;

    ShuntiState* state(fcitx::InputContext* ic) { return ic->propertyFor(&factory_); }
    Core& core();
    void applyConfig(Composer& c) const;
    void useModel();   // 設定の変換モデルにする (同じなら何もしない)
    std::string layoutName() const;   // 設定のキー配列の名前 (none = ふつうのローマ字)
    bool typedStrip() const { return *config_.typedStrip && *config_.liveDisplay; }   // 読みの帯を出すか
    fcitx::Instance* instance() const { return instance_; }

    // クリップボードの履歴 (clips.json。Windows 版の shunti_clip と同じ上限: 30 日・50 件、固定したものは残す)
    void recordClip(fcitx::InputContext* ic);   // 今のクリップボードの文が新しければ一番上に足す
    std::vector<ClipItem>& clips() { return clips_; }
    void useClip(size_t i);                     // 一番上へ動かす
    void removeClip(size_t i);
    void pinClip(size_t i);
    bool clipEnabled() const { return *config_.clipHistory; }
    const fcitx::KeyList& clipKeys() const { return *config_.clipKey; }

private:
    fcitx::Instance* instance_;
    ShuntiConfig config_;
    std::unique_ptr<Core> core_;
    fcitx::FactoryFor<ShuntiState> factory_;
    FCITX_ADDON_DEPENDENCY_LOADER(clipboard, instance_->addonManager());   // Fcitx5 のクリップボードの機能 (無ければ履歴を残さない)
    std::vector<ClipItem> clips_;
    std::string last_clip_;   // 前に見たクリップボードの文 (同じなら足さない)
    bool clips_loaded_ = false;
    void loadClips();
    void saveClips();
    void trimClips();
};

class ShuntiEngineFactory : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance* create(fcitx::AddonManager* manager) override { return new ShuntiEngine(manager->instance()); }
};

}  // namespace fx
}  // namespace shunti
