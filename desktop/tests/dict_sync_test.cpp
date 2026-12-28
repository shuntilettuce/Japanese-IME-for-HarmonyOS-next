// 辞書の同期 (core/dict_sync.h) の試験。core_test とは別に建てる (build_dict_sync_test.bat)
//   dict_sync_test.exe [作業用のフォルダ]
#include "../core/dict_sync.h"

#include <chrono>
#include <cstdio>
#include <memory>
#include <random>

using namespace shunti;
using namespace shunti::dict_sync;

static int fails = 0;
static void check(bool ok, const std::string& name) {
    if (!ok) fails++;
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", name.c_str());
}
static std::string slurp(const fs::path& p) { std::string s; read_file(p, s); return s; }

// 端末 1 台分 (辞書・控え・その端末から見える同期ファイル)
struct Dev {
    fs::path dir, file;
    Options op;
    Dev(const fs::path& d, const fs::path& f) : dir(d), file(f) {
        fs::create_directories(dir);
        op.dict = dir / "userdict.json";
        op.state = dir / "dict_sync_state.json";
        op.backup = dir / "userdict_backup";
        op.file = file;
        op.create = true;
    }
    UserDict dict() const { UserDict d(op.dict); d.refresh(); return d; }
    void add(const u16& r, const u16& w, const char* pos = "noun", const char* pack = "") { UserDict d(op.dict); d.add(r, w, pos, "", pack); }
    void del(const u16& r, const u16& w) { UserDict d(op.dict); d.remove(r, w); }
    bool has(const u16& r, const u16& w) const { return find(r, w) != nullptr; }
    std::unique_ptr<UserDict::Entry> find(const u16& r, const u16& w) const {
        const UserDict d = dict();
        for (auto& e : d.entries()) if (e.reading == r && e.word == w) return std::make_unique<UserDict::Entry>(e);
        return nullptr;
    }
    size_t size() const { return dict().entries().size(); }
    Result sync() { return dict_sync::sync(op); }
};
static u16 num(int i) { u16 s; for (char c : std::to_string(i)) s += char16_t(u'0' + (c - '0')); return s; }
using Set = std::map<Key, std::string>;
static Set words(const Dev& d) { Set s; const UserDict u = d.dict(); for (auto& e : u.entries()) s[{to_utf8(e.reading), to_utf8(e.word)}] = e.pos + "/" + e.group + "/" + e.pack; return s; }

