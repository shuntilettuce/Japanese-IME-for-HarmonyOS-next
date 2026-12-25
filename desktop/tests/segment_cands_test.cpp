// 文節に分けたときの候補 (日付・提案・ユーザー辞書の英字) と、打っている間の一覧が変わらないことの試験。
//   segment_cands_test.exe <kkc_lex.bin> <kkc_model.bin> [作業用のフォルダ]
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../core/composer.h"
#include "../core/datetime.h"
#include "../core/flow.h"
#include "../core/rephrase.h"
#include "../core/store.h"
#include "../core/text.h"

#ifdef _WIN32
#include <windows.h>
#endif

using namespace shunti;
namespace fs = std::filesystem;

static int failures = 0;
static std::string u8(const u16& s) { return to_utf8(s); }

static void expect(const char* name, bool ok, const std::string& detail = "") {
    if (ok) { printf("ok   %s%s\n", name, detail.empty() ? "" : (" (" + detail + ")").c_str()); return; }
    printf("FAIL %s%s\n", name, detail.empty() ? "" : (" (" + detail + ")").c_str());
    failures++;
}

static std::vector<char> slurp(const char* p) {
    std::ifstream f(p, std::ios::binary);
    return std::vector<char>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static void keys(Composer& c, const std::string& seq) {
    u16 s = from_utf8(seq);
    for (size_t i = 0; i < s.size(); i++) {
        KeyEvent ev;
        if (s[i] == u'{') {
            size_t j = s.find(u'}', i);
            std::string name = to_utf8(s.substr(i + 1, j - i - 1));
            i = j;
            if (name.rfind("S-", 0) == 0) { ev.shift = true; name = name.substr(2); }
            struct { const char* n; Key k; } names[] = {
                {"sp", Key::Space}, {"enter", Key::Enter}, {"esc", Key::Escape}, {"bs", Key::Backspace}, {"del", Key::Delete},
                {"left", Key::Left}, {"right", Key::Right}, {"up", Key::Up}, {"down", Key::Down}, {"home", Key::Home},
                {"end", Key::End}, {"tab", Key::Tab}, {"pgdn", Key::PageDown}, {"pgup", Key::PageUp}, {"f6", Key::F6},
                {"f7", Key::F7}, {"f8", Key::F8}, {"f9", Key::F9}, {"f10", Key::F10}, {"henkan", Key::Henkan},
                {"muhenkan", Key::Muhenkan}, {"eisu", Key::Eisu},
            };
            bool found = false;
            for (auto& n : names) if (name == n.n) { ev.key = n.k; found = true; }
            if (!found) { printf("unknown key %s\n", name.c_str()); failures++; }
        } else {
            ev.key = Key::Char;
            ev.ch = s[i];
            ev.shift = s[i] >= u'A' && s[i] <= u'Z';
        }
        c.press(ev);
    }
}

static u16 focused_surface(const View& v) {
    for (auto& sp : v.spans)
        if (sp.kind == SpanKind::Focused) return v.text.substr(size_t(sp.start), size_t(sp.len));
    return u16();
}

static bool has_cand(const View& v, const u16& cand) {
    return std::find(v.cands.begin(), v.cands.end(), cand) != v.cands.end();
}

static u16 note_of(const View& v, const u16& cand) {
    for (size_t i = 0; i < v.cands.size() && i < v.cand_notes.size(); i++)
        if (v.cands[i] == cand) return v.cand_notes[i];
    return u16();
}

static u16 first_cand_with_note(const View& v, const u16& note) {
    for (size_t i = 0; i < v.cands.size() && i < v.cand_notes.size(); i++)
        if (v.cand_notes[i] == note) return v.cands[i];
    return u16();
}

static bool contains_date_in(const View& v, const std::vector<u16>& dates, const u16& suffix, const u16& note = u"日付") {
    for (auto& d : dates) {
        const u16 x = d + suffix;
        if (has_cand(v, x) && note_of(v, x) == note) return true;
    }
    return false;
}

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    if (argc < 3) { printf("usage: segment_cands_test <lex> <model> [workdir]\n"); return 2; }
    fs::path work = argc > 3 ? fs::path(argv[3]) : fs::temp_directory_path() / "shunti_segment_cands_test";
    fs::create_directories(work);
    fs::remove(work / "learned.json");
    fs::remove(work / "userdict.json");

    auto lex = slurp(argv[1]);
    auto model = slurp(argv[2]);
    Converter conv;
    if (!conv.open(lex.data(), lex.size(), model.data(), model.size(), 1)) { printf("engine open failed\n"); return 2; }
    Learning learning(work / "learned.json");
    UserDict dict(work / "userdict.json");

    {   // 打っている間 (文全体) の きょう: 1 位は 今日 のまま、日付の提案が混ざる
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "kyou");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        expect("whole kyou top is 今日", !v.cands.empty() && v.cands[0] == u"今日",
               v.cands.empty() ? "" : u8(v.cands[0]));
        expect("whole kyou has a date note", !first_cand_with_note(v, u"日付").empty());
        expect("whole kyou has predicted date", contains_date_in(v, dates, u16()));
        keys(c, "{esc}");
    }

    {   // きょうの → 空白 → Shift+← で きょう|の に分け、きょう の候補に日付が出る
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "kyouno{sp}{S-left}");
        const View& v = c.view();
        const u16 fs = focused_surface(v);
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        printf("     split: text=[%s] focus=[%s] cands:", u8(v.text).c_str(), u8(fs).c_str());
        for (size_t i = 0; i < v.cands.size() && i < 12; i++) printf(" %s(%s)", u8(v.cands[i]).c_str(), i < v.cand_notes.size() ? u8(v.cand_notes[i]).c_str() : "");
        printf("\n");
        expect("split focus is きょう", v.text == u"今日の" && fs == u"今日");
        expect("split segment keeps current surface first", !v.cands.empty() && v.cands[0] == fs);
        expect("split きょう segment has predicted date", contains_date_in(v, dates, u16()));
        expect("split きょう segment date note is 日付", !first_cand_with_note(v, u"日付").empty());

        // 次の文節 (の) へ移ると日付は出ず、戻ると日付がまた出る
        keys(c, "{right}");
        const View& v2 = c.view();
        expect("right moves focus to の", focused_surface(v2) == u"の");
        expect("の segment has no date note", first_cand_with_note(v2, u"日付").empty());
        keys(c, "{left}");
        const View& v3 = c.view();
        expect("back to きょう restores date note", focused_surface(v3) == u"今日" && contains_date_in(v3, dates, u16()));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // きょうの を 1 文節のまま (付属語 の つき) 変換: 頭 (きょう) の候補に の をつけて出す
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "kyouno{sp}");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        printf("     tail segment: text=[%s] focus=[%s] cands:", u8(v.text).c_str(), u8(focused_surface(v)).c_str());
        for (size_t i = 0; i < v.cands.size() && i < 8; i++) printf(" %s(%s)", u8(v.cands[i]).c_str(), i < v.cand_notes.size() ? u8(v.cand_notes[i]).c_str() : "");
        printf("\n");
        expect("tail segment keeps current surface first", !v.cands.empty() && v.cands[0] == focused_surface(v));
        expect("tail segment has date+tail candidate", contains_date_in(v, dates, u"の"));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // Shift+→ で文節を伸ばして きょうの に戻しても、頭+付属語の日付が出る
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "kyouno{sp}{S-left}{S-right}");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        expect("S-right merges back to 今日の", focused_surface(v) == u"今日の");
        expect("S-right keeps current surface first", !v.cands.empty() && v.cands[0] == u"今日の");
        expect("S-right segment has date+tail candidate", contains_date_in(v, dates, u"の"));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // 文の途中の文節でも (最初から複数文節に分かれた変換で) 日付が出る
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "kyounotenki{sp}");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        printf("     multi: text=[%s] focus=[%s] cands:", u8(v.text).c_str(), u8(focused_surface(v)).c_str());
        for (size_t i = 0; i < v.cands.size() && i < 8; i++) printf(" %s(%s)", u8(v.cands[i]).c_str(), i < v.cand_notes.size() ? u8(v.cand_notes[i]).c_str() : "");
        printf("\n");
        bool ok = contains_date_in(v, dates, u"の") || contains_date_in(v, dates, u16());
        expect("multi-segment first segment has date", ok);
        const u16 first_focus = focused_surface(v);
        keys(c, "{right}");
        expect("multi-segment moves to next", focused_surface(c.view()) != first_focus);
        keys(c, "{left}");
        expect("multi-segment back restores date", contains_date_in(c.view(), dates, u"の") || contains_date_in(c.view(), dates, u16()));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // 数字の読みの候補 (二十・⑳ など) が文節でも、文全体と同じに出る
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "20");
        const View& whole = c.view();
        const auto dates = datetime_predict(u"20", std::time(nullptr));
        std::vector<u16> expected;
        for (auto& d : dates)
            if (has_cand(whole, d)) expected.push_back(d);
        printf("     number whole:");
        for (size_t i = 0; i < whole.cands.size() && i < 10; i++) printf(" %s", u8(whole.cands[i]).c_str());
        printf("\n");
        expect("number whole has a number form", !expected.empty());
        keys(c, "{esc}");
        c.take_commit();

        keys(c, "20no{sp}{S-left}");
        const View& seg = c.view();
        printf("     number seg focus=[%s]:", u8(focused_surface(seg)).c_str());
        for (size_t i = 0; i < seg.cands.size() && i < 10; i++) printf(" %s", u8(seg.cands[i]).c_str());
        printf("\n");
        bool all = !expected.empty();
        for (auto& x : expected) all = all && has_cand(seg, x) && note_of(seg, x) == u"日付";
        expect("number forms on segment match whole input", all);
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // 絵文字・顔文字の提案: 文全体に出る読みなら、同じ読みの文節にも同じ注記で出る
        const std::pair<const char16_t*, const char*> tries[] = {
            {u"ねこ", "neko"}, {u"いぬ", "inu"}, {u"かおもじ", "kaomoji"}, {u"えがお", "egao"}, {u"こころ", "kokoro"}};
        bool tested = false;
        for (auto& [reading, kstr] : tries) {
            Composer whole(&conv, &learning, &dict);
            whole.options.live_commit = false;
            whole.options.private_mode = true;
            keys(whole, kstr);
            const View& wv = whole.view();
            std::vector<std::pair<u16, u16>> wants;
            for (size_t i = 0; i < wv.cands.size() && i < wv.cand_notes.size(); i++)
                if (wv.cand_notes[i] == u"絵文字" || wv.cand_notes[i] == u"顔文字" || wv.cand_notes[i] == u"記号")
                    wants.push_back({wv.cands[i], wv.cand_notes[i]});
            if (wants.empty()) { keys(whole, "{esc}"); whole.take_commit(); continue; }
            printf("     emoji whole %s:", kstr);
            for (auto& x : wants) printf(" %s(%s)", u8(x.first).c_str(), u8(x.second).c_str());
            printf("\n");
            Composer seg(&conv, &learning, &dict);
            seg.options.live_commit = false;
            seg.options.private_mode = true;
            keys(seg, std::string(kstr) + "no{sp}{S-left}");
            const View& sv = seg.view();
            printf("     emoji seg focus=[%s]:", u8(focused_surface(sv)).c_str());
            for (size_t i = 0; i < sv.cands.size() && i < 12; i++) printf(" %s(%s)", u8(sv.cands[i]).c_str(), i < sv.cand_notes.size() ? u8(sv.cand_notes[i]).c_str() : "");
            printf("\n");
            bool all = focused_surface(sv) != u16() && has_cand(sv, wants[0].first) && note_of(sv, wants[0].first) == wants[0].second;
            if (!all) {
                // 読みが文節の読みと違う (例: かおもじ) 場合は、最初の 1 つだけで判定する
                printf("     (whole reading %s, focus %s)\n", u8(u16(reading)).c_str(), u8(focused_surface(sv)).c_str());
            }
            expect("emoji/kaomoji suggestion appears on segment", all);
            tested = true;
            keys(seg, "{esc}{esc}");
            seg.take_commit();
            keys(whole, "{esc}");
            whole.take_commit();
            break;
        }
        expect("found a reading with emoji/kaomoji suggestion", tested);
    }

    {   // ユーザー辞書の英字の語: さくら の文節でも 2 番目に出す
        const std::string err = dict.add(u"", u"Sakura", "noun", "");
        if (!err.empty()) { printf("FAIL dict add Sakura: %s\n", err.c_str()); failures++; }
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        keys(c, "sakurano{sp}{S-left}");
        const View& v = c.view();
        printf("     latin seg focus=[%s] cands:", u8(focused_surface(v)).c_str());
        for (size_t i = 0; i < v.cands.size() && i < 8; i++) printf(" %s", u8(v.cands[i]).c_str());
        printf("\n");
        expect("segment has user-dict latin word", has_cand(v, u"Sakura"));
        expect("segment keeps current surface first with latin word", !v.cands.empty() && v.cands[0] == focused_surface(v));
        keys(c, "{esc}{esc}");
        c.take_commit();
        dict.remove(u"sakura", u"Sakura");
    }

    {   // 提案 (日付) を文節で選んでも学習しない
        Learning l2(work / "learned_seg.json");
        fs::remove(work / "learned_seg.json");
        Learning fresh(work / "learned_seg.json");
        Composer c(&conv, &fresh, &dict);
        c.options.live_commit = false;
        keys(c, "kyouno{sp}{S-left}");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        int pick = -1;
        for (size_t i = 0; i < v.cands.size() && i < v.cand_notes.size(); i++)
            if (v.cand_notes[i] == u"日付" && v.cands[i] != focused_surface(v)) { pick = int(i); break; }
        expect("split segment has a pickable date suggestion", pick >= 0);
        if (pick >= 0) {
            const u16 chosen = v.cands[size_t(pick)];
            c.select_candidate(pick);
            keys(c, "{enter}");
            const u16 committed = c.take_commit();
            const bool counted = std::find_if(fresh.counts(u"きょう").begin(), fresh.counts(u"きょう").end(),
                                              [&](const auto& kv) { return kv.first == chosen && kv.second != 0; }) != fresh.counts(u"きょう").end();
            printf("     picked suggestion: %s -> commit [%s]\n", u8(chosen).c_str(), u8(committed).c_str());
            expect("picked date suggestion is not learned", !counted);
            expect("picked date suggestion commits with tail", committed.find(chosen) == 0 && committed.size() > chosen.size());
        }
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // 再変換でも文節の候補に日付が出る
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        expect("start_reconvert succeeds", c.start_reconvert(u"きょう"));
        keys(c, "{down}");
        const View& v = c.view();
        const auto dates = datetime_predict(u"きょう", std::time(nullptr));
        expect("reconvert segment has date", contains_date_in(v, dates, u16()));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    {   // 英字とかなの混ざった文 (Core の eisu 試験と同じ): 空白で 1 位が変わらない
        Composer c(&conv, &learning, &dict);
        c.options.live_commit = false;
        c.options.private_mode = true;
        c.options.caps_alpha = false;
        keys(c, "G{eisu}itHub{eisu}wo");
        printf("     eisu live top=%s\n", c.view().cands.empty() ? "-" : u8(c.view().cands[0]).c_str());
        keys(c, "{sp}");
        const View& v = c.view();
        printf("     eisu convert focus=[%s] cands:", u8(focused_surface(v)).c_str());
        for (size_t i = 0; i < v.cands.size() && i < 6; i++) printf(" %s", u8(v.cands[i]).c_str());
        printf("\n");
        expect("eisu conversion top is GitHubを", !v.cands.empty() && v.cands[0] == u"GitHubを",
               v.cands.empty() ? "" : u8(v.cands[0]));
        keys(c, "{esc}{esc}");
        c.take_commit();
    }

    printf(failures ? "\n%d FAILED\n" : "\nall ok\n", failures);
    return failures ? 1 : 0;
}
