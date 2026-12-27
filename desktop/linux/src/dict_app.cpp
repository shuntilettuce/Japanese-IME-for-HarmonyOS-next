// Linux 版のユーザー辞書の編集 (shunti-ime-dict)。Windows 版の設定の「ユーザー辞書」と同じ操作:
// パックごとに見る・作る・名前を変える・消す、語の登録・削除・パックへ移す、ファイルから取り込む・書き出す、
// 追加の辞書 (userdict.d、読むだけ) の一覧。辞書の扱いは変換と同じ共通部分 (desktop/core/store) を使う。
// 保存すると、Fcitx5 の中の shunti IME は次に打ったときに読み直す (UserDict::refresh)
#include <QApplication>
#include <QComboBox>
#include <QCursor>
#include <QDir>
#include <QDesktopServices>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "../../core/store.h"
#include "../../core/text.h"

namespace fs = std::filesystem;
using namespace shunti;

namespace {

// 学習とユーザー辞書を置くフォルダ (Fcitx5 のアドオンと同じ: $XDG_DATA_HOME/shunti-ime)
fs::path user_dir() {
    const char* x = getenv("XDG_DATA_HOME");
    fs::path base = x && *x ? fs::path(x) : fs::path(getenv("HOME") ? getenv("HOME") : ".") / ".local" / "share";
    fs::path d = base / "shunti-ime";
    std::error_code ec;
    fs::create_directories(d, ec);
    return d;
}

QString q(const u16& s) { return QString::fromUtf16(s.data(), qsizetype(s.size())); }
QString q(const std::string& s) { return QString::fromStdString(s); }
u16 u(const QString& s) { return u16(reinterpret_cast<const char16_t*>(s.utf16()), size_t(s.size())); }

// 品詞 (Windows 版の pos_items と同じ並び。MS-IME の分類にそろえる)
struct PosItem { const char* label; const char* pos; const char* group; };
const PosItem POS[] = {
    {"名詞", "noun", ""}, {"英字の語", "latin", ""}, {"短縮よみ", "abbrev", ""}, {"顔文字", "kaomoji", ""}, {"人名", "person", ""},
    {"地名", "place", ""}, {"固有名詞・組織", "org", ""}, {"動詞 (五段)", "verb", "godan"}, {"動詞 (一段)", "verb", "ichidan"},
    {"形容詞", "adjective", ""}, {"副詞", "adverb", ""}, {"感動詞", "interjection", ""},
};
QString pos_label(const UserDict::Entry& e) {
    for (const auto& p : POS)
        if (e.pos == p.pos && (e.pos != "verb" || (e.group == "ichidan") == (std::string(p.group) == "ichidan"))) return p.label;
    return "名詞";
}

// 一覧で見ている所: すべて・未収録・パック・追加の辞書のファイル
struct View { enum Kind { All, Loose, Pack, Extra } kind = All; std::string name; };

class DictWindow : public QWidget {
public:
    DictWindow() : dict_(user_dir() / "userdict.json") {
        setWindowTitle("shunti IME のユーザー辞書");
        resize(900, 600);
        dict_.refresh();

        // 左: パックの一覧
        packs_ = new QListWidget;
        auto* newPack = new QPushButton("新しいパック…");
        renameBtn_ = new QPushButton("名前を変える…");
        deleteBtn_ = new QPushButton("パックを消す…");
        auto* openExtra = new QPushButton("追加の辞書のフォルダを開く");
        auto* left = new QVBoxLayout;
        left->addWidget(new QLabel("パック"));
        left->addWidget(packs_, 1);
        left->addWidget(newPack);
        left->addWidget(renameBtn_);
        left->addWidget(deleteBtn_);
        left->addWidget(openExtra);
        auto* leftW = new QWidget;
        leftW->setLayout(left);

        // 右: 登録の欄・一覧・操作
        reading_ = new QLineEdit;
        reading_->setPlaceholderText("読み (ひらがな)");
        word_ = new QLineEdit;
        word_->setPlaceholderText("単語");
        pos_ = new QComboBox;
        for (const auto& p : POS) pos_->addItem(p.label);
        auto* addBtn = new QPushButton("登録");
        auto* form = new QHBoxLayout;
        form->addWidget(reading_, 2);
        form->addWidget(word_, 2);
        form->addWidget(pos_, 1);
        form->addWidget(addBtn);
        status_ = new QLabel;
        status_->setWordWrap(true);
        search_ = new QLineEdit;
        search_->setPlaceholderText("読み・単語で絞り込む");
        table_ = new QTableWidget(0, 4);
        table_->setHorizontalHeaderLabels({"読み", "単語", "品詞", "パック"});
        table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table_->verticalHeader()->hide();
        removeBtn_ = new QPushButton("選んだ語を消す");
        moveBtn_ = new QPushButton("選んだ語を移す…");
        auto* importBtn = new QPushButton("ファイルから取り込む…");
        auto* exportBtn = new QPushButton("書き出す…");
        auto* ops = new QHBoxLayout;
        ops->addWidget(removeBtn_);
        ops->addWidget(moveBtn_);
        ops->addStretch(1);
        ops->addWidget(importBtn);
        ops->addWidget(exportBtn);
        auto* right = new QVBoxLayout;
        right->addLayout(form);
        right->addWidget(status_);
        right->addWidget(search_);
        right->addWidget(table_, 1);
        right->addLayout(ops);
        auto* rightW = new QWidget;
        rightW->setLayout(right);

        auto* split = new QSplitter;
        split->addWidget(leftW);
        split->addWidget(rightW);
        split->setStretchFactor(1, 1);
        split->setSizes({220, 680});
        auto* root = new QVBoxLayout(this);
        root->addWidget(split);

        connect(packs_, &QListWidget::currentRowChanged, this, [this](int) { onPackChanged(); });
        connect(newPack, &QPushButton::clicked, this, [this] { newPack_(); });
        connect(renameBtn_, &QPushButton::clicked, this, [this] { renamePack(); });
        connect(deleteBtn_, &QPushButton::clicked, this, [this] { deletePack(); });
        connect(openExtra, &QPushButton::clicked, this, [this] {
            std::error_code ec;
            fs::create_directories(dict_.extra_dir(), ec);
            QDesktopServices::openUrl(QUrl::fromLocalFile(q(dict_.extra_dir().string())));
        });
        connect(addBtn, &QPushButton::clicked, this, [this] { addWord(); });
        connect(word_, &QLineEdit::returnPressed, this, [this] { addWord(); });
        connect(search_, &QLineEdit::textChanged, this, [this] { fillTable(); });
        connect(removeBtn_, &QPushButton::clicked, this, [this] { removeSelected(); });
        connect(moveBtn_, &QPushButton::clicked, this, [this] { moveSelected(); });
        connect(importBtn, &QPushButton::clicked, this, [this] { importFile(); });
        connect(exportBtn, &QPushButton::clicked, this, [this] { exportFile(); });
        connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { updateButtons(); });
        fillPacks();
    }

private:
    UserDict dict_;
    std::vector<View> views_;   // packs_ の行ごと
    std::string newPack_name_;  // 作ったばかりでまだ語の無いパック
    QListWidget* packs_;
    QPushButton *renameBtn_, *deleteBtn_, *removeBtn_, *moveBtn_;
    QLineEdit *reading_, *word_, *search_;
    QComboBox* pos_;
    QLabel* status_;
    QTableWidget* table_;
    std::vector<UserDict::Entry> shown_;   // table_ の行ごと

