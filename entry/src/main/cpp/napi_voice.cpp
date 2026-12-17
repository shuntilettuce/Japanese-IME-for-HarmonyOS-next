// 声の入力 (2026-12-09) の NAPI 窓口。Android 版 voice_jni.cpp と同じ中身を libkkc.so に入れる。
// desktop/windows/voice_heard_core.h (ES4 の聞き取り + XS4L の変換 + 文節ツリー) を使う。
// 部品: voice_e3.bin (ES4 int8)・voice_xs3l0.bin (XS4L BD)・voice_variants.tsv・voice_hear_ops.tsv は rawfile のもの。
// 音素の辞書は配らず、初回に普通の辞書 (kkc_lex.bin) から作ってキャッシュ (cacheDir) に控え、次からは mmap で読む
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "napi/native_api.h"
#include "rawfile/raw_file.h"
#include "rawfile/raw_file_manager.h"

#include "engine.h"
#include "voice_heard_core.h"

namespace {

struct Mapped {
    const void* p = nullptr;   // ファイルの先頭
    size_t n = 0;
    void* base = nullptr;      // mmap した範囲 (ページの境目から)
    size_t len = 0;
};

// rawfile の name を、HAP のファイルの中の位置のまま mmap する (napi_kkc.cpp と同じ)
bool map_raw(NativeResourceManager* mgr, const char* name, Mapped& m) {
    RawFile* rf = OH_ResourceManager_OpenRawFile(mgr, name);
    if (!rf) return false;
    RawFileDescriptor d;
    bool ok = OH_ResourceManager_GetRawFileDescriptorData(rf, &d);
    OH_ResourceManager_CloseRawFile(rf);
    if (!ok) return false;
    if (d.fd >= 0 && d.length > 0 && d.start % 4 == 0) {
        const long page = sysconf(_SC_PAGESIZE);
        const long off = d.start - d.start % page;
        const size_t len = size_t(d.length + (d.start - off));
        void* p = mmap(nullptr, len, PROT_READ, MAP_PRIVATE, d.fd, off);
        if (p != MAP_FAILED) {
            m.base = p;
            m.len = len;
            m.p = static_cast<const char*>(p) + (d.start - off);
            m.n = size_t(d.length);
        }
    }
    OH_ResourceManager_ReleaseRawFileDescriptorData(&d);   // fd を閉じても mmap は残る
    return m.p != nullptr;
}

std::string str_arg(napi_env env, napi_value v) {
    size_t n = 0;
    napi_get_value_string_utf8(env, v, nullptr, 0, &n);
    std::string s(n, '\0');
    napi_get_value_string_utf8(env, v, s.data(), n + 1, &n);
    return s;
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

struct Voice {
    Mapped lex, model, e3;
    void* ph = nullptr;   // 音素の辞書 (控えを mmap)
    size_t ph_n = 0;
    voice::HeardRecognizer rec;
    voice::Tree tree;   // 最後の認識の文節ツリー (voiceTree で渡す)
    ~Voice() {
        rec.close();
        if (ph) munmap(ph, ph_n);
        auto unmap = [](Mapped& m) { if (m.base) munmap(m.base, m.len); };
        unmap(lex);
        unmap(model);
        unmap(e3);
    }
};

std::mutex g_mu;
std::unique_ptr<Voice> g_voice;

struct OpenJob {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    NativeResourceManager* mgr = nullptr;
    std::string cache, hear;
    int32_t result = -1;
};

// 開く (裏のスレッドで)。resMgr = 資源、cache = キャッシュのフォルダ (音素の辞書の控え)、
// hear = 聞き間違いの表のファイル (rawfile から写したもの)。
// 返り値: 0 = 開けた、1 = 開けた (音素の辞書を作った)、負 = 失敗
napi_value VoiceOpenAsync(napi_env env, napi_callback_info info) {
    size_t argc = 3;
    napi_value argv[3];
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    auto* job = new OpenJob();
    if (argc >= 3) {
        job->mgr = OH_ResourceManager_InitNativeResourceManager(env, argv[0]);
        job->cache = str_arg(env, argv[1]);
        job->hear = str_arg(env, argv[2]);
    }
    napi_value promise, name;
    napi_create_promise(env, &job->deferred, &promise);
    napi_create_string_utf8(env, "kkcVoiceOpen", NAPI_AUTO_LENGTH, &name);
    napi_create_async_work(
        env, nullptr, name,
        [](napi_env, void* data) {
            auto* j = static_cast<OpenJob*>(data);
            if (!j->mgr) return;
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_voice) { j->result = 0; return; }
            auto v = std::make_unique<Voice>();
            if (!map_raw(j->mgr, "kkc_lex.bin", v->lex) || !map_raw(j->mgr, "voice_xs3l0.bin", v->model) ||
                !map_raw(j->mgr, "voice_e3.bin", v->e3)) {
                j->result = -1;
                return;
            }
            const uint8_t* lex = static_cast<const uint8_t*>(v->lex.p);
            const size_t ls = v->lex.n;
            if (!lex) { j->result = -2; return; }
            // 控えの印: 元の辞書の大きさとハッシュ (Windows の声の窓・Android 版と同じ)
            uint64_t h = 1469598103934665603ull;
            for (size_t i = 0; i < ls; i++) h = (h ^ lex[i]) * 1099511628211ull;
            const std::string tag = std::to_string(ls) + " " + std::to_string(h);
            const std::string bin = j->cache + "/voice_lex_ph.bin", src = j->cache + "/voice_lex_ph.src";
            std::string old;
            int made = 0;
            if (!(read_file(src, old) && old == tag && (v->ph = map_file(bin, v->ph_n)))) {
                size_t n = 0;
                uint8_t* b = kkc_make_lex_ph(lex, ls, &n);
                if (!b) { j->result = -3; return; }
                const bool ok = write_file(bin, b, n);
                kkc_free_buf(b);
                if (!ok || !write_file(src, tag.data(), tag.size()) || !(v->ph = map_file(bin, v->ph_n))) {
                    j->result = -4;
                    return;
                }
                made = 1;
            }
            std::u16string var;
            if (RawFile* rf = OH_ResourceManager_OpenRawFile(j->mgr, "voice_variants.tsv")) {   // UTF-8 -> UTF-16
                std::string buf(size_t(OH_ResourceManager_GetRawFileSize(rf)), '\0');
                const int got = OH_ResourceManager_ReadRawFile(rf, buf.data(), buf.size());
                OH_ResourceManager_CloseRawFile(rf);
                const unsigned char* p = reinterpret_cast<const unsigned char*>(buf.data());
                const size_t n = got > 0 ? size_t(got) : 0;
                for (size_t i = 0; p && i < n;) {
                    uint32_t c = p[i];
                    int k = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
                    if (k == 2) c &= 31; else if (k == 3) c &= 15; else if (k == 4) c &= 7;
                    for (int m = 1; m < k && i + m < n; m++) c = (c << 6) | (p[i + m] & 63);
                    i += size_t(k);
                    if (c >= 0x10000) { c -= 0x10000; var.push_back(char16_t(0xD800 + (c >> 10))); var.push_back(char16_t(0xDC00 + (c & 1023))); }
                    else var.push_back(char16_t(c));
                }
            }
            if (!v->rec.open(static_cast<const uint8_t*>(v->ph), v->ph_n, static_cast<const uint8_t*>(v->model.p), v->model.n,
                             static_cast<const uint8_t*>(v->e3.p), v->e3.n, j->hear.c_str(), var)) {
                j->result = -5;
                return;
            }
            g_voice = std::move(v);
            j->result = made;
        },
        [](napi_env env, napi_status, void* data) {
            auto* j = static_cast<OpenJob*>(data);
            if (j->mgr) OH_ResourceManager_ReleaseNativeResourceManager(j->mgr);
            napi_value v;
            napi_create_int32(env, j->result, &v);
            napi_resolve_deferred(env, j->deferred, v);
            napi_delete_async_work(env, j->work);
            delete j;
        },
        job, &job->work);
    napi_queue_async_work(env, job->work);
    return promise;
}

napi_value VoiceClose(napi_env env, napi_callback_info) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_voice.reset();
    napi_value r;
    napi_get_boolean(env, true, &r);
    return r;
}

