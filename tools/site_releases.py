#!/usr/bin/env python3
"""公式サイトの What's new とリリースノートを、GitHub の Release 本文から作る。

サイトを出すワークフロー (.github/workflows/site.yml) が、出す前に呼ぶ:
    python3 tools/site_releases.py releases.json _out
releases.json は GitHub API の /releases の答え (gh api で取る)。
_out/index.html の <!--whats-new--> 〜 <!--/whats-new--> を新しい数件で置き換え、
_out/releases.html (全部の版) を書く。本文は Release のまま載せる (言い回しを変えない)。
"""
import html
import json
import re
import sys
from pathlib import Path

PLATFORMS = [("windows-v", "Windows"), ("linux-v", "Linux"), ("android-v", "Android"), ("harmonyos-v", "HarmonyOS")]
REPO = "https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next"
NEW_COUNT = 4          # トップに出す版の数
NEW_ITEMS = 6          # トップで 1 つの版から見せる項目の数


def platform_of(tag):
    for prefix, name in PLATFORMS:
        if tag.startswith(prefix):
            return name, tag[len(prefix):]
    return None, None


# ---------------------------------------------------------------- Markdown (Release 本文で使っている分だけ)
def inline(s):
    out, pos = [], 0
    for m in re.finditer(r"`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\(([^)\s]+)\)|(https?://[^\s<)）」]+)", s):
        out.append(html.escape(s[pos:m.start()]))
        if m.group(1) is not None:
            out.append("<code>" + html.escape(m.group(1)) + "</code>")
        elif m.group(2) is not None:
            out.append("<strong>" + html.escape(m.group(2)) + "</strong>")
        elif m.group(3) is not None:
            out.append('<a href="%s">%s</a>' % (html.escape(m.group(4), True), html.escape(m.group(3))))
        else:
            u = m.group(5)
            out.append('<a href="%s">%s</a>' % (html.escape(u, True), html.escape(u)))
        pos = m.end()
    out.append(html.escape(s[pos:]))
    return "".join(out)


def render(md, base_level=3):
    """Markdown を HTML に。見出しは ## を h{base_level} にずらす"""
    lines = md.replace("\r\n", "\n").split("\n")
    out, i = [], 0
    stack = []   # 開いているリスト [(字下げ, "ul"/"ol")]

    def close_lists(indent=-1):
        while stack and stack[-1][0] > indent:
            out.append("</li></%s>" % stack.pop()[1])

    while i < len(lines):
        line = lines[i]
        if line.strip().startswith("```"):
            close_lists()
            body = []
            i += 1
            while i < len(lines) and not lines[i].strip().startswith("```"):
                body.append(lines[i])
                i += 1
            out.append("<pre><code>" + html.escape("\n".join(body)) + "</code></pre>")
            i += 1
            continue
        m = re.match(r"(#{1,6})\s+(.*)", line)
        if m:
            close_lists()
            lv = min(6, len(m.group(1)) - 2 + base_level)
            out.append("<h%d>%s</h%d>" % (lv, inline(m.group(2).strip()), lv))
            i += 1
            continue
        if line.strip().startswith("|"):
            close_lists()
            rows = []
            while i < len(lines) and lines[i].strip().startswith("|"):
                cells = [c.strip() for c in lines[i].strip().strip("|").split("|")]
                if not all(re.fullmatch(r":?-+:?", c) for c in cells if c):
                    rows.append(cells)
                i += 1
            if rows:
                t = ['<div class="table-wrap"><table>']
                t.append("<thead><tr>" + "".join("<th>%s</th>" % inline(c) for c in rows[0]) + "</tr></thead><tbody>")
                for r in rows[1:]:
                    t.append("<tr>" + "".join("<td>%s</td>" % inline(c) for c in r) + "</tr>")
                t.append("</tbody></table></div>")
                out.append("".join(t))
            continue
        m = re.match(r"(\s*)([-*]|\d+\.)\s+(.*)", line)
        if m:
            indent = len(m.group(1).expandtabs(4))
            kind = "ol" if m.group(2)[0].isdigit() else "ul"
            if stack and stack[-1][0] == indent:
                out.append("</li>")
            elif stack and stack[-1][0] > indent:
                close_lists(indent)
                if stack:
                    out.append("</li>")
            if not stack or stack[-1][0] < indent:
                out.append("<%s>" % kind)
                stack.append((indent, kind))
            out.append("<li>" + inline(m.group(3)))
            i += 1
            continue
        if not line.strip():
            close_lists()
            i += 1
            continue
        if stack and line.startswith(" "):   # リストの項目の続きの行
            out.append("<br>" + inline(line.strip()))
            i += 1
            continue
        close_lists()
        para = [line.strip()]
        i += 1
        while i < len(lines) and lines[i].strip() and not re.match(r"\s*(#|\||[-*]\s|\d+\.\s|```)", lines[i]):
            para.append(lines[i].strip())
            i += 1
        out.append("<p>" + "<br>".join(inline(p) for p in para) + "</p>")
    close_lists()
    return "\n".join(out)


def clean_body(body):
    """先頭の題名の見出し (Release の題名と同じ) と「導入方法」の節を落とす (導入はサイトのページで案内する)"""
    # 本文に隠した注釈 (更新の確認の画面に出す要約など) はサイトに出さない
    lines = re.sub(r"<!--.*?-->\n?", "", (body or "").replace("\r\n", "\n"), flags=re.S).split("\n")
    while lines and not lines[0].strip():
        lines.pop(0)
    if lines and re.match(r"#{1,2}\s+shunti IME for ", lines[0]):
        lines.pop(0)
    out, skip = [], False
    for l in lines:
        m = re.match(r"(#{1,3})\s+(.*)", l)
        if m:
            skip = m.group(2).strip().startswith("導入方法")
        if not skip:
            out.append(l)
    return "\n".join(out).strip()


