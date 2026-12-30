# strings.json の番号と場所

desktop/windows の画面に出る日本語の文言。番号は strings.json と同じ (ファイルに出てくる順)。
文言を直すときは strings.json だけを書き換える。ここは「どの文言がどこで使われているか」の手引き。

| 番号 | 文言 | どこ |
| --- | --- | --- |
| 1 | 名詞 | settings_app.cpp (POS 品詞の一覧) |
| 2 | 短縮よみ | settings_app.cpp (POS) |
| 3 | 顔文字 | settings_app.cpp (POS) |
| 4 | 人名 | settings_app.cpp (POS) |
| 5 | 地名 | settings_app.cpp (POS) |
| 6 | 固有名詞・組織 | settings_app.cpp (POS) |
| 7 | 動詞 (五段: 書く・ググる) | settings_app.cpp (POS) |
| 8 | 動詞 (一段: 食べる) | settings_app.cpp (POS) |
| 9 | 形容詞 (高い・エモい) | settings_app.cpp (POS) |
| 10 | 副詞 | settings_app.cpp (POS) |
| 11 | 感動詞 | settings_app.cpp (POS) |
| 12 | 設定を保存できませんでした。 | settings_app.cpp (save・adv_save) |
| 13 | ユーザー辞書 | settings_app.cpp (メッセージの題・欄の題) |
| 14 | ファイルを開けませんでした。 | settings_app.cpp (import_words) |
| 15 | 語を登録しました。 | settings_app.cpp (import_words) |
| 16 | 登録できなかった行 ( | settings_app.cpp (import_words) |
| 17 | ことえり | settings_app.cpp (KEYMAPS) |
| 18 | QWERTY ローマ字 | settings_app.cpp (load_layouts) |
| 19 | 作: | settings_app.cpp (load_layouts) |
| 20 | 、 | settings_app.cpp (sym_shown) |
| 21 | 。 | settings_app.cpp (sym_shown) |
| 22 | ・ | settings_app.cpp (sym_shown) |
| 23 | ー | settings_app.cpp (sym_shown) |
| 24 | 「 | settings_app.cpp (sym_shown) |
| 25 | 」 | settings_app.cpp (sym_shown) |
| 26 | ￥ | settings_app.cpp (sym_shown) |
| 27 | 半 (2 字分の空白つき) | settings_app.cpp (sym_label) |
| 28 | 全 (2 字分の空白つき) | settings_app.cpp (sym_label) |
| 29 | オン | settings_app.cpp (apps_refresh) |
| 30 | オフ | settings_app.cpp (apps_refresh) |
| 31 | 無変換 | settings_app.cpp (shortcut_line) |
| 32 | 変換 | settings_app.cpp (shortcut_line・build) |
| 33 | ひらがな | settings_app.cpp (shortcut_line) |
| 34 | カタカナひらがな | settings_app.cpp (shortcut_line) |
| 35 | キー割り当てを選択中の型の初期状態に戻します。よろしいですか? | settings_app.cpp (shortcut_reset) |
| 36 | 書き出せませんでした。(書き出し先を確認してください) | settings_app.cpp (export_words) |
| 37 | 語を書き出しました。 | settings_app.cpp (export_words) |
| 38 | 更新確認に失敗しました。 | settings_app.cpp (check_update) |
| 39 | 最新版です ( | settings_app.cpp (check_update) |
| 40 | )。 | settings_app.cpp (check_update) |
| 41 | 新しいバージョン | settings_app.cpp (check_update) |
| 42 | があります (今: | settings_app.cpp (check_update) |
| 43 | )。 | settings_app.cpp (check_update) |
| 44 | インストールしますか？ 管理者の確認が出ます。インストール後、使用中アプリを開き直してください。 | settings_app.cpp (check_update) |
| 45 | 「いいえ」を押すと最新のGitHub releaseが開きます。 | settings_app.cpp (check_update) |
| 46 | shunti IME の更新 | settings_app.cpp (check_update) |
| 47 | 更新できませんでした: | settings_app.cpp (check_update) |
| 48 | shunti IME の詳細設定 | settings_app.cpp (open_advanced 題) |
| 49 | 日本語入力時の記号 クリックで変更 | settings_app.cpp (open_advanced) |
| 50 | 入力 | settings_app.cpp (open_advanced・build) |
| 51 | テンキー: | settings_app.cpp (open_advanced) |
| 52 | 常時半角 | settings_app.cpp (open_advanced) |
| 53 | 数字の全角/半角の設定に合わせる | settings_app.cpp (open_advanced) |
| 54 | 常時全角 | settings_app.cpp (open_advanced) |
| 55 | 候補の窓の数: | settings_app.cpp (open_advanced) |
| 56 | 初めて使うソフト: | settings_app.cpp (open_advanced) |
| 57 | 日本語入力をオン | settings_app.cpp (open_advanced)・langbar.cpp |
| 58 | 日本語入力をオフ | settings_app.cpp (open_advanced)・langbar.cpp |
| 59 | その他 | settings_app.cpp (open_advanced) |
| 60 | 学習機能を一時的にオフ　Ctrl+Shift+F10 でも切り替え可 | settings_app.cpp (open_advanced) |
| 61 | ユーザー辞書を書き出す… | settings_app.cpp (open_advanced) |
| 62 | キー配列 (日本語入力がオンのとき) | settings_app.cpp (open_advanced) |
| 63 | 親指キー: | settings_app.cpp (open_advanced) |
| 64 | 無変換・変換 | settings_app.cpp (open_advanced) |
| 65 | 無変換・空白 | settings_app.cpp (open_advanced) |
| 66 | 空白・変換 | settings_app.cpp (open_advanced) |
| 67 | 連続シフト (親指を押したまま続けて打つ) | settings_app.cpp (open_advanced) |
| 68 | 親指キーを単独で押すと 本来のキー (空白・変換・無変換) | settings_app.cpp (open_advanced) |
| 69 | 押しっぱなしで繰り返す | settings_app.cpp (open_advanced) |
| 70 | その他の配列は 設定のフォルダに layout_名前.tsv を置けば一覧に表示されます | settings_app.cpp (open_advanced) |
| 71 | 閉じる | settings_app.cpp (open_advanced・build) |
| 72 | キー割り当て | settings_app.cpp (open_advanced) |
| 73 | 型: | settings_app.cpp (open_advanced) |
| 74 | 初期状態に戻す | settings_app.cpp (open_advanced) |
| 75 | キー: | settings_app.cpp (open_advanced) |
| 76 | 機能: | settings_app.cpp (open_advanced) |
| 77 | 追加 | settings_app.cpp (open_advanced・build) |
| 78 | 変更 | settings_app.cpp (open_advanced) |
| 79 | 削除 | settings_app.cpp (open_advanced・build) |
| 80 | 上へ | settings_app.cpp (open_advanced) |
| 81 | 下へ | settings_app.cpp (open_advanced) |
| 82 | ローマ字の表 (足した綴りは元の表より優先) | settings_app.cpp (open_advanced) |
| 83 | 綴り | settings_app.cpp (open_advanced 列) |
| 84 | かな | settings_app.cpp (open_advanced 列) |
| 85 | 綴り: | settings_app.cpp (open_advanced) |
| 86 | かな: | settings_app.cpp (open_advanced) |
| 87 | ソフトごとの日本語入力 (閉じたときの状態を覚えます) | settings_app.cpp (open_advanced) |
| 88 | ソフト | settings_app.cpp (open_advanced 列) |
| 89 | 日本語入力 | settings_app.cpp (open_advanced 列) |
| 90 | オン・オフを切り替え | settings_app.cpp (open_advanced) |
| 91 | 一覧から消す | settings_app.cpp (open_advanced) |
| 92 | 変換学習をリセットします。よろしいですか? | settings_app.cpp (reset_learning) |
| 93 | 学習をリセット | settings_app.cpp (reset_learning・build) |
| 94 | 学習をリセットしました。 | settings_app.cpp (reset_learning) |
| 95 | 表示 | settings_app.cpp (build) |
| 96 | 候補ウィンドウの色: | settings_app.cpp (build) |
| 97 | Windows の設定に合わせる | settings_app.cpp (build) |
| 98 | ライト | settings_app.cpp (build) |
| 99 | ダーク | settings_app.cpp (build) |
| 100 | アイコンの色をタスクバーに合わせる | settings_app.cpp (build) |
| 101 | 変換モデル: | settings_app.cpp (build) |
| 102 | 軽量 (XS5) | settings_app.cpp (build) |
| 103 | 標準 (S7)　推奨 | settings_app.cpp (build) |
| 104 | 句読点: | settings_app.cpp (build) |
| 105 | 、。 | settings_app.cpp (build) |
| 106 | ，． | settings_app.cpp (build) |
| 107 | 、． | settings_app.cpp (build) |
| 108 | ，。 | settings_app.cpp (build) |
| 109 | 何も入力していないときのスペースを全角にする | settings_app.cpp (build) |
| 110 | 数字を全角で入力する | settings_app.cpp (build) |
| 111 | 入力中も変換候補を表示する | settings_app.cpp (build) |
| 112 | ライブ変換 | settings_app.cpp (build) |
| 113 | 変換演算を直近の文字にのみ適用 (軽量化) | settings_app.cpp (build) |
| 114 | 提案 (打ち間違いの直し・日付・絵文字など) を候補と分けて表示する | settings_app.cpp (build) |
| 115 | 読み | settings_app.cpp (build 列) |
| 116 | 単語 | settings_app.cpp (build 列) |
| 117 | 品詞 | settings_app.cpp (build 列) |
| 118 | 読み: | settings_app.cpp (build) |
| 119 | 単語: | settings_app.cpp (build) |
| 120 | 品詞: | settings_app.cpp (build) |
| 121 | ファイルから辞書を登録… | settings_app.cpp (build) |
| 122 | 動詞・形容詞は終止形で MS-IME の一覧 (.txt) も登録可能 | settings_app.cpp (build) |
| 123 | 学習 | settings_app.cpp (build) |
| 124 | 詳細設定… | settings_app.cpp (build) |
| 125 | 更新を確認 | settings_app.cpp (build) |
| 126 | (デバッグ版: 入力を記録しています) | settings_app.cpp (build・デバッグ版のみ) |
| 127 | ライセンス | settings_app.cpp (build) |
| 128 | アイコンの色を合わせました。… | settings_app.cpp (proc ID_ICON) |
| 129 | shunti IME の設定 | settings_app.cpp (wWinMain 題) |
| 130 | 続き Tab | text_service.cpp (update_candidates) |
| 131 | 入力モード | langbar.cpp (GetInfo) |
| 132 | ひらがな (shunti IME) | langbar.cpp (GetTooltipString) |
| 133 | 半角英数 (shunti IME) | langbar.cpp (GetTooltipString) |
| 134 | 設定・ユーザー辞書... | langbar.cpp (OnClick・InitMenu) |
| 135 | あ | langbar.cpp (GetText) |
| 136 | 提案 Shift+↓ | cand_window.cpp (sugg_label) |
| 137 | 提案 | cand_window.cpp (sugg_label) |
| 138 | ←→ で選ぶ  Enter で確定  Esc で戻る | cand_window.cpp (foot_text) |
| 139 | Tab で選ぶ | cand_window.cpp (foot_text) |
| 140 | 件 | cand_window.cpp (foot_text) |
| 141 | shunti IME のインストール | setup.cpp (wWinMain 題) |
| 142 | 最新版を調べられませんでした。 | setup.cpp (wWinMain) |
| 143 | ネットにつながっているか確かめてください。… | setup.cpp (wWinMain) |
| 144 | (Windows 版) を入れます。 | setup.cpp (wWinMain) |
| 145 | ダウンロード (約 40MB) のあと、管理者の確認が出ます。… | setup.cpp (wWinMain) |
| 146 | 続けますか？ | setup.cpp (wWinMain) |
| 147 | 入れられませんでした: | setup.cpp (wWinMain) |
| 148 | URL を読めません | update.cpp (http_get) |
| 149 | ネットにつなげません | update.cpp (http_get) |
| 150 | サーバーの返事が | update.cpp (http_get) |
| 151 | でした | update.cpp (http_get) |
| 152 | ネットにつなげません ( | update.cpp (http_get) |
| 153 | Windows 版の Release が見つかりません | update.cpp (find_latest) |
| 154 | 一時ファイルを書けません | update.cpp (download_and_install) |
| 155 | 展開できません | update.cpp (download_and_install) |
| 156 | zip の中に install.ps1 がありません | update.cpp (download_and_install) |
| 157 | 入れる処理を起動できません | update.cpp (download_and_install) |
| 196 | 手書き入力 | hand_app.cpp (窓の題) |
| 197 | ここに 1 字ずつ書いてください… | hand_app.cpp (何も書いていないときの案内) |
| 198 | 1 画戻す | hand_app.cpp (ボタン) |
| 199 | 消す | hand_app.cpp (ボタン) |
| 201 | 日本語の手書きを認識できません… | hand_app.cpp (認識器が無いとき) |
| 202 | 手書き入力... | langbar.cpp (Zori-chan の右クリックのメニュー) |
| 252 | 辞書の管理… | settings_app.cpp (ユーザー辞書の欄のボタン) |
| 253 | 辞書の管理 | settings_app.cpp (辞書の管理の窓の題) |
| 254 | すべて | settings_app.cpp (辞書の管理の左の一覧) |
| 255 | 未収録 | settings_app.cpp (辞書の管理: パックに入っていない語) |
| 256 | パック | settings_app.cpp (辞書の管理の列の題) |
| 257 | パックとして保存する (後からパックごとに管理できます) | settings_app.cpp (読み込みの確認) |
| 258 | パックの名前: | settings_app.cpp (読み込みの確認・新しいパック・名前を変える) |
| 259 | 辞書の読み込み | settings_app.cpp (読み込みの確認の題) |
| 260 | 読み込む | settings_app.cpp (読み込みの確認のボタン) |
| 261 | 新しいパック… | settings_app.cpp (辞書の管理のボタン) |
| 262 | 名前を変える… | settings_app.cpp (辞書の管理のボタン) |
| 263 | パックを消す… | settings_app.cpp (辞書の管理のボタン) |
| 264 | 選んだ語の移動先: | settings_app.cpp (辞書の管理) |
| 265 | 移す | settings_app.cpp (辞書の管理のボタン) |
| 266 | 書き出す… | settings_app.cpp (辞書の管理のボタン) |
| 268 | MS-IME の一覧 (.txt) | settings_app.cpp (書き出しの形式) |
| 269 | CSV (.csv) | settings_app.cpp (書き出しの形式) |
| 270 | Google 日本語入力・Mozc (.txt) | settings_app.cpp (書き出しの形式) |
| 271 | パックの中の語も消しますか？ | settings_app.cpp (パックを消す) |
| 272 | パックの名前を入れてください。 | settings_app.cpp (名前が空のとき) |
| 273 | OK | settings_app.cpp (名前の入力のボタン) |
| 274 | 書き出す語がありません。 | settings_app.cpp (書き出し) |
| 276 | 新規登録 | settings_app.cpp (辞書の管理の仕切り) |
| 277 | 登録先: | settings_app.cpp (辞書の管理の新規登録) |
| 278 | 登録 | settings_app.cpp (辞書の管理の新規登録のボタン) |
| 279 | 動詞・形容詞は終止形で入れてください (例: ぐぐる / ググる) | settings_app.cpp (辞書の管理の新規登録の案内) |
| 283 | %.1f 秒・確信度 %.0f%% | voice_app.cpp (音声入力 β の結果。E2plus2 + XS2L のとき) |
| 286 | ◀ 短く | voice_app.cpp (文節ツリー: 選んだ文節の区切りを前に) |
| 287 | 長く ▶ | voice_app.cpp (文節ツリー: 選んだ文節の区切りを後ろに) |
| 288 | もっと | voice_app.cpp (文節ツリー: 候補を 10 個まで出す) |
| 289 | %.1f 秒・文節を押すと候補が出ます。文を押すと送ります | voice_app.cpp (E3b + XS3L0 の結果) |
| 290 | ほかの文 | voice_app.cpp (文節ツリーの下の、文全体のほかの候補の見出し) |
| 291 | 初めての準備中です… | voice_app.cpp (音素の辞書を普通の辞書から作る間。初回と辞書が替わった時だけ) |
| 292〜300 | 削除した候補・戻す・すべて戻す・自分で足す ほか | settings_app.cpp (削除した候補の窓、12/09) |
| 301 | %.1f 秒・Enter 送る / Esc やめる… | voice_app.cpp (文節ツリーを出した時の、キーボードの操作の案内。12/09) |
| 302 | Enter 送る  Esc やめる… | voice_app.cpp (ミニの窓の下の、キーボードの操作の案内。12/09) |
| 303 | 音声入力終了の自動検知 | settings_app.cpp (話した後 1 秒ほど黙ると録音を止めて変換する。既定はオフ。12/09) |
| 304 | %.1f 秒 | voice_app.cpp (ツリー状の人の結果の行。操作の案内は出さない。12/09) |
| 308 | かな・英数の切り替えをカーソルの下に表示する | settings_app.cpp (切り替えた時に「あ」「A」を 0.8 秒。既定はオン。12/10) |
| 305〜307 | 声の入力の学習 (β)・声の学習をリセット・確認 | settings_app.cpp (12/09。学習は既定オフ、voice_learn.tsv を消す) |
| 309〜311 | 通信が途中で切れました・SHA-256 が無い・中身が違う | update.cpp (更新の zip を入れる前に、GitHub の Release の SHA-256 と比べる。12/22) |
| 312 | 読みを推し量って覚える | settings_app.cpp (学習の欄。既定はオン。12/24) |
| 313 | 直接入力 | settings_app.cpp (詳細設定のテンキー) |
| 314 | 単語の前後の空白を取り除く | settings_app.cpp (辞書の読み込み・新規登録。既定はオン) |
| 315 | 新語追加 | cand_window.cpp (推し量った読みの確認の見出し。12/24) |
| 316 | 「%s」を「%s」で覚えますか | cand_window.cpp (確認の本文。表記・読みの順) |
| 317 | キャンセル | cand_window.cpp (新語追加のボタン) |
| 318 | 追加 | cand_window.cpp (新語追加のボタン) |
| 319 | 編集 | cand_window.cpp (新語追加のボタン。読みと表記を直す)・settings_app.cpp (辞書の管理: 登録した語の編集の欄の題とボタン。保存は 248、やめるは 249) |
| 320 | 未知語を覚える | settings_app.cpp (学習の欄。既定はオン。オフで「読みを推し量って覚える」を止める。12/24) |
| 321 | 「日本語入力をオン」はオフのときだけ。オンでは同じキーの次の割り当てが効きます | settings_app.cpp (キー割り当ての説明) |
| 322 | 見た目を編集… | settings_app.cpp (詳細設定の「表示」のボタン) |
| 407 | 単語の登録 | settings_app.cpp (ショートカットキー「単語を登録」で出る窓の題) |
| 323 | shunti IME の見た目の編集 | settings_app.cpp (見た目の編集の窓の題) |
| 324〜332 | 背景・文字・補助の文字・候補の背景・読みの帯の背景・選んだ候補の背景・選んだ候補の文字・アクセント・枠線 | settings_app.cpp (見た目の編集の色の欄) |
| 333〜336 | 角の丸み・候補の行の間・文字の大きさ (%)・不透明度 (%) | settings_app.cpp (見た目の編集の数値の欄) |
| 337〜338 | フォント・フォントを選ぶ… | settings_app.cpp (見た目の編集のフォントの欄。ChooseFont) |
| 339〜342 | 既定に戻す・保存・書き出す…・読み込む… | settings_app.cpp (見た目の編集のボタン) |
| 343 | カスタム | settings_app.cpp (詳細設定の候補ウィンドウの色) |
| 344 | 見本 | settings_app.cpp (見た目の編集の見本の見出し) |
| 345 | テーマ (*.json) | settings_app.cpp (テーマの書き出し・読み込みのファイルの種類) |
| 346 | テーマを書き出しました。 | settings_app.cpp (te_export) |
| 347 | テーマのファイルが正しくありません。 | settings_app.cpp (te_import) |
| 348 | テーマを読み込みました。「保存」で使います。 | settings_app.cpp (te_import) |
| 349〜353 | 今日は・京は・きょうは・俊値・しゅんち | theme_ui.cpp (見た目の編集の見本の候補・読みの帯・新語追加の本文) |
| 418〜425 | 候補・見た目・キー配列・ローマ字の表・ソフトごと・辞書と学習・音声とクリップボード・バックアップと情報 | settings_app.cpp (左の一覧のカテゴリの名前。ほかは 50・32・72) |
| 426 | 試し打ち | settings_app.cpp (build) |
| 427 | 設定を変えたら、ここに打って試せます | settings_app.cpp (build) |
| 428 | 句読点と記号 | settings_app.cpp (build) |
| 429 | 記号のボタンを押すと、全角と半角が切り替わります | settings_app.cpp (build) |
| 430 | 空白と数字 | settings_app.cpp (build) |
| 431 | 英字 | settings_app.cpp (build) |
| 432 | 変換モデルと辞書 | settings_app.cpp (build) |
| 433 | 打ち間違い | settings_app.cpp (build) |
| 434 | 日付の候補 | settings_app.cpp (build) |
| 435 | 学習を消す | settings_app.cpp (build) |
| 436 | 音声入力 | settings_app.cpp (build) |
| 437 | クリップボード | settings_app.cpp (build) |
| 438 | 設定のバックアップ | settings_app.cpp (build) |
| 439 | このソフトについて | settings_app.cpp (build) |
| 440 | 足した綴りは、元の表より優先されます | settings_app.cpp (build) |
| 441 | ソフトを閉じたときのオン・オフを覚えて、次に開いたときに戻します | settings_app.cpp (build) |
| 442 | 使う配列: | settings_app.cpp (build) |
| 443 | 日本語入力がオンのときに使います | settings_app.cpp (build) |
| 444 | 直しの強さ: | settings_app.cpp (build) |
| 445 | 文脈 | settings_app.cpp (build) |
| 446 | 変換のしかた: | settings_app.cpp (build) |