struct RecognizeJob {
    napi_async_work work = nullptr;
    napi_deferred deferred = nullptr;
    std::vector<float> pcm;
    std::vector<std::u16string> out;
};

// pcm = 16 kHz・モノラル・-1〜1 (Float32Array の ArrayBuffer)。返り値 = [音響の ms, 変換の ms, 候補…]
napi_value VoiceRecognizeAsync(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    auto* job = new RecognizeJob();
    if (argc >= 1) {
        void* data = nullptr;
        size_t len = 0;
        if (napi_get_arraybuffer_info(env, argv[0], &data, &len) == napi_ok && data) {
            const size_t n = len / sizeof(float);
            job->pcm.resize(n);
            if (n > 0) memcpy(job->pcm.data(), data, n * sizeof(float));
        }
    }
    napi_value promise, name;
    napi_create_promise(env, &job->deferred, &promise);
    napi_create_string_utf8(env, "kkcVoiceRecognize", NAPI_AUTO_LENGTH, &name);
    napi_create_async_work(
        env, nullptr, name,
        [](napi_env, void* data) {
            auto* j = static_cast<RecognizeJob*>(data);
            std::lock_guard<std::mutex> lk(g_mu);
            if (!g_voice || j->pcm.empty()) return;
            voice::HeardResult r = g_voice->rec.recognize(j->pcm.data(), int(j->pcm.size()));
            g_voice->tree = std::move(r.tree);
            auto num = [](double v) { std::string s = std::to_string(int(v)); return std::u16string(s.begin(), s.end()); };
            j->out.push_back(num(r.ac_ms));
            j->out.push_back(num(r.conv_ms));
            for (const auto& c : r.cands) j->out.push_back(c);
        },
        [](napi_env env, napi_status, void* data) {
            auto* j = static_cast<RecognizeJob*>(data);
            napi_value arr;
            napi_create_array(env, &arr);
            for (uint32_t i = 0; i < j->out.size(); i++) {
                napi_value s;
                napi_create_string_utf16(env, j->out[i].data(), j->out[i].size(), &s);
                napi_set_element(env, arr, i, s);
            }
            napi_resolve_deferred(env, j->deferred, arr);
            napi_delete_async_work(env, j->work);
            delete j;
        },
        job, &job->work);
    napi_queue_async_work(env, job->work);
    return promise;
}