def highlights(body, n):
    """トップ用: 最上位の項目を n 個まで。入れ子の項目は親の項目と一緒に出す (Markdown のまま返す)"""
    keep, count, parent = [], 0, False   # parent: 直前の最上位の項目を出した
    for l in body.split("\n"):
        if l.startswith(" ") and re.match(r"\s+([-*]|\d+\.)\s", l):
            if parent:
                keep.append(l)
            continue
        parent = False
        if re.match(r"#{1,6}\s", l):
            if count >= n:
                break
            keep.append(l)
        elif re.match(r"[-*]\s|\d+\.\s", l):
            if count >= n:
                continue
            keep.append(l)
            count += 1
            parent = True
        elif not l.strip():
            keep.append(l)
        elif not l.startswith(" ") and count < n:
            keep.append(l)
    # 中身の無い見出しで終わらせない
    while keep and (not keep[-1].strip() or re.match(r"#{1,6}\s", keep[-1])):
        keep.pop()
    return "\n".join(keep)


def date_ja(iso):
    y, m, d = iso[:10].split("-")
    return "%s年%d月%d日" % (y, int(m), int(d))


def main():
    rels = json.load(open(sys.argv[1], encoding="utf-8"))
    out_dir = Path(sys.argv[2])
    items = []
    for r in rels:
        if r.get("draft"):
            continue
        name, ver = platform_of(r.get("tag_name", ""))
        if not name:
            continue
        items.append({"tag": r["tag_name"], "os": name, "ver": ver, "date": r.get("published_at") or r.get("created_at") or "",
                      "body": clean_body(r.get("body"))})
    items.sort(key=lambda x: x["date"], reverse=True)

    # トップの What's new
    cards = []
    for it in items[:NEW_COUNT]:
        cards.append(
            '<article class="group-row news-row">'
            '<h3 class="row-title">%s <span class="ver">v%s</span></h3>'
            '<p class="news-date"><time datetime="%s">%s</time></p>'
            '<div class="notes">%s</div>'
            '<a class="row-link" href="releases.html#%s">続きを読む</a>'
            "</article>" % (it["os"], html.escape(it["ver"]), it["date"][:10], date_ja(it["date"]),
                            render(highlights(it["body"], NEW_ITEMS), 4), html.escape(it["tag"], True)))
    index = out_dir / "index.html"
    s = index.read_text(encoding="utf-8")
    block = "<!--whats-new-->\n" + "\n".join(cards) + "\n<!--/whats-new-->"
    s, n = re.subn(r"<!--whats-new-->.*?<!--/whats-new-->", lambda _: block, s, flags=re.S)
    if n != 1:
        sys.exit("index.html に <!--whats-new--> がありません")
    index.write_text(s, encoding="utf-8")

    # 全部の版 (releases.html)。ヘッダーとフッターはトップと同じ物を使う
    head = s[: s.index('<main id="main">')]
    foot = s[s.index("</main>") + len("</main>"):]
    head = head.replace("<title>shunti IME — 軽量AI日本語入力</title>", "<title>リリースノート — shunti IME</title>")
    head = re.sub(r'<meta name="description" content="[^"]*">',
                  '<meta name="description" content="shunti IME の各版の新機能と変更点。">', head)
    head = head.replace('content="shunti IME — 軽量AI日本語入力"', 'content="リリースノート — shunti IME"')
    head = re.sub(r'<meta property="og:description" content="[^"]*">',
                  '<meta property="og:description" content="shunti IME の各版の新機能と変更点。">', head)
    head = re.sub(r'(<meta property="og:url" content="[^"]*/)(">)', r'\1releases.html\2', head)
    filt = "".join('<a class="chip" href="#%s">%s</a>' % (n.lower(), n) for _, n in PLATFORMS if any(i["os"] == n for i in items))
    body = ['<main id="main"><div class="wrap">', '<section class="section" aria-labelledby="rn-title">',
            '<h1 id="rn-title" class="page-title">リリースノート</h1>', '<nav class="chips" aria-label="OS">%s</nav>' % filt]
    for _, n in PLATFORMS:
        group = [i for i in items if i["os"] == n]
        if not group:
            continue
        body.append('<h2 class="section-label" id="%s">%s</h2><div class="group">' % (n.lower(), n))
        for it in group:
            body.append(
                '<article class="group-row news-row" id="%s">'
                '<h3 class="row-title">%s <span class="ver">v%s</span></h3>'
                '<p class="news-date"><time datetime="%s">%s</time> · <a href="%s/releases/tag/%s">ダウンロード</a></p>'
                '<div class="notes">%s</div></article>' % (
                    html.escape(it["tag"], True), n, html.escape(it["ver"]), it["date"][:10], date_ja(it["date"]),
                    REPO, html.escape(it["tag"], True), render(it["body"], 4)))
        body.append("</div>")
    body.append("</section></div></main>")
    (out_dir / "releases.html").write_text(head + "\n".join(body) + foot, encoding="utf-8")
    print("whats-new %d / releases %d" % (min(NEW_COUNT, len(items)), len(items)))


if __name__ == "__main__":
    main()
