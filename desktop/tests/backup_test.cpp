// 学習・辞書・設定のバックアップと復元 (core/backup.h) の試験
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "../core/backup.h"
#include "../core/settings.h"
#include "../core/store.h"

using namespace shunti;
namespace fs = std::filesystem;

static int failures = 0;
static void check(const char* name, bool ok, const std::string& note = "") {
    printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", name, note.empty() ? "" : ": ", note.c_str());
    if (!ok) failures++;
}
int main(int argc, char** argv) {
    if (argc < 2) { printf("usage: backup_test <workdir>\n"); return 2; }
    const fs::path work = argv[1];
    fs::remove_all(work);
    fs::create_directories(work);
    auto put = [](const fs::path& p, const std::string& s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; };
    auto get = [](const fs::path& p) { std::string s; read_file(p, s); return s; };
    const fs::path a = work / "pc_a", b = work / "pc_b";
    fs::create_directories(a);
    fs::create_directories(b);
    {
        UserDict d(a / "userdict.json");
        d.add(u"しゅんてぃ", u"俊亭", "noun", "");
        Learning l(a / "learned.json");
        l.record(u"しりょう", u"史料");
        Settings s;
        s.keymap = "atok";
        save_settings(a / "settings.json", s);
        put(a / "userdict.d" / fs::u8path(u8"仕事.json"), "[]");
        put(a / "layout_mine.tsv", "x");
        put(a / "ai_learn_12ab.bin", std::string("\0\1\2", 3));
        put(a / "clips.json", "秘密");
        put(a / "note.txt", "x");
    }
    int n = 0;
    const std::string bk = make_backup(a, &n);
    // 学習の控え (recent_learn.tsv)・クリップボードの履歴・関係の無いファイルは入れない
    check("backup files", n == 6 && bk.find("clips.json") == std::string::npos && bk.find("recent_learn") == std::string::npos && bk.find("note.txt") == std::string::npos,
          std::to_string(n));
    // 戻す先: 別の辞書と学習があり、開いたままの物 (IME) が読み直す
    UserDict db(b / "userdict.json");
    db.add(u"けす", u"消す語", "noun", "");
    Learning lb(b / "learned.json");
    lb.record(u"かいぎ", u"懐疑");
    StyleLog sb(b / "style.json");
    sb.record(u"事", {1.f, 0.f});
    put(b / "romaji.tsv", "a\tb");
    put(b / "recent_learn.tsv", "1\tL\tかいぎ\t懐疑\t0\t0\n2\tC\tあ\t亜\t\n");
    check("restore", restore_backup(b, bk, &n) == RestoreError::None && n == 6);
    db.refresh();
    check("restore dict", db.entries().size() == 1 && db.entries()[0].word == u"俊亭");
    check("restore learned", !lb.counts(u"しりょう").empty() && lb.counts(u"かいぎ").empty());
    check("restore clears missing", sb.counts().empty() && !fs::exists(b / "romaji.tsv"));
    Settings s;
    load_settings(b / "settings.json", s);
    check("restore settings", s.keymap == "atok" && get(b / "userdict.d" / fs::u8path(u8"仕事.json")) == "[]" && get(b / "ai_learn_12ab.bin").size() == 3);
    check("restore keeps own log only", get(b / "recent_learn.tsv") == "2\tC\tあ\t亜\t\n");
    // 戻す前の状態に、もう一度戻せる
    check("undo restore", restore_backup(b, get(b / BACKUP_BEFORE)) == RestoreError::None);
    db.refresh();
    check("undo restore dict", db.entries().size() == 1 && db.entries()[0].word == u"消す語" && !lb.counts(u"かいぎ").empty() && get(b / "romaji.tsv") == "a\tb" &&
                                   !fs::exists(b / "layout_mine.tsv"));
    // 壊れた・別のファイルでは何も変えない
    std::string bad = bk;
    bad[bad.size() / 2] ^= 1;
    check("broken backup", restore_backup(b, bad) == RestoreError::Broken && restore_backup(b, bk.substr(0, bk.size() - 3)) == RestoreError::Broken &&
                               restore_backup(b, "PK\3\4") == RestoreError::NotBackup && restore_backup(b, "") == RestoreError::NotBackup);
    db.refresh();
    check("broken backup changes nothing", db.entries()[0].word == u"消す語");
    // 設定のフォルダの外へ書かせる名前は受け付けない
    std::string evil = "SHUNTI-BACKUP-1\n";
    auto le = [&](uint64_t v, int k) { for (int i = 0; i < k; i++) evil.push_back(char(v >> (8 * i))); };
    for (const std::string name : {"../evil.json", "userdict.d/../../evil.json", "userdict.d\\..\\evil.json", "layout_../x.tsv", "C:evil.json"}) { le(name.size(), 4); evil += name; le(1, 8); evil += "x"; }
    uint64_t h = 1469598103934665603ULL;
    for (char c : evil) { h ^= uint8_t(c); h *= 1099511628211ULL; }
    le(h, 8);
    check("evil names", restore_backup(b, evil) == RestoreError::Broken && !fs::exists(work / "evil.json"));
    printf(failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures ? 1 : 0;
}
