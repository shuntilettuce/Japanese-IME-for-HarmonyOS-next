# 同じ読みの語を選び直す表 (kkc_context.bin) の作り方

「教会・協会」「発酵・発光」のような同じ読みの語を、前後の文字列から選び直すための表です。語ごとの決め打ちは無く、Wikipedia 日本語版の文から学びます。
変換のモデルと辞書は変えません。使い方と表の形は `entry/src/main/cpp/context_words.h`、変換に足す所は `engine.cpp` の `prefer_by_context` にあります。

## 作り方

```bash
pip install sudachipy sudachidict_core
g++ -O2 -std=c++17 -I../../entry/src/main/cpp train.cpp -lpthread -o train

# 1. 文を取る (位置は約 4.3GB のダンプの中のバイト位置。どこでもよい)
for o in 200000000 900000000 1450000000 2100000000 2800000000 3300000000 3900000000; do python3 -I extract.py $o > tr_$o; done
# 2. 文の足りない語だけ、ほかの位置から足す
python3 rare.py tr_* > rare.txt
for o in 0 316000000 432000000 548000000 664000000 780000000 1016000000 1132000000; do python3 -I extract.py $o --rare rare.txt > rr_$o; done
# 3. 学ぶ (7000 = 大きさの上限 KB)
./train ../../desktop/data/kkc_context.bin 7000 tr_* rr_*
```

今の表は、2026 年 12 月のダンプの約 230 万文から作りました。ダンプは入れ替わるので、作り直しても同じバイト列にはなりません。

## 測った結果 (標準のモデル、2026-12-28)

| 文 | 表なし | 表あり | 直った | 悪くなった |
|---|---|---|---|---|
| Wikipedia の 1600 文 (学習にも調整にも使っていない) | 991 | 1004 | 18 | 5 |
| AJIMEE-Bench 200 問 (強さを選ぶのに使った) | 151 | 158 | 9 | 2 |
| 前の文に、同じ読みの別の語がある Wikipedia の 200 文 | 97 | 102 | 6 | 1 |
| 前の文に、同じ語がある Wikipedia の 200 文 | 123 | 123 | 0 | 0 |

下の 2 行は、左の文にある語をモデルがまねる誤り (前の行に「教会」があると「サッカー教会の会長」になる) への効きです。強さを選ぶのに使いました。

Wikipedia の文の読みは SudachiPy で付けたので、読みの付け間違いも正解でない方に数えています。

大きさの上限を外すと約 16MB で、効きはもう少し良くなります。悪くなるのは「町・街」「作る・造る」のような書き分けと、手がかりが足りない文です。

## ライセンス

表は Wikipedia から作ったので CC BY-SA 4.0 です ("Wikipedia contributors, Japanese Wikipedia")。このフォルダのコードは MIT です。