    View cur() const {
        const int r = packs_->currentRow();
        return r >= 0 && r < int(views_.size()) ? views_[size_t(r)] : View{};
    }
    // 登録・取り込みを入れるパック (すべて・未収録・追加の辞書を見ているときは未収録)
    std::string targetPack() const { const View v = cur(); return v.kind == View::Pack ? v.name : std::string(); }

    int countIn(const View& v) const {
        int n = 0;
        for (const auto& e : dict_.entries())
            if (v.kind == View::All || (v.kind == View::Loose && e.pack.empty()) || (v.kind == View::Pack && e.pack == v.name)) n++;
        return n;
    }

    void fillPacks(const View* select = nullptr) {
        const View keep = select ? *select : cur();
        dict_.refresh();
        views_.clear();
        packs_->blockSignals(true);
        packs_->clear();
        auto add = [&](View v, const QString& label) {
            views_.push_back(v);
            packs_->addItem(label);
        };
        add({View::All, ""}, QString("すべて (%1)").arg(countIn({View::All, ""})));
        add({View::Loose, ""}, QString("未収録 (%1)").arg(countIn({View::Loose, ""})));
        std::vector<std::string> names = dict_.packs();
        if (!newPack_name_.empty() && std::find(names.begin(), names.end(), newPack_name_) == names.end()) names.push_back(newPack_name_);
        std::sort(names.begin(), names.end());
        for (const auto& n : names) add({View::Pack, n}, QString("%1 (%2)").arg(q(n)).arg(countIn({View::Pack, n})));
        // 追加の辞書 (userdict.d の *.json)。読むだけ
        std::error_code ec;
        std::vector<std::string> files;
        if (fs::is_directory(dict_.extra_dir(), ec))
            for (fs::directory_iterator it(dict_.extra_dir(), ec), end; !ec && it != end; it.increment(ec))
                if (it->path().extension() == ".json") files.push_back(it->path().filename().string());
        std::sort(files.begin(), files.end());
        for (const auto& f : files) add({View::Extra, f}, QString("追加: %1 (読むだけ)").arg(q(f)));
        int row = 0;
        for (size_t i = 0; i < views_.size(); i++)
            if (views_[i].kind == keep.kind && views_[i].name == keep.name) row = int(i);
        packs_->setCurrentRow(row);
        packs_->blockSignals(false);
        onPackChanged();
    }

