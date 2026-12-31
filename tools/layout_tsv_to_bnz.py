"""shunti IME の古いキー配列の表 (layouts/*.tsv) を、紅皿の配列定義ファイル (.bnz) と
Google 日本語入力のローマ字テーブル (.txt) に書き直す (2027-01-01)。

使い方: python tools/layout_tsv_to_bnz.py <in.tsv> <out_dir>
  out_dir/<名前>.bnz と、ローマ字の配列なら out_dir/<名前>.txt を書く。
  書けない行 (面の同じ所に 2 つ入るなど) があれば止まる。読み直して元と同じになるかは desktop/tests の試験で見る。
"""
import collections
import os
import sys

ROWS = [
    "1 2 3 4 5 6 7 8 9 0 - = yen".split(),
    "q w e r t y u i o p [ ]".split(),
    "a s d f g h j k l ; ' \\".split(),
    "z x c v b n m , . / ro".split(),
]
POS = {k: (r, c) for r, row in enumerate(ROWS) for c, k in enumerate(row)}
SHIFTS = ("lthumb", "rthumb", "space")
# 同時打鍵の相方は JIS のキートップの字で書く
KEYTOP = {"[": "@", "]": "[", "'": ":", "\\": "]", "ro": "\\", "=": "^"}
CMD = {"bs": "後", "esc": "逃", "enter": "入", "del": "消", "up": "上", "down": "下", "left": "左", "right": "右",
       "home": "家", "end": "終", "pgup": "前", "pgdn": "次"}
SPECIAL = set("無空挿日換変後逃入消上下左右家終前次濁半拗修")
SECTION = {"": "ローマ字シフト無し", "S": "ローマ字小指シフト", "lthumb": "ローマ字左親指シフト",
           "rthumb": "ローマ字右親指シフト", "space": "ローマ字スペースシフト"}


def fail(msg):
    sys.exit("layout_tsv_to_bnz: " + msg)


def quote(text):
    q = "'" if "'" not in text else '"'
    if q in text:
        fail("引用符を含む字: " + text)
    return q + text + q


def encode(v, letter_ok):
    """表の字を配列面の 1 つの値に。letter_ok = 英字 1 字はローマ字として書く (英字の配列・キーの読み替え)"""
    segs, text, i = [], "", 0   # segs: ("t", 字) と ("c", 打鍵の漢字)
    while i < len(v):
        e = v.find("}", i) if v[i] == "{" else -1
        k = v[i + 1:e] if e > 0 else ""
        if e > 0 and k.startswith("p") and len(k) == 2 and k[1].isdigit():
            if v != "{" + k + "}":
                fail("前置シフトのキーに字が付いている: " + v)
            return k[1]
        if e > 0 and k in CMD:
            if text:
                segs.append(("t", text))
                text = ""
            segs.append(("c", CMD[k]))
            i = e + 1
            continue
        text += v[i]
        i += 1
    if text:
        segs.append(("t", text))
    if not segs:
        return "無"
    texts = [x for t, x in segs if t == "t"]
    cmds = "".join(x for t, x in segs if t == "c")
    if len(texts) == 1 and segs[0][0] == "t" and texts[0] in ("\ue000", "\ue001"):
        return ("拗" if texts[0] == "\ue000" else "修") + cmds
    if not texts:
        return cmds
    if len(texts) > 1 or segs[0][0] == "c":   # 字と打鍵が交互: 字を全部引用符で囲む
        return "".join(quote(x) if t == "t" else x for t, x in segs)
    text = texts[0]
    if letter_ok and len(text) == 1 and "a" <= text <= "z" and not cmds:
        return text
    need_quote = (
        any(ord(c) < 0x80 for c in text)
        or all("ａ" <= c <= "ｚ" or "a" <= c <= "z" for c in text)
        or (len(text) == 1 and text in SPECIAL)
        or text[-1] in SPECIAL
        or "\ue000" in text or "\ue001" in text
    )
    return (quote(text) if need_quote else text) + cmds


