// 設定・辞書・学習の書き出しと読み込み (12/29、#105 の案を作り直した)。1 つの JSON にまとめ、入れるものを分類ごとに選ぶ。
// 設定だけを選べば、人におすすめの設定を渡すのにも使える。パソコンの買い替えなら全部を選ぶ。
// 読み込むと、ファイルに入っている分類だけを置き換える (入っていない分類はそのまま)。
// クリップボードの履歴と、AI学習のために保存した確定した文は入れない (打った文そのものなので持ち出さない)
//
// 形 (UTF-8): {"shunti_backup": 1, "parts": ["settings", ...], "files": {"settings.json": "中身", "ai_learn.bin": {"b64": "…"}}}
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace shunti {

enum BackupPart : unsigned {
    BACKUP_SETTINGS = 1,   // 設定・ローマ字の表・自分で足した配列・クリップボードの書き換えの規則
    BACKUP_DICT = 2,       // ユーザー辞書 (追加の辞書も)
    BACKUP_LEARN = 4,      // 覚えた変換・書き方の癖・文の流れ・未知語・声の学習
    BACKUP_AI = 8,         // AI学習で育てた中身
    BACKUP_APPS = 16,      // ソフトごとの日本語入力のオン・オフ
    BACKUP_ALL = 31,
};
const char* backup_part_name(unsigned part);   // JSON の parts に書く名前

// 読み込む前の状態を、設定のフォルダのこの名前に残す (読み込みをやめたいときに使う)
constexpr const char* BACKUP_BEFORE = "before_import.json";

// dir (設定のフォルダ) の中の、parts に入るファイル (dir からの名前。区切りは /)
std::vector<std::string> backup_files(const std::filesystem::path& dir, unsigned parts);
// 書き出す JSON。読めないファイルがあれば空。n に入れたファイルの数
std::string make_backup(const std::filesystem::path& dir, unsigned parts, int* n = nullptr);
enum class RestoreError { None, NotBackup, Broken, WriteFailed };
// 読み込む。ファイルに入っている分類だけを置き換える (その分類の、ファイルに無いものは消える)。
// 書き込む前に中身を全部確かめ、置き換える分類の今の状態を BACKUP_BEFORE に残す。書き込みに失敗したら元に戻す。
// parts_out に入っていた分類。IME は次に使うときにファイルの更新を見て読み直す
RestoreError restore_backup(const std::filesystem::path& dir, const std::string& json, unsigned* parts_out = nullptr);

}  // namespace shunti
