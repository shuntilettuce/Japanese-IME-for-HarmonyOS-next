// 声の入力 (2026-12-09) の JNI。com.shunti.japaneseime.VoiceEngine から呼ぶ。中身は Windows の声の窓と同じ
// desktop/windows/voice_heard_core.h (ES4 の聞き取り + XS4L の変換 + 文節ツリー)。
// 部品: voice_e3.bin (ES4 int8)・voice_xs3l0.bin (XS4L BD)・voice_variants.tsv は APK の無圧縮の資産をそのまま使う。
// 音素の辞書は配らず、初回に普通の辞書 (kkc_lex.bin) から作ってアプリのキャッシュに控え、次からは mmap で読む
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <fcntl.h>
#include <jni.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "engine.h"
#include "voice_heard_core.h"

namespace {
struct Voice {
    AAsset *lex = nullptr, *model = nullptr, *e3 = nullptr;
    void* ph = nullptr;   // 音素の辞書 (控えを mmap)
    size_t ph_n = 0;
    voice::HeardRecognizer rec;
    voice::Tree tree;   // 最後の認識の文節ツリー (nativeTree で渡す)
    ~Voice() {
        rec.close();
        if (ph) munmap(ph, ph_n);
        for (AAsset* a : {lex, model, e3}) if (a) AAsset_close(a);
    }
};
std::mutex g_mu;
std::unique_ptr<Voice> g_voice;

std::string jstr(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string o(c ? c : "");
    if (c) env->ReleaseStringUTFChars(s, c);
    return o;
}
bool read_file(const std::string& p, std::string& o) {
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    char b[4096];
    size_t n;
    o.clear();
    while ((n = fread(b, 1, sizeof b, f)) > 0) o.append(b, n);
    fclose(f);
    return true;
}
bool write_file(const std::string& p, const void* d, size_t n) {
    const std::string tmp = p + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = fwrite(d, 1, n, f) == n;
    fclose(f);
    return ok && rename(tmp.c_str(), p.c_str()) == 0;
}
void* map_file(const std::string& p, size_t& n) {
    const int fd = open(p.c_str(), O_RDONLY);
    if (fd < 0) return nullptr;
    struct stat st {};
    void* m = nullptr;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        n = size_t(st.st_size);
        m = mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m == MAP_FAILED) m = nullptr;
    }
    close(fd);
    return m;
}
}  // namespace

// cache = アプリのキャッシュのフォルダ (音素の辞書の控え)、hear = 聞き間違いの表のファイル (資産から写したもの)。
// 返り値: 0 = 開けた、1 = 開けた (音素の辞書を作った)、負 = 失敗
extern "C" JNIEXPORT jint JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeOpen(JNIEnv* env, jclass, jobject am_obj, jstring jcache, jstring jhear) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_voice) return 0;
    AAssetManager* am = AAssetManager_fromJava(env, am_obj);
    const std::string cache = jstr(env, jcache), hear = jstr(env, jhear);
    auto v = std::make_unique<Voice>();
    v->lex = AAssetManager_open(am, "kkc_lex.bin", AASSET_MODE_BUFFER);
    v->model = AAssetManager_open(am, "voice_xs3l0.bin", AASSET_MODE_BUFFER);
    v->e3 = AAssetManager_open(am, "voice_e3.bin", AASSET_MODE_BUFFER);
    if (!v->lex || !v->model || !v->e3) return -1;
    const uint8_t* lex = static_cast<const uint8_t*>(AAsset_getBuffer(v->lex));
    const size_t ls = size_t(AAsset_getLength(v->lex));
    if (!lex) return -2;
    // 控えの印: 元の辞書の大きさとハッシュ (Windows の声の窓と同じ)
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < ls; i++) h = (h ^ lex[i]) * 1099511628211ull;
    const std::string tag = std::to_string(ls) + " " + std::to_string(h);
    const std::string bin = cache + "/voice_lex_ph.bin", src = cache + "/voice_lex_ph.src";
    std::string old;
    int made = 0;
    if (!(read_file(src, old) && old == tag && (v->ph = map_file(bin, v->ph_n)))) {
        size_t n = 0;
        uint8_t* b = kkc_make_lex_ph(lex, ls, &n);
        if (!b) return -3;
        const bool ok = write_file(bin, b, n);
        kkc_free_buf(b);
        if (!ok || !write_file(src, tag.data(), tag.size()) || !(v->ph = map_file(bin, v->ph_n))) return -4;
        made = 1;
    }
    std::u16string var;
    if (AAsset* a = AAssetManager_open(am, "voice_variants.tsv", AASSET_MODE_BUFFER)) {   // UTF-8 -> UTF-16
        const unsigned char* p = static_cast<const unsigned char*>(AAsset_getBuffer(a));
        const size_t n = size_t(AAsset_getLength(a));
        for (size_t i = 0; p && i < n;) {
            uint32_t c = p[i];
            int k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
            if (k == 2) c &= 31; else if (k == 3) c &= 15; else if (k == 4) c &= 7;
            for (int j = 1; j < k && i + j < n; j++) c = (c << 6) | (p[i + j] & 63);
            i += size_t(k);
            if (c >= 0x10000) { c -= 0x10000; var.push_back(char16_t(0xD800 + (c >> 10))); var.push_back(char16_t(0xDC00 + (c & 1023))); }
            else var.push_back(char16_t(c));
        }
        AAsset_close(a);
    }
    if (!v->rec.open(static_cast<const uint8_t*>(v->ph), v->ph_n, static_cast<const uint8_t*>(AAsset_getBuffer(v->model)), size_t(AAsset_getLength(v->model)),
                     static_cast<const uint8_t*>(AAsset_getBuffer(v->e3)), size_t(AAsset_getLength(v->e3)), hear.c_str(), var))
        return -5;
    g_voice = std::move(v);
    return made;
}

extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeClose(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_voice.reset();
}

// pcm = 16 kHz・モノラル・-1〜1。返り値 = [音響の ms, 変換の ms, 候補…]
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeRecognize(JNIEnv* env, jclass, jfloatArray jpcm) {
    std::vector<std::u16string> out;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_voice) {
            const jsize n = env->GetArrayLength(jpcm);
            std::vector<float> pcm(static_cast<size_t>(n));
            env->GetFloatArrayRegion(jpcm, 0, n, pcm.data());
            voice::HeardResult r = g_voice->rec.recognize(pcm.data(), int(n));
            g_voice->tree = std::move(r.tree);
            auto num = [](double v) { std::string s = std::to_string(int(v)); return std::u16string(s.begin(), s.end()); };
            out.push_back(num(r.ac_ms));
            out.push_back(num(r.conv_ms));
            for (const auto& c : r.cands) out.push_back(c);
        }
    }
    jobjectArray a = env->NewObjectArray(jsize(out.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < out.size(); i++) {
        jstring s = env->NewString(reinterpret_cast<const jchar*>(out[i].data()), jsize(out[i].size()));
        env->SetObjectArrayElement(a, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return a;
}

// 最後の認識の文節ツリー。[n, 区間ごとに "始め	終わり	後ろまでの最良のコスト	そのエッジの表記	候補1	候補2…"]。
// コストの無い区間は "-"。区切りの選び方 (best_from・ends_from) は Kotlin の VoiceTree が Windows と同じ形でする
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeTree(JNIEnv* env, jclass) {
    std::vector<std::u16string> out;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_voice && g_voice->tree.n > 0) {
            const voice::Tree& t = g_voice->tree;
            auto a16 = [](const std::string& s) { return std::u16string(s.begin(), s.end()); };
            out.push_back(a16(std::to_string(t.n)));
            std::map<std::pair<int, int>, int> keys;
            for (auto& kv : t.span) keys[kv.first] = 1;
            for (auto& kv : t.span_suf) keys[kv.first] = 1;
            for (auto& kv : keys) {
                const auto k = kv.first;
                std::u16string line = a16(std::to_string(k.first) + "	" + std::to_string(k.second) + "	");
                auto su = t.span_suf.find(k);
                if (su == t.span_suf.end()) line += u"-";
                else { char b[32]; snprintf(b, sizeof b, "%.6g", su->second); line += a16(b); }
                line += u"	";
                line += t.text_of(k);
                auto sp = t.span.find(k);
                // 候補 = 表記  操作 1  操作 2 (12/09 声の学習。操作はその候補を作った聞き間違いの型、無ければ -1)
                if (sp != t.span.end())
                    for (auto& c : sp->second) {
                        line += u"	"; line += c.text;
                        line += u""; line += a16(std::to_string(c.op1));
                        line += u""; line += a16(std::to_string(c.op2));
                    }
                out.push_back(line);
            }
        }
    }
    jobjectArray a = env->NewObjectArray(jsize(out.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < out.size(); i++) {
        jstring s = env->NewString(reinterpret_cast<const jchar*>(out[i].data()), jsize(out[i].size()));
        env->SetObjectArrayElement(a, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return a;
}

// 12/09 声の学習: 聞き間違いの操作の名前 ("CS	b	m")、無ければ空
extern "C" JNIEXPORT jstring JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeOpName(JNIEnv* env, jclass, jint i) {
    return env->NewStringUTF(voice::HeardRecognizer::op_name(int(i)).c_str());
}
// 使う人ごとの操作のコスト (行 = 種類 TAB 正解 TAB 聞いた TAB 足すコスト)。空で消す
extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_VoiceEngine_nativeOpBias(JNIEnv* env, jclass, jstring tsv) {
    std::lock_guard<std::mutex> lk(g_mu);
    voice::HeardRecognizer::set_op_bias(jstr(env, tsv));
}
