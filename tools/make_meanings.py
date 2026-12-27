"""
変換中の候補に添える「意味」の表 (desktop/data/kkc_meanings.tsv) を作る。

  python tools/make_meanings.py --wiktionary kaikki.org-dictionary-日本語.jsonl --usage usage_dict.txt

元のデータ (どちらもこのリポジトリには入れない。出どころと利用条件は DATA_SOURCES.md):
  --wiktionary  日本語版ウィクショナリーを wiktextract で読める形にしたもの (CC BY-SA 4.0)
                https://kaikki.org/jawiktionary/日本語/ の一番下の JSONL
  --usage       同音異義語の使い分けの辞書 (BSD 3-Clause)
                https://github.com/hiroyuki-komatsu/japanese-usage-dictionary の usage_dict.txt

出力は UTF-8・LF の TSV で、表記のバイト順に並べる (IME は全部を読み込まず、二分探索で引く)。
  表記<TAB>読み (「,」区切り。分からなければ空)<TAB>意味 (改行は \\n。「=あう」は、かなの見出し「あう」の意味を使う)
同じ表記に行がいくつかあるときは、先の行を優先する (使い分けの辞書 → ウィクショナリー)。
"""
import argparse
import json
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MAX_SENSES = 3
MAX_CHARS = 90
KANJI = re.compile('[々〆一-鿿㐀-䶿]')
KATAKANA = re.compile('[ァ-ヺ]')
HIRAGANA_ONLY = re.compile('[ぁ-ゖー]+')
# 仕事や学校の画面に突然出ると困る語義は載せない
SKIP_TAGS = {'offensive', 'vulgar'}
SKIP_TEXT = re.compile('性交|性行為|口淫|性器|陰茎|陰部|自慰|射精|売春|娼婦|手淫|肛門性')
SEE_ALSO = re.compile('^(（[^）]*）)?[:：]?詳細は.*参照|^「[^」]*」(を|も)?参照。?$|^「[^」]*」の(連用形|未然形|連体形|終止形|仮定形|命令形|活用形).*$|^(（[^）]*）)+$')


# 語義の番号。「1. 」は空白の所で改行されて番号だけの行ができるので、丸数字を付ける
NUMBERS = '①②③④⑤⑥⑦⑧⑨'


def hira(s):
    return ''.join(chr(ord(c) - 0x60) if 'ァ' <= c <= 'ヶ' else c for c in s)


def clean(s):
    s = re.sub(r'\s+', ' ', s).strip().replace('\\', '＼')
    return s if len(s) <= MAX_CHARS else s[:MAX_CHARS - 1] + '…'


def usable(word):
    if not word or word[0] <= '#' or any(c in word for c in '\t\n ') or len(word) > 20:
        return False
    return bool(KANJI.search(word) or KATAKANA.search(word) or (HIRAGANA_ONLY.fullmatch(word) and len(word) >= 3))


def read_usage(path):
    rows = []
    for line in open(path, encoding='utf-8'):
        p = line.rstrip('\n').split('\t')
        if len(p) == 4 and not line.startswith('#') and p[3]:
            text = re.sub(r'(^|\\n)([1-9])\. ?', lambda m: m[1] + NUMBERS[int(m[2]) - 1], p[3].strip())   # 改行ははじめから \n と書いてある
            rows.append((p[1], [p[0]], text))
    return rows


def read_wiktionary(path):
    entries, links = [], []
    for line in open(path, encoding='utf-8'):
        o = json.loads(line)
        word, pos = o['word'], o.get('pos')
        readings = []
        for f in o.get('forms', []):
            if 'transliteration' in f.get('tags', []):
                r = hira(re.sub(r'[\s・\-‐]', '', f['form']))
                if HIRAGANA_ONLY.fullmatch(r) and r not in readings:
                    readings.append(r)
        texts = []
        for s in o.get('senses', []):
            targets = [t['word'] for k in ('form_of', 'alt_of') for t in s.get(k, [])]
            if targets:
                links.append((word, readings, targets[0]))
                continue
            if pos == 'character' or SKIP_TAGS & set(s.get('tags', [])):   # character = 漢字 1 字の字の説明
                continue
            g = next((g for g in reversed(s.get('glosses', [])) if not SEE_ALSO.match(g)), '')
            g = clean(g)
            if g and not SKIP_TEXT.search(g) and g not in texts:
                texts.append(g)
        if texts:
            # サ変動詞 (忖度する) は名詞の項の後ろにまとめて書かれているので、名詞があればそちらだけにする
            canonical = [f['form'] for f in o.get('forms', []) if 'canonical' in f.get('tags', [])]
            suru = pos == 'verb' and any(c == word + 'する' for c in canonical)
            if suru:
                readings = [r[:-2] if r.endswith('する') else r for r in readings]
            entries.append((word, readings, texts, suru))
    nouns = {e[0] for e in entries if not e[3]}
    rows = []
    for word, readings, texts, suru in entries:
        if suru and word in nouns:
            continue
        texts = texts[:MAX_SENSES]
        rows.append((word, readings, texts[0] if len(texts) == 1 else '\\n'.join(NUMBERS[i] + t for i, t in enumerate(texts))))
    return rows, links


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--wiktionary', required=True)
    ap.add_argument('--usage', required=True)
    ap.add_argument('--out', default=os.path.join(ROOT, 'desktop', 'data', 'kkc_meanings.tsv'))
    a = ap.parse_args()
    usage = read_usage(a.usage)
    wikt, links = read_wiktionary(a.wiktionary)
    rows = [r for r in usage + wikt if usable(r[0])]
    heads = {r[0] for r in rows}
    rows += [(w, r or ([t] if HIRAGANA_ONLY.fullmatch(t) else []), '=' + t)
             for w, r, t in links if usable(w) and t in heads and t != w and HIRAGANA_ONLY.fullmatch(t)]
    # かなの見出しが短くて (2 字以下) 単独では引かないものも、漢字の表記からは引く
    short = {t for _, _, t in links if t not in heads and HIRAGANA_ONLY.fullmatch(t)}
    short_rows = [r for r in wikt if r[0] in short]
    have = {r[0] for r in short_rows}
    rows += short_rows + [(w, r or [t], '=' + t) for w, r, t in links if usable(w) and t in have and t != w]
    seen, out = set(), []
    for w, r, t in rows:
        if (w, tuple(r), t) not in seen:
            seen.add((w, tuple(r), t))
            out.append((w, r, t))
    out.sort(key=lambda x: x[0].encode('utf-8'))   # 同じ表記の中の順は変わらない
    os.makedirs(os.path.dirname(a.out), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        for w, r, t in out:
            f.write(f'{w}\t{",".join(r)}\t{t}\n')
    print(f'{len(out)} 行・{len({x[0] for x in out})} 語・{os.path.getsize(a.out) / 1e6:.1f} MB')


if __name__ == '__main__':
    main()
