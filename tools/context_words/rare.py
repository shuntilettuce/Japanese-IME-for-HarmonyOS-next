"""extract.py の出力を数えて、文の足りない語の一覧を出す (extract.py --rare に渡す)。同じ読みの語が 2 つ以上あるものだけ。

  python3 rare.py tr0 tr1 … > rare.txt
"""
import collections
import sys

count = collections.Counter()
for path in sys.argv[1:]:
    for line in open(path, encoding='utf8'):
        for x in line.split():
            t = x.rsplit('/', 2)
            if len(t) == 3 and t[2] in ('N', 'V', 'A', 'J', 'D', 's') and len(t[1]) >= 2 and any('一' <= c <= '鿿' for c in t[0]):
                count[t[1], t[0]] += 1
by_reading = collections.defaultdict(list)
for (reading, surface), n in count.items():
    if n >= 12:
        by_reading[reading].append((n, surface))
rare = {s for v in by_reading.values() if len(v) >= 2 and max(v)[0] >= 40 for n, s in v if n < 700 and len(s) >= 2}
print('\n'.join(sorted(rare)))
