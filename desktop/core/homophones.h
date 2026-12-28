// 取り違えやすい同じ読みの語を、前後の語を手がかりに選び直す表 (kkc_homophones.tsv)。12/29 #109 の案を IME 側の表に作り直した。
// モデルの答えの 1 位の文に「元の語」があり、手がかりの語が近くにあって、除外の語がどれも無いときだけ「先の語」に替える。
// 元の文は 2 位に残す。語の組・手がかり・除外は表に行を足すだけで増やせる。
//
// 表の形 (UTF-8・タブ区切り・# から行末は注釈):
//   >	元の語	先の語          規則の始まり (例: >	構成	校正)
//   前	語 語 …                 元の語の直前がこれで終わる (原稿を・推敲・)
//   後	語 語 …                 元の語の直後がこれで始まる (を頼・ミス)
//   近く	語 語 …              前後 (前 40 字・後ろ 24 字) のどこかにある
//   除外前	語 語 …              直前がこれで終わるなら替えない (再・ページ → 再構成・ページ構成)
//   除外後	語 語 …              直後がこれで始まるなら替えない (要素・を考 → 構成要素・構成を考える)
//   除外近く	語 語 …           前後のどこかにあれば替えない (番組・システム)
// 元の語と先の語は同じ字数にする (語の区切りを変えずに替えるため)。語は空白で区切る。規則は上から順に当て、替えた文を次の規則が見る
#pragma once
#include <string>
#include <vector>

#include "text.h"

namespace shunti {

class Homophones {
public:
    struct Rule {
        u16 from, to;
        std::vector<u16> pre, post, around, no_pre, no_post, no_around;
    };

    // 読めた規則の数を返す
    int load(const std::string& tsv) {
        rules_.clear();
        size_t i = 0;
        while (i < tsv.size()) {
            size_t j = tsv.find('\n', i);
            if (j == std::string::npos) j = tsv.size();
            std::string line = tsv.substr(i, j - i);
            i = j + 1;
            if (size_t h = line.find('#'); h != std::string::npos) line.resize(h);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            const size_t tab = line.find('\t');
            if (tab == std::string::npos) continue;
            const std::string key = line.substr(0, tab);
            const std::vector<u16> words = split(from_utf8(line.substr(tab + 1)));
            if (key == ">") {
                if (words.size() == 2 && !words[0].empty() && words[0] != words[1] && words[0].size() == words[1].size())   // 同じ長さだけ (語の区切りをそのまま使うため)
                    rules_.push_back({words[0], words[1], {}, {}, {}, {}, {}, {}});
                continue;
            }
            if (rules_.empty()) continue;
            Rule& r = rules_.back();
            std::vector<u16>* to = key == "前" ? &r.pre : key == "後" ? &r.post : key == "近く" ? &r.around
                                 : key == "除外前" ? &r.no_pre : key == "除外後" ? &r.no_post : key == "除外近く" ? &r.no_around : nullptr;
            if (to) to->insert(to->end(), words.begin(), words.end());
        }
        return int(rules_.size());
    }

    bool empty() const { return rules_.empty(); }

    // 文 s (左の文脈 ctx の続き) を直した文を返す。直す所が無ければ s のまま
    u16 apply(const u16& ctx, const u16& s) const {
        u16 out = s;
        for (const Rule& r : rules_) {
            size_t at = 0;
            while ((at = out.find(r.from, at)) != u16::npos) {
                const u16 pre = tail(ctx + out.substr(0, at), 40), post = out.substr(at + r.from.size(), 24);
                if (fits(r, pre, post)) {
                    out.replace(at, r.from.size(), r.to);
                    at += r.to.size();
                } else {
                    at += r.from.size();
                }
            }
        }
        return out;
    }

private:
    std::vector<Rule> rules_;

    static std::vector<u16> split(const u16& s) {
        std::vector<u16> out;
        u16 w;
        for (char16_t c : s) {
            if (c == u' ' || c == u'\t' || c == u'\u3000') { if (!w.empty()) out.push_back(w); w.clear(); }
            else w += c;
        }
        if (!w.empty()) out.push_back(w);
        return out;
    }
    static u16 tail(const u16& s, size_t n) { return s.size() > n ? s.substr(s.size() - n) : s; }
    static bool ends(const u16& s, const u16& t) { return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0; }
    static bool starts(const u16& s, const u16& t) { return s.compare(0, t.size(), t) == 0; }
    static bool any_end(const std::vector<u16>& l, const u16& s) { for (auto& t : l) if (ends(s, t)) return true; return false; }
    static bool any_start(const std::vector<u16>& l, const u16& s) { for (auto& t : l) if (starts(s, t)) return true; return false; }
    static bool any_in(const std::vector<u16>& l, const u16& a, const u16& b) {
        for (auto& t : l) if (a.find(t) != u16::npos || b.find(t) != u16::npos) return true;
        return false;
    }
    static bool fits(const Rule& r, const u16& pre, const u16& post) {
        if (any_end(r.no_pre, pre) || any_start(r.no_post, post) || any_in(r.no_around, pre, post)) return false;
        return any_end(r.pre, pre) || any_start(r.post, post) || any_in(r.around, pre, post);
    }
};

}  // namespace shunti