// 最後の認識の文節ツリー。[n, 区間ごとに "始め\t終わり\t後ろまでの最良のコスト\tそのエッジの表記\t候補1\t候補2…"]。
// コストの無い区間は "-"。区切りの選び方 (bestFrom・endsFrom) は ArkTS の VoiceTree が Windows と同じ形でする
napi_value VoiceTreeNapi(napi_env env, napi_callback_info) {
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
                std::u16string line = a16(std::to_string(k.first) + "\t" + std::to_string(k.second) + "\t");
                auto su = t.span_suf.find(k);
                if (su == t.span_suf.end()) line += u"-";
                else { char b[32]; snprintf(b, sizeof b, "%.6g", su->second); line += a16(b); }
                line += u"\t";
                line += t.text_of(k);
                auto sp = t.span.find(k);
                // 候補 = 表記 \x01 操作 1 \x01 操作 2 (12/09 声の学習。操作はその候補を作った聞き間違いの型、無ければ -1)
                if (sp != t.span.end())
                    for (auto& c : sp->second) {
                        line += u"\t"; line += c.text;
                        line += u"\x01"; line += a16(std::to_string(c.op1));
                        line += u"\x01"; line += a16(std::to_string(c.op2));
                    }
                out.push_back(line);
            }
        }
    }
    napi_value arr;
    napi_create_array(env, &arr);
    for (uint32_t i = 0; i < out.size(); i++) {
        napi_value s;
        napi_create_string_utf16(env, out[i].data(), out[i].size(), &s);
        napi_set_element(env, arr, i, s);
    }
    return arr;
}

// 12/09 声の学習: 聞き間違いの操作の名前 ("CS\tb\tm")、無ければ空
napi_value VoiceOpName(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    int32_t i = -1;
    if (argc >= 1) napi_get_value_int32(env, argv[0], &i);
    const std::string s = voice::HeardRecognizer::op_name(int(i));
    napi_value r;
    napi_create_string_utf8(env, s.data(), s.size(), &r);
    return r;
}

// 使う人ごとの操作のコスト (行 = 種類 TAB 正解 TAB 聞いた TAB 足すコスト)。空で消す
napi_value VoiceOpBias(napi_env env, napi_callback_info info) {
    size_t argc = 1;
    napi_value argv[1];
    napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
    const std::string tsv = argc >= 1 ? str_arg(env, argv[0]) : std::string();
    std::lock_guard<std::mutex> lk(g_mu);
    voice::HeardRecognizer::set_op_bias(tsv);
    napi_value r;
    napi_get_undefined(env, &r);
    return r;
}

}  // namespace

// napi_kkc.cpp の Init から呼ぶ (同じ libkkc.so のモジュールに足す)
void voice_napi_register(napi_env env, napi_value exports) {
    napi_property_descriptor desc[] = {
        {"voiceOpenAsync", nullptr, VoiceOpenAsync, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"voiceRecognizeAsync", nullptr, VoiceRecognizeAsync, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"voiceTree", nullptr, VoiceTreeNapi, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"voiceOpName", nullptr, VoiceOpName, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"voiceOpBias", nullptr, VoiceOpBias, nullptr, nullptr, nullptr, napi_default, nullptr},
        {"voiceClose", nullptr, VoiceClose, nullptr, nullptr, nullptr, napi_default, nullptr},
    };
    napi_define_properties(env, exports, sizeof(desc) / sizeof(desc[0]), desc);
}