int main(int argc, char** argv) {
    const fs::path work = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "shunti_dict_sync_test";
    std::error_code ec;
    fs::remove_all(work, ec);
    int no = 0;
    auto fresh = [&] { const fs::path p = work / std::to_string(++no); fs::create_directories(p / "drive"); return p; };

    {   // 追加・変更・削除が伝わる
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        a.add(u"ぞりちゃん", u"ゾリちゃん", "person", "仲間");
        a.add(u"ねこ", u"猫\"丸\\,\t");
        b.add(u"いぬ", u"犬丸");
        Result r = a.sync();
        check(r.code == Code::Ok && r.sent == 2 && r.added == 0, "first device writes its words");
        r = b.sync();
        check(r.code == Code::Ok && r.added == 2 && r.sent == 1 && b.size() == 3, "second device merges both ways");
        r = a.sync();
        check(r.added == 1 && r.sent == 0 && words(a) == words(b), "both devices are the same");
        check(b.find(u"ぞりちゃん", u"ゾリちゃん")->pos == "person" && b.find(u"ぞりちゃん", u"ゾリちゃん")->pack == "仲間", "part of speech and pack travel");
        const std::string before = slurp(f);
        const auto t = fs::last_write_time(f), td = fs::last_write_time(a.op.dict);
        r = a.sync();
        check(r.code == Code::Ok && !r.sent && slurp(f) == before && fs::last_write_time(f) == t && fs::last_write_time(a.op.dict) == td, "nothing is written when nothing changed");
        b.del(u"ねこ", u"猫\"丸\\,\t");
        { UserDict d(b.op.dict); d.move_to_pack({{u"いぬ", u"犬丸"}}, "動物"); }
        b.sync();
        r = a.sync();
        check(r.removed == 1 && r.changed == 1 && a.size() == 2 && a.find(u"いぬ", u"犬丸")->pack == "動物", "delete and move to pack travel");
        check(fs::exists(a.op.backup) && !fs::is_empty(a.op.backup), "dictionary is kept before it is changed");
        b.sync(); a.sync(); b.sync();
        check(!a.has(u"ねこ", u"猫\"丸\\,\t") && !b.has(u"ねこ", u"猫\"丸\\,\t"), "deleted word does not come back");
        a.add(u"ねこ", u"猫\"丸\\,\t");
        a.sync(); b.sync();
        check(b.has(u"ねこ", u"猫\"丸\\,\t"), "registering again after delete works");
        // 片方が消し、もう片方が同時に品詞を直した: 残す
        a.del(u"いぬ", u"犬丸");
        { UserDict d(b.op.dict); d.move_to_pack({{u"いぬ", u"犬丸"}}, ""); }
        a.sync(); b.sync(); a.sync();
        check(a.has(u"いぬ", u"犬丸") && words(a) == words(b), "delete against edit at the same time keeps the word");
    }
    {   // 書き出した形と sum の決まり (ほかの版が同じ形で作れるように、値を固定して確かめる)
        Table t;
        t[{"ねこ", "猫"}] = Rec{2, true, "noun", "", "動物"};
        t[{"ぐぐる", "ググる"}] = Rec{1, true, "verb", "godan", ""};
        t[{"いぬ", "犬"}] = Rec{3, false, "", "", ""};
        const std::string s = to_json(t);
        Table u;
        check(from_json(s, u) == Code::Ok && same_table(t, u), "file round trip");
        check(checksum(t) == "a67ff9218e5ede75", "checksum is fixed: " + checksum(t));
        bool all = true;
        for (size_t n = 1; n + 2 < s.size(); n++) { const Code c = from_json(s.substr(0, n), u); all = all && c != Code::Ok; }
        check(all, "a half written file is never merged");
        std::string bad = s;
        bad.replace(bad.find("動物"), 6, "植物");
        check(from_json(bad, u) == Code::FileBroken && u.empty(), "changed content is found by the checksum");
        check(from_json("[{\"r\":\"ねこ\",\"w\":\"猫\"}]", u) == Code::NotSyncFile, "a dictionary file is not a sync file");
        check(from_json("{\"shunti_dict_sync\":2,\"words\":[]}", u) == Code::NewerFormat, "newer format is left alone");
        check(from_json("\n", u) == Code::Ok && u.empty(), "an empty file is a new file");
    }
    {   // 触ってはいけないとき
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f);
        a.add(u"ねこ", u"猫");
        write_shared(f, "たいせつなメモ");
        check(a.sync().code == Code::NotSyncFile && slurp(f) == "たいせつなメモ", "another file is never overwritten");
        write_shared(f, "{\"shunti_dict_sync\":9,\"words\":[]}");
        check(a.sync().code == Code::NewerFormat && slurp(f).size() == 33 && a.size() == 1, "newer format is not overwritten");
        fs::remove(f);
        a.op.create = false;
        check(a.sync().code == Code::FileMissing && !fs::exists(f), "missing file is not created by itself");
        a.op.file = p / "no_such_drive" / "sync.json";
        check(a.sync().code == Code::FileMissing && !fs::exists(p / "no_such_drive"), "missing drive");
        a.op.file = p / "drive";
        check(a.sync().code == Code::FileUnreadable, "a folder is not a file");
        a.op.file = f;
        a.op.create = true;
        a.sync();
        const std::string good = slurp(f);
        write_shared(f, good.substr(0, good.size() / 2));
        check(a.sync().code == Code::FileBroken && a.size() == 1 && slurp(f).size() == good.size() / 2, "broken file waits");
        a.op.repair = true;
        check(a.sync().code == Code::Ok && slurp(f) == good, "broken file is rebuilt from the own copy");
        a.op.repair = false;
        write_shared(f, "");
        check(a.sync().code == Code::Ok && slurp(f) == good, "emptied file is filled again");
    }
    {   // 辞書が無くなった・壊れた・急に減った
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        for (int i = 0; i < 50; i++) a.add(u"ご", u"語" + num(i));
        a.sync(); b.sync();
        fs::remove(a.op.dict);
        Result r = a.sync();
        check(r.added == 50 && a.size() == 50, "a lost dictionary is restored, not deleted everywhere");
        write_shared(a.op.dict, "[{\"r\":\"ご");
        r = a.sync();
        check(r.added == 50 && a.size() == 50, "a broken dictionary is restored");
        write_shared(a.op.dict, "[\n]\n");
        a.add(u"あたらしい", u"新しい語");
        r = a.sync();
        check(r.code == Code::Ok && r.held == 50 && r.sent == 1 && a.size() == 1, "many deletes are held, the rest is synced");
        b.sync();
        check(b.size() == 51, "held deletes do not reach the others");
        b.add(u"びー", u"B の語"); b.sync();
        for (int i = 0; i < 60; i++) a.add(u"た", u"他" + num(i));
        r = a.sync();
        check(r.held == 50 && a.has(u"びー", u"B の語"), "still held after more words are added");
        a.op.deletes = Options::Deletes::Restore;
        r = a.sync();
        a.op.deletes = Options::Deletes::Hold;
        check(r.held == 0 && r.added == 50 && a.sync().held == 0, "held words can be brought back");
        { UserDict d(a.op.dict); std::vector<std::pair<u16, u16>> all; d.refresh(); for (auto& e : d.entries()) all.push_back({e.reading, e.word}); d.remove_many(all); }
        r = a.sync();
        check(r.held == 112, "all words deleted: held");
        a.op.deletes = Options::Deletes::Send;
        r = a.sync();
        a.op.deletes = Options::Deletes::Hold;
        b.sync();
        check(r.held == 0 && b.size() == 0, "confirmed deletes travel");
        Dev c(p / "c", f);
        for (int i = 0; i < 19; i++) c.add(u"し", u"少" + num(i));
        c.sync();
        write_shared(c.op.dict, "[\n]\n");
        check(c.sync().held == 0, "a small dictionary can be cleared without asking");
    }
    {   // バックアップから古い辞書に戻した: 戻した後に登録した語を、ほかの端末から消さない
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        a.op.restored = a.dir / "before_restore.shuntibackup";
        auto mark = [&](std::chrono::seconds ago) { write_shared(a.op.restored, "x"); fs::last_write_time(a.op.restored, fs::file_time_type::clock::now() - ago); };
        a.add(u"いち", u"一番"); a.add(u"に", u"二番");
        a.sync();
        const std::string old = slurp(a.op.dict);
        a.add(u"さん", u"三番"); a.del(u"に", u"二番");
        { UserDict d(a.op.dict); d.move_to_pack({{u"いち", u"一番"}}, "数"); }
        a.sync(); b.sync();
        auto age = [](const fs::path& x, int s) { fs::last_write_time(x, fs::file_time_type::clock::now() - std::chrono::seconds(s)); };
        age(a.op.state, 300); age(a.op.dict, 300);
        mark(std::chrono::seconds(10));   // 印だけ書かれて、辞書はまだ
        check(a.sync().code == Code::Busy && a.size() == 2, "waits while a backup is being restored");
        write_shared(a.op.dict, old);
        Result r = a.sync();
        check(r.code == Code::Ok && a.has(u"さん", u"三番") && a.has(u"に", u"二番") && a.find(u"いち", u"一番")->pack == "数", "restoring a backup keeps newer words and brings back old ones");
        b.sync();
        check(words(a) == words(b) && b.size() == 3, "nothing is lost on the others");
        a.del(u"さん", u"三番");
        a.sync(); b.sync();
        check(!b.has(u"さん", u"三番"), "deletes travel again after that");
        write_shared(a.op.dict, "[\n]\n");
        mark(std::chrono::seconds(5));
        age(a.op.dict, 0);
        r = a.sync();
        check(r.added == 2 && r.held == 0, "restoring a second time is noticed too");
        age(a.op.dict, 300);
        mark(std::chrono::seconds(120));
        check(a.sync().code == Code::Ok, "a restore that never finished does not block");
        // 同期を始める前からある印は、削除の邪魔をしない
        Dev c(p / "c", p / "drive" / "c.json");
        c.op.restored = c.dir / "before_restore.shuntibackup";
        write_shared(c.op.restored, "x");
        fs::last_write_time(c.op.restored, fs::file_time_type::clock::now() - std::chrono::hours(1));
        c.add(u"いち", u"一番"); c.sync(); c.del(u"いち", u"一番"); c.sync();
        check(c.size() == 0, "an old restore does not undo deletes");
    }
    {   // 自動で覚えた語
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f), c(p / "c", f);
        a.add(u"みち", u"未知A", "noun", AUTO_PACK);
        a.add(u"ねこ", u"猫");
        a.sync(); b.sync();
        check(b.size() == 1 && slurp(f).find("未知A") == std::string::npos, "auto words stay on the device");
        c.op.auto_words = true;
        c.add(u"みち", u"未知C", "noun", AUTO_PACK);
        c.sync(); a.sync(); b.sync(); a.sync();
        check(slurp(f).find("未知C") != std::string::npos && !a.has(u"みち", u"未知C") && !b.has(u"みち", u"未知C"), "auto words of others are not taken");
        c.sync();
        check(c.has(u"みち", u"未知C"), "not taking a word is not a delete");
        b.op.auto_words = true;
        b.sync();
        check(b.has(u"みち", u"未知C"), "taken after turning it on");
        // 登録した語をほかの端末で消した後、この端末が自動で覚え直しても、ほかへは広げない・勝手に消さない
        a.del(u"ねこ", u"猫"); a.sync(); b.sync();
        a.add(u"ねこ", u"猫", "noun", AUTO_PACK);
        a.sync(); b.sync(); a.sync();
        check(a.has(u"ねこ", u"猫") && !b.has(u"ねこ", u"猫"), "a word learned again by itself stays local");
    }
    {   // 初めて同期する端末: すでに持っている語を黙って消さない。同じ語の品詞は同期の側に合わせる
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        a.add(u"ねこ", u"猫"); a.add(u"やま", u"山", "person");
        a.sync(); a.del(u"ねこ", u"猫"); a.sync();
        b.add(u"ねこ", u"猫"); b.add(u"やま", u"山", "place");
        b.sync(); a.sync();
        check(b.has(u"ねこ", u"猫") && a.has(u"ねこ", u"猫"), "words of a new device are kept");
        check(b.find(u"やま", u"山")->pos == "person" && words(a) == words(b), "same word follows the synced one");
    }
    {   // 同期している間に、設定の画面などで登録された
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        b.add(u"いぬ", u"犬"); b.sync();
        a.add(u"ねこ", u"猫");
        int n = 0;
        a.op.locked = [&](const std::function<void()>& g) { if (n++ == 0) a.add(u"とり", u"鳥"); g(); };
        const Result r = a.sync();
        check(r.code == Code::Ok && a.size() == 3 && a.has(u"とり", u"鳥") && n == 2, "a word added in the middle is not lost");
        b.sync();
        check(b.size() == 3, "and it is synced");
    }
    {   // リンク: 選んだファイルがリンクでも、リンクのまま先に書く
        const fs::path p = fresh(), f = p / "drive" / "sync.json", l = p / "link.json";
        write_shared(f, "");
        fs::create_symlink(f, l, ec);
        if (ec) std::printf("skip symlink (%s)\n", ec.message().c_str());   // Windows では管理者か開発者モードが要る
        else {
            Dev a(p / "a", l), b(p / "b", f);
            a.add(u"ねこ", u"猫"); a.sync(); b.sync();
            check(fs::is_symlink(l) && b.size() == 1, "symlink stays a link and the target is written");
        }
    }
    {   // 設定と結果のファイル。日本語の場所
        const fs::path p = fresh();
        const fs::path f = p / fs::path(u"マイドライブ") / fs::path(u"辞書.json");
        fs::create_directories(f.parent_path());
        fs::create_directories(p / "u");
        Config c;
        c.file = to_utf8(f.u16string());
        c.auto_words = true;
        save_config(p / "u", c);
        const Config g = load_config(p / "u");
        check(g.file == c.file && g.auto_words, "config round trip");
        { UserDict d(p / "u" / "userdict.json"); d.add(u"ねこ", u"猫", "noun", ""); }
        Options o = options_for(p / "u", g);
        o.create = true;
        const Result r = dict_sync::sync(o);
        save_status(p / "u", r);
        Result r2; r2.code = Code::FileMissing;
        save_status(p / "u", r2);
        const Status st = load_status(p / "u");
        check(r.code == Code::Ok && fs::exists(f) && st.any && st.code == Code::FileMissing && st.ok_at > 0, "Japanese path, status keeps the last success");
        check(load_config(p).file.empty() && dict_sync::sync(options_for(p, load_config(p))).code == Code::NotSetUp, "not set up");
    }
    {   // でたらめな操作を、古い写しを読む・上書きし合う条件で: 落ち着いたら全部の端末がそろい、消していない語は残る
        const auto t0 = std::chrono::steady_clock::now();
        const char* poss[] = {"noun", "person", "place"};
        int same = 0, kept = 0, quiet = 0, rounds = 0;
        for (int seed = 0; seed < 150; seed++) {
            const fs::path p = work / "fuzz";
            fs::remove_all(p, ec);
            fs::create_directories(p);
            std::mt19937 rnd{unsigned(seed)};
            auto r = [&](int n) { return int(rnd() % unsigned(n)); };
            std::vector<Dev> ds;
            for (int i = 0; i < 3; i++) ds.emplace_back(p / std::to_string(i), p / (std::to_string(i) + ".sync"));
            std::vector<std::string> cloud{""};
            std::set<u16> added, removed;
            auto go = [&](Dev& d, size_t back) {
                const std::string seen = cloud[cloud.size() - 1 - std::min(back, cloud.size() - 1)];
                write_shared(d.file, seen);
                if (d.sync().code != Code::Ok) { check(false, "fuzz sync"); return; }
                if (const std::string now = slurp(d.file); now != seen) cloud.push_back(now);
            };
            for (int i = 0; i < 40; i++) {
                Dev& d = ds[size_t(r(3))];
                const int a = r(100);
                if (a < 30) { const u16 w = u"語" + num(r(15)); d.del(u"ご", w); d.add(u"ご", w, poss[r(3)]); added.insert(w); }
                else if (a < 45) { const UserDict u = d.dict(); const auto& es = u.entries(); if (!es.empty()) { const u16 w = es[size_t(r(int(es.size())))].word; d.del(u"ご", w); removed.insert(w); } }
                else go(d, size_t(r(2) ? 0 : r(6)));
            }
            for (int k = 0; k < 3; k++) for (auto& d : ds) go(d, 0);
            const size_t n = cloud.size();
            for (auto& d : ds) go(d, 0);
            rounds++;
            same += words(ds[0]) == words(ds[1]) && words(ds[1]) == words(ds[2]);
            quiet += cloud.size() == n;
            bool k = true;
            for (auto& w : added) if (!removed.count(w)) k = k && ds[0].has(u"ご", w);
            kept += k;
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        check(same == rounds && kept == rounds && quiet == rounds, "random: " + std::to_string(rounds) + " runs, same " + std::to_string(same) + ", kept " +
              std::to_string(kept) + ", quiet " + std::to_string(quiet) + " (" + std::to_string(s) + " s)");
    }
    {   // 大きい辞書
        const fs::path p = fresh(), f = p / "drive" / "sync.json";
        Dev a(p / "a", f), b(p / "b", f);
        std::vector<std::pair<u16, u16>> items;
        for (int i = 0; i < 100000; i++) items.push_back({u"ご", u"語" + num(i)});
        { UserDict d(a.op.dict); d.add_missing(items, "大"); }
        auto ms = [](auto fn) { const auto t = std::chrono::steady_clock::now(); fn(); return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
        const double w = ms([&] { a.sync(); });
        double lock = 0;
        b.op.locked = [&](const std::function<void()>& g) { lock = ms(g); };
        const double m = ms([&] { b.sync(); }), idle = ms([&] { b.sync(); });
        check(b.size() == 100000, "100000 words");
        std::printf("     write %.0f ms, merge %.0f ms (dictionary locked %.0f ms), no change %.0f ms, file %.1f MB\n", w, m, lock, idle, double(fs::file_size(f)) / 1e6);
    }
    fs::remove_all(work, ec);
    std::printf(fails ? "\n%d failed\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