def main():
    src, out_dir = sys.argv[1], sys.argv[2]
    name = os.path.splitext(os.path.basename(src))[0]
    heads, comments, entries, spellings, keys_section = {}, [], [], [], False
    for line in open(src, encoding="utf-8-sig").read().splitlines():
        if line.startswith("#!"):
            k, _, v = line[2:].strip().partition(" ")
            heads[k] = v
            if k == "keys":
                keys_section = True
            continue
        if line.startswith("#"):
            comments.append(line[1:].strip())
            continue
        if "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        if heads.get("kind") == "romaji" and not keys_section:
            spellings.append((k, v))
        else:
            entries.append((k, v))
    kind = heads.get("kind", "kana")
    letter_ok = kind in ("letters", "romaji")

    # 同時打鍵: よく組に出るキーを相方 (<k>) に、組に出にくいキーを面の上の位置にする
    freq = collections.Counter()
    for k, _ in entries:
        if "+" in k and k != "+":
            for x in k.split("+"):
                if x not in SHIFTS:
                    freq[x] += 1
    planes = collections.OrderedDict()   # (section, prefix, partners) -> {pos: value}

    owner = {}   # (面, 位置) -> 元の行のキー (同じキーの行が 2 回あれば後の行: 読み込みと同じ)

    def free(section, prefix, partners, key, spec):
        o = owner.get((section, prefix, tuple(partners), POS[key]))
        return o is None or o == spec

    def put(section, prefix, partners, key, value, spec):
        if key not in POS:
            fail("4 段に無いキー: " + key)
        if not free(section, prefix, partners, key, spec):
            fail("面の同じ所に 2 つ: %s %s %s %s" % (section, prefix, partners, key))
        owner[(section, prefix, tuple(partners), POS[key])] = spec
        planes.setdefault((section, prefix, tuple(partners)), {})[POS[key]] = value

    for k, v in entries:
        val = encode(v, letter_ok)
        if k.startswith("p") and ">" in k:
            put("", int(k[1:k.index(">")]), [], k[k.index(">") + 1:], val, k)
        elif k.startswith("S-"):
            put("S", 0, [], k[2:], val, k)
        elif "+" in k and k != "+":
            parts = k.split("+")
            th = [x for x in parts if x in SHIFTS]
            chars = [x for x in parts if x not in SHIFTS]
            if len(th) > 1 or not chars:
                fail("書けない同時打鍵: " + k)
            chars.sort(key=lambda x: (-freq[x], x))
            sec = th[0] if th else ""
            spec = "+".join(sorted(parts))
            # 位置は組に出にくいキーから試す。面の同じ所が埋まっていれば別のキーを位置にする
            for pos in reversed(chars):
                partners = [x for x in chars if x != pos]
                if free(sec, 0, partners, pos, spec):
                    break
            for p in partners:
                if p not in KEYTOP and not (len(p) == 1 and p.isalnum() or p in ";,./-"):
                    fail("相方に書けないキー: " + p)
            put(sec, 0, partners, pos, val, spec)
        else:
            put("", 0, [], k, val, k)

    out = ["\ufeff;" + heads.get("name", name)]
    for c in comments:
        out.append(";" + c)
    out += ["", "[配列]", "名称=" + heads.get("name", name)]
    if heads.get("url"):
        out.append("URL=" + heads["url"])
    if heads.get("author"):
        out.append("作者=" + heads["author"])
    if kind == "romaji":
        out.append("種類=ローマ字")
    elif kind == "letters":
        out.append("種類=英字")
    if heads.get("base") == "empty":
        out.append("元のローマ字=使わない")

    def plane_lines(cells):
        return [",".join(cells.get((r, c), "無") for c in range(len(row))) for r, row in enumerate(ROWS)]

    order = ["", "S", "lthumb", "rthumb", "space"]
    for sec in order:
        mine = [(key, cells) for key, cells in planes.items() if key[0] == sec and key[1] == 0]
        if not mine:
            continue
        out += ["", "[" + SECTION[sec] + "]"]
        base = dict(mine).get((sec, 0, ()), {})
        out += plane_lines(base)
        for (s, _, partners), cells in mine:
            if not partners:
                continue
            out += ["", "".join("<" + KEYTOP.get(p, p) + ">" for p in partners)]
            out += plane_lines(cells)
    for (s, pre, partners), cells in planes.items():
        if pre:
            out += ["", "[ローマ字%dプリフィックスシフト]" % pre]
            out += plane_lines(cells)
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, name + ".bnz"), "w", encoding="utf-8", newline="\r\n") as f:
        f.write("\n".join(out) + "\n")
    if spellings:
        with open(os.path.join(out_dir, name + ".txt"), "w", encoding="utf-8", newline="\n") as f:
            for k, v in spellings:
                f.write(k + "\t" + v + "\n")


main()
