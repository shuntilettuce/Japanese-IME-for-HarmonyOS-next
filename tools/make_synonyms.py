# 言い換えの表 (kkc_synonyms.tsv) を Sudachi 同義語辞書 (synonyms.txt、Apache-2.0) から作る
#   python tools/make_synonyms.py <synonyms.txt> entry/src/main/resources/rawfile/kkc_synonyms.tsv
# 1 行 = 1 グループ。語はタブ区切りで、各語は「代表の表記=異表記=…」。頭に ! が付いた語は候補には出すが、引く元にはしない
# (Sudachi の展開制御 1)。使うのは体言 (1)・同義 (0) の語だけ。略語・略称と、アルファベット表記・誤表記は候補に出さない
# 列: グループ, 体言/用言, 展開制御, 語彙番号, 同義関係, 略語・略称, 表記ゆれ, 分野, 見出し
import collections, sys

src, dst = sys.argv[1], sys.argv[2]
groups = collections.OrderedDict()
for line in open(src, encoding='utf-8'):
    f = line.rstrip('\n').split(',')
    if len(f) < 9 or not f[8]:
        continue
    g, kind, exp, lex, rel, abbr, var, word = f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[8]
    if kind != '1' or rel != '0' or exp == '2':
        continue
    e = groups.setdefault(g, collections.OrderedDict()).setdefault(lex, {'rep': None, 'key': True, 'vars': []})
    if abbr == '0' and var == '0' and e['rep'] is None:
        e['rep'] = word
        e['key'] = exp == '0'
    elif var in ('1', '2') or abbr != '0':
        e['vars'].append(word)   # 引く元にだけ使う (宛先 → 宛て先 のグループ)
n = 0
with open(dst, 'w', encoding='utf-8', newline='\n') as o:
    for g, lexes in groups.items():
        items = []
        for e in lexes.values():
            if e['rep'] is None or len(e['rep']) < 2:
                continue
            items.append(('' if e['key'] else '!') + '='.join([e['rep']] + [v for v in e['vars'] if v != e['rep']]))
        if len(items) >= 2:
            o.write('\t'.join(items) + '\n'); n += 1
print(n, 'グループ')
