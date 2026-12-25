(function () {
  'use strict';

  // GitHub の Release から各 OS の最新版を探し、ダウンロードの先と版の表示を埋める。
  // 読めなかったときは、HTML に書いてある Release 一覧へのリンクのまま
  var API_URL = 'https://api.github.com/repos/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases?per_page=50';
  var PLATFORMS = {
    windows: { prefix: 'windows-v', ext: '.zip' },
    linux: { prefix: 'linux-v', ext: '.deb' },
    android: { prefix: 'android-v', ext: '.apk' }
  };

  function findPlatforms(releases) {
    var found = {};
    if (!Array.isArray(releases)) return found;
    Object.keys(PLATFORMS).forEach(function (key) {
      var cfg = PLATFORMS[key];
      for (var i = 0; i < releases.length; i++) {
        var rel = releases[i];
        if (!rel || rel.draft || typeof rel.tag_name !== 'string') continue;
        if (rel.tag_name.indexOf(cfg.prefix) !== 0) continue;
        var assets = Array.isArray(rel.assets) ? rel.assets : [];
        for (var j = 0; j < assets.length; j++) {
          var asset = assets[j];
          if (!asset || typeof asset.name !== 'string' || typeof asset.browser_download_url !== 'string') continue;
          if (asset.name.toLowerCase().slice(-cfg.ext.length) !== cfg.ext) continue;
          found[key] = {
            version: rel.tag_name.slice(cfg.prefix.length),
            url: asset.browser_download_url,
            assetName: asset.name
          };
          break;
        }
        break;
      }
    });
    return found;
  }

  function applyInfo(info) {
    Object.keys(PLATFORMS).forEach(function (key) {
      var item = info[key];
      if (!item) return;
      Array.prototype.forEach.call(document.querySelectorAll('[data-download="' + key + '"]'), function (el) {
        el.href = item.url;
      });
      Array.prototype.forEach.call(document.querySelectorAll('[data-version="' + key + '"]'), function (el) {
        el.textContent = 'v' + item.version;
        el.hidden = false;
      });
    });
    if (info.linux) {
      Array.prototype.forEach.call(document.querySelectorAll('[data-deb-name]'), function (el) {
        el.textContent = info.linux.assetName;
      });
    }
  }

  // コマンドのコピー (Linux の apt install)
  Array.prototype.forEach.call(document.querySelectorAll('[data-copy]'), function (btn) {
    btn.addEventListener('click', function () {
      var src = document.getElementById(btn.getAttribute('data-copy'));
      if (!src || !navigator.clipboard) return;
      navigator.clipboard.writeText(src.textContent.trim()).then(function () {
        btn.classList.add('copied');
        btn.setAttribute('aria-label', 'コピーしました');
        setTimeout(function () {
          btn.classList.remove('copied');
          btn.setAttribute('aria-label', 'コマンドをコピー');
        }, 1500);
      });
    });
  });

  if (typeof window.fetch !== 'function') return;
  var controller = typeof window.AbortController === 'function' ? new AbortController() : null;
  var timer = controller ? setTimeout(function () { controller.abort(); }, 8000) : null;
  window.fetch(API_URL, {
    headers: { Accept: 'application/vnd.github+json' },
    signal: controller ? controller.signal : undefined
  }).then(function (res) {
    if (!res.ok) throw new Error('HTTP ' + res.status);
    return res.json();
  }).then(function (data) {
    if (timer) clearTimeout(timer);
    applyInfo(findPlatforms(data));
  }).catch(function () {
    if (timer) clearTimeout(timer);
  });
})();