    void onPackChanged() {
        const View v = cur();
        renameBtn_->setEnabled(v.kind == View::Pack);
        deleteBtn_->setEnabled(v.kind == View::Pack);
        fillTable();
    }

    // 追加の辞書のファイルの語 (別に読む。UserDict の追加の辞書は全部のファイルをまとめているので)
    std::vector<UserDict::Entry> extraEntries(const std::string& file) const {
        std::vector<UserDict::Entry> out;
        std::ifstream in(dict_.extra_dir() / file, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        const fs::path tmpdir = fs::temp_directory_path() / ("shunti-dict-view-" + std::to_string(getpid()));
        std::error_code ec;
        fs::create_directories(tmpdir, ec);
        {
            std::ofstream o(tmpdir / "userdict.json", std::ios::binary);
            o << ss.str();
        }
        UserDict d(tmpdir / "userdict.json");
        d.refresh();
        out = d.entries();
        fs::remove_all(tmpdir, ec);
        return out;
    }

    void fillTable() {
        const View v = cur();
        const QString filter = search_->text().trimmed();
        shown_.clear();
        std::vector<UserDict::Entry> src = v.kind == View::Extra ? extraEntries(v.name) : dict_.entries();
        for (auto it = src.rbegin(); it != src.rend(); ++it) {   // 新しい語を上に
            const auto& e = *it;
            if (v.kind == View::Loose && !e.pack.empty()) continue;
            if (v.kind == View::Pack && e.pack != v.name) continue;
            if (!filter.isEmpty() && !q(e.reading).contains(filter) && !q(e.word).contains(filter)) continue;
            shown_.push_back(e);
        }
        table_->setRowCount(int(shown_.size()));
        for (size_t i = 0; i < shown_.size(); i++) {
            const auto& e = shown_[i];
            table_->setItem(int(i), 0, new QTableWidgetItem(q(e.reading)));
            table_->setItem(int(i), 1, new QTableWidgetItem(q(e.word)));
            table_->setItem(int(i), 2, new QTableWidgetItem(pos_label(e)));
            table_->setItem(int(i), 3, new QTableWidgetItem(e.pack.empty() ? QString("未収録") : q(e.pack)));
        }
        updateButtons();
    }

    void updateButtons() {
        const bool any = !table_->selectionModel()->selectedRows().isEmpty();
        const bool editable = cur().kind != View::Extra;
        removeBtn_->setEnabled(any && editable);
        moveBtn_->setEnabled(any && editable);
    }

    std::vector<std::pair<u16, u16>> selected() const {
        std::vector<std::pair<u16, u16>> out;
        for (const auto& idx : table_->selectionModel()->selectedRows())
            if (idx.row() >= 0 && size_t(idx.row()) < shown_.size()) out.emplace_back(shown_[size_t(idx.row())].reading, shown_[size_t(idx.row())].word);
        return out;
    }

    void addWord() {
        const PosItem& p = POS[std::max(0, pos_->currentIndex())];
        const std::string err = dict_.add(u(reading_->text()), u(word_->text()), p.pos, p.group, targetPack());
        if (!err.empty()) { status_->setText(q(err)); return; }
        status_->setText(QString("「%1」を登録しました").arg(word_->text()));
        if (targetPack() == newPack_name_) newPack_name_.clear();
        reading_->clear();
        word_->clear();
        reading_->setFocus();
        fillPacks();
    }

    void removeSelected() {
        const auto items = selected();
        if (items.empty()) return;
        if (QMessageBox::question(this, "語を消す", QString("選んだ %1 語を消しますか？").arg(items.size())) != QMessageBox::Yes) return;
        const int n = dict_.remove_many(items);
        status_->setText(QString("%1 語を消しました").arg(n));
        fillPacks();
    }

    void moveSelected() {
        const auto items = selected();
        if (items.empty()) return;
        QMenu m;
        m.addAction("未収録")->setData(QString());
        for (const auto& n : dict_.packs()) m.addAction(q(n))->setData(q(n));
        if (!newPack_name_.empty()) m.addAction(q(newPack_name_))->setData(q(newPack_name_));
        m.addSeparator();
        QAction* create = m.addAction("新しいパック…");
        QAction* a = m.exec(QCursor::pos());
        if (!a) return;
        std::string to;
        if (a == create) {
            bool ok = false;
            const QString name = QInputDialog::getText(this, "新しいパック", "パックの名前:", QLineEdit::Normal, "", &ok).trimmed();
            if (!ok || name.isEmpty()) return;
            to = name.toStdString();
        } else {
            to = a->data().toString().toStdString();
        }
        dict_.move_to_pack(items, to);
        if (to == newPack_name_) newPack_name_.clear();
        status_->setText(QString("%1 語を「%2」へ移しました").arg(items.size()).arg(to.empty() ? QString("未収録") : q(to)));
        fillPacks();
    }

    void newPack_() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, "新しいパック", "パックの名前:", QLineEdit::Normal, "", &ok).trimmed();
        if (!ok || name.isEmpty()) return;
        newPack_name_ = name.toStdString();
        View v{View::Pack, newPack_name_};
        fillPacks(&v);
    }

    void renamePack() {
        const View v = cur();
        if (v.kind != View::Pack) return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "パックの名前を変える", "パックの名前:", QLineEdit::Normal, q(v.name), &ok).trimmed();
        if (!ok || name.isEmpty() || name.toStdString() == v.name) return;
        if (v.name == newPack_name_) newPack_name_ = name.toStdString();
        else dict_.rename_pack(v.name, name.toStdString());
        View nv{View::Pack, name.toStdString()};
        fillPacks(&nv);
    }

    void deletePack() {
        const View v = cur();
        if (v.kind != View::Pack) return;
        QMessageBox box(this);
        box.setWindowTitle("パックを消す");
        box.setText(QString("パック「%1」の中の %2 語も消しますか？\n「語は残す」を選ぶと、語は未収録に戻します。").arg(q(v.name)).arg(countIn(v)));
        QPushButton* withWords = box.addButton("語も消す", QMessageBox::DestructiveRole);
        QPushButton* keep = box.addButton("語は残す", QMessageBox::AcceptRole);
        box.addButton("キャンセル", QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != withWords && box.clickedButton() != keep) return;
        if (v.name == newPack_name_) newPack_name_.clear();
        dict_.remove_pack(v.name, box.clickedButton() == withWords);
        View all{View::All, ""};
        fillPacks(&all);
    }

    void importFile() {
        const QString path = QFileDialog::getOpenFileName(this, "取り込む辞書のファイル", QDir::homePath(),
                                                          "辞書のファイル (*.txt *.tsv *.csv *.json);;すべて (*)");
        if (path.isEmpty()) return;
        std::ifstream in(path.toStdString(), std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        u16 text;
        if (bytes.size() >= 2 && uint8_t(bytes[0]) == 0xFF && uint8_t(bytes[1]) == 0xFE) {   // UTF-16 (MS-IME の一覧の出力)
            for (size_t i = 2; i + 1 < bytes.size(); i += 2) text.push_back(char16_t(uint8_t(bytes[i]) | (uint8_t(bytes[i + 1]) << 8)));
        } else {
            text = from_utf8(bytes);
        }
        const auto [n, bad] = dict_.import_text(text, targetPack());
        QString msg = QString("%1 語を登録しました。").arg(n);
        if (!bad.empty()) {
            msg += QString(" 登録できなかった行: %1").arg(bad.size());
            for (size_t i = 0; i < bad.size() && i < 5; i++) msg += "\n" + q(bad[i]);
            if (bad.size() > 5) msg += "\n…";
        }
        status_->setText(msg);
        if (n > 0 && targetPack() == newPack_name_) newPack_name_.clear();
        fillPacks();
    }

    void exportFile() {
        const View v = cur();
        if (v.kind == View::Extra) return;
        QString filter;
        const QString path = QFileDialog::getSaveFileName(this, "書き出す", QDir::homePath() + "/shunti-userdict.txt",
                                                          "Mozc・Google 日本語入力 (*.txt);;CSV (*.csv);;MS-IME の一覧 (UTF-16) (*.txt)", &filter);
        if (path.isEmpty()) return;
        const UserDict::Format f = filter.startsWith("CSV") ? UserDict::Format::Csv : filter.startsWith("MS-IME") ? UserDict::Format::MsIme : UserDict::Format::Mozc;
        std::string loose;
        const std::string* pack = v.kind == View::All ? nullptr : v.kind == View::Loose ? &loose : &v.name;
        int n = 0;
        const std::string bytes = dict_.export_bytes(f, pack, &n);
        std::ofstream o(path.toStdString(), std::ios::binary);
        o << bytes;
        status_->setText(o ? QString("%1 語を書き出しました").arg(n) : QString("書き出せませんでした"));
    }
};

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("shunti-ime-dict");
    QApplication::setDesktopFileName("shunti-ime-dict");
    DictWindow w;
    w.show();
    // 試験用: SHUNTI_DICT_SHOT=画像のパス で、開いた画面を画像に撮って終わる (画面なしの環境で見た目を確かめる)
    if (const char* shot = getenv("SHUNTI_DICT_SHOT")) {
        app.processEvents();
        return w.grab().save(QString::fromLocal8Bit(shot)) ? 0 : 1;
    }
    return app.exec();
}
