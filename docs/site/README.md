# 公式サイト

shunti IME のダウンロードページです。`site/` の静的ファイルだけで、ビルドはありません。GitHub Pages で配信します。

## 構成

- `site/index.html` 各 OS のダウンロードの入り口
- `site/install/windows.html`、`site/install/android.html` 導入方法
- `site/privacy.html` プライバシー
- `site/app.js` GitHub の最新 Release を読んで、ダウンロードの先と版を埋める
- フォントは Google Fonts の LINE Seed JP

## 手元で見る

`site/` で `python -m http.server 8000` を動かし、`http://localhost:8000/` を開きます。

## 公開

`.github/workflows/site.yml` が、既定のブランチの `site/` が変わったときに GitHub Pages へ出します。

最初の 1 回だけ、リポジトリの Settings → Pages → Build and deployment の Source を「GitHub Actions」にします。
