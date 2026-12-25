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

#include <cstdint>
#include <set>
#include <string>
#include <fcitx-utils/event.h>
#include <memory>

#include "../../core/composer.h"
#include "../../core/converter.h"
#include "../../core/layout.h"
#include "../../core/settings.h"
#include "../../core/store.h"

namespace shunti {
namespace fx {

// キー配列 (desktop/layouts/*.tsv と同じ名前。none = ふつうのローマ字)。Windows 版の設定「キー配列」と同じ
enum class LayoutChoice { None, L_act, L_asuka123, L_azik, L_dvorak, L_dvorakjp, L_gact10, L_geta, L_hachimitsu, L_hana, L_jis_kana, L_jis_kana_ext, L_kaede_asuka, L_kana_kai, L_kawasemi, L_naginata, L_nara, L_nicola, L_nicola_f, L_nicola_handaku, L_nicola_naka, L_onishi, L_orz, L_qwerty_chord, L_shin_50on, L_shin_geta, L_shin_hachimitsu, L_shin_jis, L_sky, L_tomisuke, L_tron, L_tsuki_u9, L_tuinazik, L_yodaka };
FCITX_CONFIG_ENUM_NAME(LayoutChoice, "none", "act", "asuka123", "azik", "dvorak", "dvorakjp", "gact10", "geta", "hachimitsu", "hana", "jis_kana", "jis_kana_ext", "kaede_asuka", "kana_kai", "kawasemi", "naginata", "nara", "nicola", "nicola_f", "nicola_handaku", "nicola_naka", "onishi", "orz", "qwerty_chord", "shin_50on", "shin_geta", "shin_hachimitsu", "shin_jis", "sky", "tomisuke", "tron", "tsuki_u9", "tuinazik", "yodaka");

// 設定 (Fcitx5 の設定の画面から変える。~/.config/fcitx5/conf/shunti.conf)。Windows 版の設定画面と同じ項目
FCITX_CONFIGURATION(
    ShuntiConfig,
    fcitx::Option<bool> live{this, "Live", "打っている間も候補を出す", true};
    fcitx::Option<bool> liveDisplay{this, "LiveDisplay", "入力中の文字も変換して表示する (ライブ変換)", false};
    fcitx::Option<bool> liveCommit{this, "LiveCommit", "長い入力の前の方を固定して変換を軽く保つ (確定はしない)", true};
    fcitx::Option<bool> spaceFullwidth{this, "SpaceFullwidth", "空白を全角にする (Shift を押すと逆)", true};
    fcitx::Option<bool> digitsFullwidth{this, "DigitsFullwidth", "数字を全角にする", false};
    fcitx::Option<int, fcitx::IntConstrain> punct{this, "Punct", "句読点 (0 = 、。 1 = ，． 2 = 、． 3 = ，。)", 0,
                                                  fcitx::IntConstrain(0, 3)};
    fcitx::Option<bool> punctCommit{this, "PunctCommit", "句読点 (、。！？) を打ったら確定する", false};
    fcitx::Option<LayoutChoice> layout{this, "Layout", "キー配列 (none = ふつうのローマ字)", LayoutChoice::None};
    fcitx::Option<bool> spaceLiteral{this, "SpaceLiteral", "スペースで変換せず空白を入れる (変換は変換キーか Shift + スペース)", false};
    fcitx::Option<bool> capsAlpha{this, "CapsAlpha", "大文字の後は英字のまま入れる", false};
    fcitx::Option<int, fcitx::IntConstrain> numpad{this, "Numpad",
                                                   "テンキー (0 = 半角、1 = 数字の設定に合わせる、2 = 全角、3 = 直接入力)", 0,
                                                   fcitx::IntConstrain(0, 3)};
    fcitx::Option<int, fcitx::IntConstrain> pageSize{this, "PageSize", "1 ページの候補の数", 9, fcitx::IntConstrain(5, 9)};
    fcitx::Option<bool> rephrase{this, "Rephrase", "言い換えの候補を出す", true};
    fcitx::Option<bool> proofread{this, "Proofread", "校正の候補を出す (二重敬語・慣用句の誤りなど)", true};
    fcitx::Option<bool> privateMode{this, "PrivateMode", "学習を残さない (プライベートモード)", false};
    fcitx::ExternalOption openUserDict{this, "OpenUserDict", "ユーザー辞書 (userdict.json) を開く", "shunti-ime-open userdict"};
    fcitx::ExternalOption openExtraDicts{this, "OpenExtraDicts", "追加の辞書のフォルダ (userdict.d) を開く", "shunti-ime-open extra"};
    fcitx::Option<bool> learnUnknownWords{this, "LearnUnknownWords", "未知語を覚える", true};
    fcitx::Option<bool> inferReadings{this, "InferReadings", "読みを推し量って覚える", true};
    fcitx::Option<bool> aiLearn{this, "AiLearn", "AI学習を使う (確定した文から、この PC の中で変換を育てる)", false};
    fcitx::Option<int, fcitx::IntConstrain> model{this, "Model",
                                                  "変換モデル (0 = 軽量 XS5: メモリの少ない PC 向け、1 = 標準 S8: より高精度)", 1,
                                                  fcitx::IntConstrain(0, 2)};);

// 変換エンジン・学習・ユーザー辞書 (Fcitx5 のプロセスに 1 つ)
struct Core {
    Converter conv;
    Learning learning;
    UserDict dict;
    SentenceFlow flow;   // 文の流れの予測 (flow.tsv)
    StyleLog style;      // 書き方の記録 (style.json)
    Synonyms synonyms;   // 言い換えの表 (kkc_synonyms.tsv)
    Proofreader proof;   // 校正の表 (kkc_proof.tsv)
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
    void apply();                   // 確定する文・入力中の文字・候補の窓を Fcitx5 へ
    void finish();                  // 入力中のものを見えているまま確定する (入力欄を離れたとき・切り替えたとき)
    void cancel();                  // 入力中のものを捨てる (アプリが入力欄を作り直したとき)
    void selectCandidate(int index);
    void noticeAction(bool add);   // 新語追加の確認: 追加 (true) / キャンセル (false)
    void focusIn() { composer_.reset_history(); }

private:
    ShuntiEngine* engine_;
    fcitx::InputContext* ic_;
    Composer composer_;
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
    fcitx::Instance* instance() const { return instance_; }
    void checkUpdate();   // 新しい版があれば通知で知らせる (1 日 1 回まで、裏で)

private:
    fcitx::Instance* instance_;
    ShuntiConfig config_;
    std::unique_ptr<Core> core_;
    fcitx::FactoryFor<ShuntiState> factory_;
};

class ShuntiEngineFactory : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance* create(fcitx::AddonManager* manager) override { return new ShuntiEngine(manager->instance()); }
};

}  // namespace fx
}  // namespace shunti
