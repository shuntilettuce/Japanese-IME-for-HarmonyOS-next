# 同じ読みの語を選び直す表 (kkc_context.bin) の作り方

「教会・協会」「発酵・発光」のような同じ読みの語を、前後の文字列から選び直すための表です。語ごとの決め打ちは無く、FineWeb-2 の日本語 (ウェブの文章) から学びます。
変換のモデルと辞書は変えません。使い方と表の形は `entry/src/main/cpp/context_words.h`、変換に足す所は `engine.cpp` の `prefer_by_context` にあります。

## 作り方

```bash
pip install pyarrow sudachipy sudachidict_core
g++ -O2 -std=c++17 -I../../entry/src/main/cpp train.cpp -lpthread -o train

# 1. 文を取る (ファイルの番号と、その中の場所。どこでもよい)
for i in $(seq 0 11); do python3 -I extract.py $((i*3)) $((i*170+5)) > tr_$i; done
# 2. 文の足りない語だけ、ほかの場所から足す
python3 rare.py tr_* > rare.txt
for i in $(seq 0 15); do python3 -I extract.py $((i*2+1)) $((i*160+20)) --groups 40 --rare rare.txt --each 250 > rr_$i; done
# 3. 学ぶ (7000 = 大きさの上限 KB)
./train ../../desktop/data/kkc_context.bin 7000 tr_* rr_*
```

今の表は約 580 万文から作りました。

## 測った結果 (標準のモデル、2026-12-29)

どの文も学習には使っていません。読みは SudachiPy で付けたので、読みの付け間違いも正解でない方に数えています。「前の表」は Wikipedia から作っていたものです。

| 文 | 表なし | 前の表 | 今の表 | 今の表で直った | 今の表で悪くなった |
|---|---|---|---|---|---|
| AJIMEE-Bench 200 問 | 151 | 158 | 157 | 6 | 0 |
| Wikipedia の 2400 文 | 1331 | 1353 | 1347 | 24 | 8 |
| FineWeb-2 の 2400 文 | 1263 | 1268 | 1275 | 25 | 13 |

悪くなるのは「体・身体」「早め・早目」のような書き分けと、手がかりが足りない文です。

## ライセンス

表とこのフォルダのコードは MIT です。元の FineWeb-2 は ODC-By 1.0 なので、使ったことを `DATA_SOURCES.md` と Windows 版の `LICENSE.txt` に書いています。
