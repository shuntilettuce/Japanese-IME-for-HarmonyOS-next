// 設定・辞書・学習の書き出しと読み込み (core/backup.h) の試験 (12/29)
#include <cstdio>
#include <filesystem>
#include <string>

#include "../core/backup.h"
#include "../core/store.h"

using namespace shunti;
namespace fs = std::filesystem;

static int failures = 0;
static void check(bool ok, const char* what) { printf("%s %s\n", ok ? "ok  " : "FAIL", what); if (!ok) failures++; }
static std::string rd(const fs::path& p) { std::string s; read_file(p, s); return s; }

int main(int argc, char** argv) {
    const fs::path a = fs::path(argv[1]) / "a", b = fs::path(argv[1]) / "b";
    std::error_code ec;
    fs::remove_all(argv[1], ec);
    fs::create_directories(a / "userdict.d");
    fs::create_directories(b);
    write_file_atomic(a / "settings.json", "{\"theme\": \"dark\"}\n");
    write_file_atomic(a / "romaji.tsv", "ka\tか\n");
    write_file_atomic(a / "layout_my.tsv", "x\ty\n");
    write_file_atomic(a / "userdict.json", "{\"words\":[]}\n");
    write_file_atomic(a / "userdict.d" / "pack.json", "{\"words\":[]}\n");
    write_file_atomic(a / "learned.json", "{\"entries\":[]}\n");
    write_file_atomic(a / "ai_learn_s9.bin", std::string("\x00\x01\xff\n\"", 5));
    write_file_atomic(a / "clips.json", "secret");   // 入れない

    int n = 0;
    const std::string all = make_backup(a, BACKUP_ALL, &n);
    check(n == 7, "all: 7 files");
    check(all.find("clips.json") == std::string::npos, "clipboard history is not exported");
    const std::string only = make_backup(a, BACKUP_SETTINGS, &n);
    check(n == 3 && only.find("learned") == std::string::npos && only.find("userdict") == std::string::npos, "settings only: 3 files, no learning");

    // 設定だけを読み込んでも、b の学習は消えない
    write_file_atomic(b / "learned.json", "mine");
    write_file_atomic(b / "settings.json", "old");
    unsigned parts = 0;
    check(restore_backup(b, only, &parts) == RestoreError::None && parts == BACKUP_SETTINGS, "import settings");
    check(rd(b / "settings.json") == rd(a / "settings.json") && rd(b / "layout_my.tsv") == "x\ty\n", "settings copied");
    check(rd(b / "learned.json") == "mine", "learning kept when importing settings only");
    check(fs::exists(b / BACKUP_BEFORE), "before file written");

    // 全部を読み込むと、バイナリもそのまま戻る
    check(restore_backup(b, all, &parts) == RestoreError::None && parts == BACKUP_ALL, "import all");
    check(rd(b / "ai_learn_s9.bin") == rd(a / "ai_learn_s9.bin"), "binary round trip");
    check(rd(b / "userdict.d" / "pack.json") == "{\"words\":[]}\n", "extra dict restored");

    check(restore_backup(b, "{\"x\":1}") == RestoreError::NotBackup, "not a backup");
    check(restore_backup(b, "{\"shunti_backup\": 1, \"parts\": [\"settings\"], \"files\": {\"../evil.txt\": \"x\"}}") == RestoreError::None && !fs::exists(fs::path(argv[1]) / "evil.txt"), "outside names ignored");
    check(restore_backup(b, "{\"shunti_backup\": 1, \"parts\": [\"ai\"], \"files\": {\"ai_learn.bin\": {\"b64\": \"!!\"}}}") == RestoreError::Broken, "broken b64");
    printf(failures ? "%d FAILED\n" : "all ok\n", failures);
    return failures ? 1 : 0;
}
