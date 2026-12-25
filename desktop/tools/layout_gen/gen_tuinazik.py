# TUINAZIK (AZIK を基にした拡張ローマ字) の表 (desktop/layouts/tuinazik.tsv) を TuinazooKey の表から作る
#   python -I gen_tuinazik.py [romaji_tables.tsv] [出力]
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, '.oc_ref', 'romaji_tables.tsv')
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'desktop', 'layouts', 'tuinazik.tsv')

TOKEN = re.compile(r'\{[^}]*\}')
# 出力にキャラクター名を含む略語のキー (表に入れない)
NO_CHARACTER = {'tg;', 'tg[', 'tg]', 'tg_'}

# 打鍵できるキーはキーボードから来る半角の字だけ (日本語キーボードの ¥ を含む)。全角のキーは打てない
def key_ok(k):
    return bool(k) and all(0x21 <= ord(c) <= 0x7e or ord(c) == 0xa5 for c in k)


def rows(path, section=None):
    out = []
    in_section = section is None
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\r\n')
        if section is not None:
            if line == section:
                in_section = True
                continue
            if in_section and line.startswith('#'):
                break
            if not in_section:
                continue
        if not line or line.startswith('#'):
            continue
        if '\t' not in line:
            raise SystemExit(f'{path}:{n}: キーと字の間にタブがない')
        out.append(tuple(line.split('\t', 1)))
    return out


def main():
    sec = rows(SRC, '#tuinazik')
    table = {}
    dropped = {'token': [], 'key': [], 'character': []}
    conflicts = []
    for k, v in sec:
        if TOKEN.search(k) or TOKEN.search(v):
            dropped['token'].append((k, v))
            continue
        if not key_ok(k):
            dropped['key'].append((k, v))
            continue
        if k in NO_CHARACTER:
            dropped['character'].append((k, v))
            continue
        if not v:
            raise SystemExit(f'romaji_tables: {k!r} の出力が空')
        if k in table and table[k] != v:
            conflicts.append((k, table[k], v))
        table[k] = v
    if not table:
        raise SystemExit('綴りがない')
    head = [
        '#! name TUINAZIK',
        '#! kind romaji',
        '#! author 如月ついな (with 大辺璃 紗季)',
        '#! url https://kisaragi-an.com/tuinazik.html',
        '# AZIK (木村清) を基にした拡張ローマ字。TuinazooKey (MIT License) の表から作る',
        '# TuinazooKey の romaji_tables.tsv の #tuinazik から生成 (desktop/tools/layout_gen/gen_tuinazik.py)',
        '# 打てない全角のキー・azooKey の書き方 ({any character}・{composition-separator})・キャラクター名を含む略語のキーは入れない',
    ]
    with open(OUT, 'w', encoding='utf-8', newline='\n') as w:
        w.write('\n'.join(head) + '\n')
        for k in sorted(table, key=lambda s: (len(s), s)):
            w.write(f'{k}\t{table[k]}\n')
    print('romaji_tables rows', len(sec))
    for why in ('token', 'key', 'character'):
        if dropped[why]:
            print(f'dropped {why}: {len(dropped[why])}')
    print('dropped token:', dropped['token'])
    print('dropped character keys:', sorted({k for k, _ in dropped['character']}))
    print('conflicts:', conflicts)
    print('written', OUT, len(table), 'entries')


main()
