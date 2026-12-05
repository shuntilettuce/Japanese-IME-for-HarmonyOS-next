#include "rephrase.h"

#include <sstream>

namespace shunti {

static std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> out;
    size_t a = 0;
    while (true) {
        size_t b = s.find(d, a);
        out.push_back(s.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

int Synonyms::load(const std::string& tsv) {
    groups_.clear();
    index_.clear();
    std::istringstream in(tsv);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const int g = int(groups_.size());
        std::vector<Item> items;
        int lex = 0;
        for (auto& t : split(line, '\t')) {
            if (t.empty()) continue;
            const bool key = t[0] != '!';
            auto forms = split(key ? t : t.substr(1), '=');
            if (forms.empty() || forms[0].empty()) continue;
            items.push_back({from_utf8(forms[0]), lex});
            if (key)
                for (auto& f : forms)
                    if (!f.empty()) index_[from_utf8(f)].push_back({g, lex});
            lex++;
        }
        if (items.size() >= 2) groups_.push_back(std::move(items));
        else
            for (auto& kv : index_)   // 使わないグループを指した索引を外す (めったに無い)
                for (size_t i = kv.second.size(); i-- > 0;)
                    if (kv.second[i].first == g) kv.second.erase(kv.second.begin() + long(i));
    }
    return int(groups_.size());
}

std::vector<u16> Synonyms::lookup(const u16& w, size_t max) const {
    std::vector<u16> out;
    auto it = index_.find(w);
    if (it == index_.end()) return out;
    for (auto& [g, lex] : it->second) {
        for (auto& item : groups_[size_t(g)]) {
            if (out.size() >= max) return out;
            if (item.lex == lex || item.rep == w) continue;
            bool dup = false;
            for (auto& x : out) dup = dup || x == item.rep;
            if (!dup) out.push_back(item.rep);
        }
    }
    return out;
}

int Proofreader::load(const std::string& tsv) {
    rules_.clear();
    std::istringstream in(tsv);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto f = split(line, '\t');
        if (f.size() < 3 || f[0].empty() || f[0] == f[1]) continue;
        rules_.push_back({from_utf8(f[0]), from_utf8(f[1]), from_utf8(f[2])});
    }
    return int(rules_.size());
}

std::vector<Proofreader::Fix> Proofreader::check(const u16& s, size_t max) const {
    std::vector<Fix> out;
    for (auto& r : rules_) {
        if (out.size() >= max) break;
        size_t at = s.find(r.bad);
        if (at == u16::npos) continue;
        u16 t = s;
        while (at != u16::npos) {   // 同じ誤りが文に 2 つあれば両方直す
            t.replace(at, r.bad.size(), r.good);
            at = t.find(r.bad, at + r.good.size());
        }
        bool dup = false;
        for (auto& x : out) dup = dup || x.text == t;
        if (!dup) out.push_back({t, r.reason});
    }
    return out;
}

}  // namespace shunti
