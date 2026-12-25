// 追加の辞書 (userdict.d) の試験 (issue #86)。core_test とは別に建てる (build_test.bat から呼ぶ)
#include "../core/store.h"
#include "../core/text.h"
#include <cstdio>
#include <fstream>
#include <filesystem>
#include <thread>
#include <chrono>
using namespace shunti;
namespace fs = std::filesystem;
static int fails = 0;
static void check(bool ok, const char* name) { std::printf("%s %s\n", ok ? "ok  " : "FAIL", name); if (!ok) fails++; }
static void put(const fs::path& p, const char* s) { std::ofstream f(p, std::ios::binary); f << s; }
int main(int argc, char** argv) {
    fs::path work = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "shunti_udtest";
    std::error_code ec;
    fs::remove_all(work, ec);
    fs::create_directories(work / "userdict.d");
    put(work / "userdict.json", "[{\"r\":\"ねこ\",\"w\":\"猫丸\",\"p\":\"noun\"}]");
    put(work / "userdict.d" / "b_geo.json", "[{\"r\":\"ねこ\",\"w\":\"根古\",\"p\":\"place\"},{\"r\":\"ゆかたん\",\"w\":\"Yukatan\",\"p\":\"place\"}]");
    put(work / "userdict.d" / "a_person.json", "[{\"r\":\"のぶなが\",\"w\":\"信長\",\"p\":\"person\"},{\"r\":\"ねこ\",\"w\":\"猫丸\"}]");
    put(work / "userdict.d" / "broken.json", "[{\"r\":");
    put(work / "userdict.d" / "note.txt", "[{\"r\":\"ねこ\",\"w\":\"無視\"}]");
    UserDict d(work / "userdict.json");
    check(d.refresh(), "first refresh reads");
    auto l = d.lookup(u"ねこ");
    check(l.size() == 2 && l[0] == u"猫丸" && l[1] == u"根古", "main first, extras after, duplicates once, only .json");
    check(d.lookup(u"のぶなが").size() == 1, "extra person found");
    check(d.entries().size() == 1, "editable entries are only userdict.json");
    check(d.extra_entries().size() == 4, "extras read in name order, broken file skipped");
    check(d.latin_find(u"yukatan") == u"Yukatan", "extras give latin words");
    size_t forms = d.engine_forms().size();
    check(forms >= 4, "extras go to the engine");
    const std::string before = [&] { std::string s; read_file(work / "userdict.d" / "b_geo.json", s); return s; }();
    d.add(u"いぬ", u"犬丸", "noun", "");
    d.remove(u"ねこ", u"根古");   // 追加の辞書の語は消えない
    std::string after;
    read_file(work / "userdict.d" / "b_geo.json", after);
    check(before == after, "extras are never written");
    check(d.lookup(u"ねこ").size() == 2, "remove does not touch extras");
    check(!d.refresh(), "no change, no reload");
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    fs::remove(work / "userdict.d" / "a_person.json");
    check(d.refresh(), "removed extra file is noticed");
    check(d.lookup(u"のぶなが").empty(), "removed extra words gone");
    fs::remove_all(work / "userdict.d");
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    check(d.refresh() && d.extra_entries().empty(), "no folder = no extras");
    std::printf(fails ? "\n%d failed\n" : "\nall ok\n", fails);
    return fails ? 1 : 0;
}
