// 常駐のプロセス (shunti_host.exe) につないで打ってみる確かめ (12/06)。dist_debug に置いて動かす。
// 学習を書かないように、先に SHUNTI_IME_DATA_DIR を付けて起動した常駐のプロセスにつなぐ (run_host_test.ps1)
#include <windows.h>

#include <chrono>
#include <cstdio>

#include "../windows/composer_api.h"

using namespace shunti;
using namespace shunti::win;

static std::string u8(const u16& s) { return to_utf8(s); }

int main() {
    SetConsoleOutputCP(CP_UTF8);
    auto c = make_composer("host_test.exe");
    printf("remote %d\n", int(c->remote()));
    if (!c->remote()) return 1;
    c->options.private_mode = true;
    c->options.live = true;
    c->left_ctx = [] { return u16(); };
    c->set_romaji(false, false, {});
    int fails = 0;
    double worst = 0, total = 0;
    const char* typed = "kyouhaiitenkidesune";
    for (const char* p = typed; *p; p++) {
        KeyEvent ev;
        ev.key = Key::Char;
        ev.ch = char16_t(*p);
        const auto t0 = std::chrono::steady_clock::now();
        c->press(ev);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        total += ms;
        if (p != typed && ms > worst) worst = ms;
    }
    printf("live [%s] composing %d  1 打の最大 %.1f ms (1 打目を除く)・計 %.0f ms\n", u8(c->view().text).c_str(), int(c->composing()), worst, total);
    KeyEvent sp;
    sp.key = Key::Space;
    c->press(sp);
    printf("space: converting %d cands %zu [%s]\n", int(c->converting()), c->view().cands.size(), u8(c->view().text).c_str());
    if (!c->converting() || c->view().cands.empty()) fails++;
    KeyEvent en;
    en.key = Key::Enter;
    c->press(en);
    const u16 commit = c->take_commit();
    printf("commit [%s] composing %d\n", u8(commit).c_str(), int(c->composing()));
    if (commit.empty() || c->composing()) fails++;
    const u16 rd = c->reading_of(u"トウキョウ");   // 漢字は直前に確定した文だけ答える (Composer::reading_of)
    printf("reading_of トウキョウ [%s]\n", u8(rd).c_str());
    if (rd != u"とうきょう") fails++;
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails;
}
