"""Wikipedia 日本語版のダンプの一部から文を取り、SudachiPy で語に分けて「表記/読み/品詞」を空白で並べた行にする。

  python3 -I extract.py <位置> [--mb 110] [--rare rare.txt] > tr0

<位置> は multistream のダンプの中のバイト位置。そこから --mb の分だけ取る (全部で約 4.3GB)。
--rare を付けると、その一覧にある語を含む文だけにする (同じ語は 120 文まで)。必要: pip install sudachipy sudachidict_core
"""
import argparse
import bz2
import collections
import re
import subprocess

from sudachipy import Dictionary, SplitMode

URL = 'https://dumps.wikimedia.org/jawiki/latest/jawiki-latest-pages-articles-multistream.xml.bz2'
POS = {'名詞': 'N', '動詞': 'V', '形容詞': 'A', '形状詞': 'J', '副詞': 'D', '助詞': 'p', '助動詞': 'x', '接頭辞': 'h', '接尾辞': 's',
       '補助記号': '.', '代名詞': 'R'}


def hira(s):
    return ''.join(chr(ord(c) - 0x60) if 'ァ' <= c <= 'ヶ' else c for c in s)


def lines(offset, mb):
    data = subprocess.run(['curl', '-sf', '-r', f'{offset}-{offset + mb * 2**20}', URL], capture_output=True, check=True).stdout
    starts = [m.start() for m in re.finditer(rb'BZh91AY&SY', data)]
    for a, b in zip(starts, starts[1:]):
        try:
            yield from bz2.decompress(data[a:b]).split(b'\n')
        except (OSError, ValueError):   # 圧縮の頭に見えただけの所
            pass


def sentences(raw):
    for line in raw:
        if len(line) < 40 or line[:1] in b'<|{!=*#;:&[ ':   # 表・箇条書き・見出しは使わない
            continue
        s = line.decode('utf8', 'ignore')
        s = re.sub(r'&lt;ref.*?(/ref&gt;|/&gt;)', '', s)
        s = re.sub(r'\{\{[^{}]*\}\}', '', s)
        s = re.sub(r'\[\[(?:[^|\]]*\|)?([^\]]*)\]\]', r'\1', s).replace("'''", '').replace("''", '')
        s = re.sub(r'（[^）]*）', '', s)
        for t in re.findall(r'[^。\n]*。', s):
            if 10 <= len(t) <= 70 and not re.search(r'[A-Za-z0-9０-９&{}\[\]=<>|「」『』（）()]', t):
                yield t


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('offset', type=int)
    ap.add_argument('--mb', type=int, default=110)
    ap.add_argument('--rare')
    a = ap.parse_args()
    rare = None
    if a.rare:
        words = sorted(open(a.rare, encoding='utf8').read().split(), key=len, reverse=True)
        rare = re.compile('(?=(' + '|'.join(map(re.escape, words)) + '))')
    count = collections.Counter()
    tok, seen = Dictionary().tokenizer(), set()
    for s in sentences(lines(a.offset, a.mb)):
        if s in seen:
            continue
        if rare:
            hit = {w for w in rare.findall(s) if count[w] < 120}
            if not hit:
                continue
            count.update(hit)
        seen.add(s)
        print(' '.join(f'{m.surface()}/{hira(m.reading_form())}/{POS.get(m.part_of_speech()[0], "o")}'
                       for m in tok.tokenize(s, SplitMode.A) if m.surface().strip()))


if __name__ == '__main__':
    main()
