"""FineWeb-2 (日本語) の一部から文を取り、SudachiPy で語に分けて「表記/読み/品詞」を空白で並べた行にする。

  python3 -I extract.py <ファイルの番号> <行のまとまりの番号> [--groups 20] [--rare rare.txt] > tr0

FineWeb-2 の日本語は約 5GB の Parquet に分かれている。<ファイルの番号> の中の <行のまとまりの番号> から --groups 個だけを、必要な所だけ読む。
--rare を付けると、その一覧にある語を含む文だけにする (同じ語は --each 文まで)。必要: pip install pyarrow sudachipy sudachidict_core
"""
import argparse
import collections
import io
import re
import subprocess

import pyarrow.parquet as pq
from sudachipy import Dictionary, SplitMode

URL = 'https://huggingface.co/datasets/HuggingFaceFW/fineweb-2/resolve/main/data/jpn_Jpan/train/000_%05d.parquet'
POS = {'名詞': 'N', '動詞': 'V', '形容詞': 'A', '形状詞': 'J', '副詞': 'D', '助詞': 'p', '助動詞': 'x', '接頭辞': 'h', '接尾辞': 's',
       '補助記号': '.', '代名詞': 'R'}


def hira(s):
    return ''.join(chr(ord(c) - 0x60) if 'ァ' <= c <= 'ヶ' else c for c in s)


class Remote(io.RawIOBase):
    """ファイルの要る所だけを取る"""
    def __init__(self, url):
        self.url, self.at = url, 0
        head = subprocess.run(['curl', '-sfL', '--retry', '4', '-r', '0-0', '-D', '-', '-o', '/dev/null', url], capture_output=True, check=True).stdout
        self.size = int(re.findall(rb'(?i)content-range: bytes 0-0/(\d+)', head)[-1])

    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.at

    def seek(self, n, whence=0):
        self.at = n + (0, self.at, self.size)[whence]
        return self.at

    def read(self, n=-1):
        n = self.size - self.at if n is None or n < 0 else min(n, self.size - self.at)
        if n <= 0:
            return b''
        data = subprocess.run(['curl', '-sfL', '--retry', '4', '-r', f'{self.at}-{self.at + n - 1}', self.url], capture_output=True, check=True).stdout
        self.at += len(data)
        return data


def sentences(texts):
    for text in texts:
        for line in text.split('\n'):
            if len(line) < 20:   # 見出し・箇条書き・メニューは使わない
                continue
            for t in re.findall(r'[^。\n]*。', line):
                if 10 <= len(t) <= 70 and not re.search(r'[A-Za-z0-9０-９&{}\[\]=<>|「」『』（）()【】♪★☆…]|https?:', t) and re.search(r'[ぁ-ん]', t):
                    yield t.strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('file', type=int)
    ap.add_argument('group', type=int)
    ap.add_argument('--groups', type=int, default=20)
    ap.add_argument('--rare')
    ap.add_argument('--each', type=int, default=120)
    a = ap.parse_args()
    rare = None
    if a.rare:
        rare = set(open(a.rare, encoding='utf8').read().split())
        sizes = sorted({len(w) for w in rare})
    count = collections.Counter()
    tok, seen = Dictionary().tokenizer(), set()
    f = pq.ParquetFile(Remote(URL % a.file))
    for g in range(a.group, min(a.group + a.groups, f.num_row_groups)):
        for s in sentences(f.read_row_group(g, columns=['text'])['text'].to_pylist()):
            if s in seen:   # 同じ文 (ページの決まり文句) は 1 回だけ
                continue
            if rare:
                hit = {w for n in sizes for w in (s[i:i + n] for i in range(len(s) - n + 1)) if w in rare and count[w] < a.each}
                if not hit:
                    continue
                count.update(hit)
            seen.add(s)
            print(' '.join(f'{m.surface()}/{hira(m.reading_form())}/{POS.get(m.part_of_speech()[0], "o")}'
                           for m in tok.tokenize(s, SplitMode.A) if m.surface().strip()))


if __name__ == '__main__':
    main()
