// 学習・辞書・設定のバックアップ (1 つのファイルにまとめて書き出す・戻す)。パソコンの買い替えや 2 台での引き継ぎに使う。
// 入れるもの: 設定・ユーザー辞書 (追加の辞書も)・覚えた変換・書き方の癖・文の流れ・未知語・ローマ字の表・自分で足した配列・
//             ソフトごとの日本語入力・クリップボードの書き換えの規則・声の学習・AI学習で育てた中身
// 入れないもの: クリップボードの履歴と、AI学習のために保存した確定した文 (打った文そのものなので持ち出さない)
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace shunti {

constexpr const char* BACKUP_EXT = "shuntibackup";
// 戻す直前の状態を、設定のフォルダのこの名前に残す (戻すのをやめたいときに使う)
constexpr const char* BACKUP_BEFORE = "before_restore.shuntibackup";

// dir (設定のフォルダ) の中の、バックアップに入れるファイル (dir からの名前。区切りは /)
std::vector<std::string> backup_files(const std::filesystem::path& dir);
// バックアップのファイルの中身。読めないファイルがあれば空。n に入れたファイルの数
std::string make_backup(const std::filesystem::path& dir, int* n = nullptr);
enum class RestoreError { None, NotBackup, Broken, WriteFailed };
// バックアップの状態に戻す。今の学習・辞書・設定は置き換わる (バックアップに無いものは空になる)。
// 書き込む前に中身を全部確かめ、今の状態を BACKUP_BEFORE に残す。書き込みに失敗したら元に戻す。
// IME (常駐のプロセス) は、次に使うときにファイルの更新を見て読み直す
RestoreError restore_backup(const std::filesystem::path& dir, const std::string& data, int* n = nullptr);

}  // namespace shunti
