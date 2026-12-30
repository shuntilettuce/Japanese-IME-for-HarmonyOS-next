package com.shunti.japaneseime

import android.content.Context

/** キーボードを左右に分けて出す (タブレット・折りたたみスマホ) */
object SplitKeys {
    const val MIN_DP = 560      // これより狭い画面では、分けるとキーが小さくなりすぎる
    private const val WIDE_DP = 600   // タブレット・開いた折りたたみスマホ
    private const val PART = 0.40f
    private const val MAX_PART_DP = 330   // 大きいタブレットでも親指が届く幅

    /** 設定: 0 自動 (広い画面の端末だけ)・1 いつも・2 しない */
    var Settings.splitMode: Int
        get() = prefs.getInt("splitMode", 0)
        set(v) = prefs.edit().putInt("splitMode", v).apply()

    fun wanted(mode: Int, screenDp: Int, smallestDp: Int): Boolean =
        mode != 2 && screenDp >= MIN_DP && (mode == 1 || (smallestDp >= WIDE_DP && screenDp >= WIDE_DP))

    /** いまの画面で分けるか (片手・フローティングのときは分けない) */
    fun on(c: Context, s: Settings): Boolean {
        val g = c.resources.configuration
        return !s.floating && s.oneHanded == "off" && wanted(s.splitMode, g.screenWidthDp, g.smallestScreenWidthDp)
    }

    /** 片側の幅 (px)。分けないなら 0 */
    fun part(c: Context, s: Settings, width: Int): Float =
        if (!on(c, s)) 0f else minOf(width * PART, MAX_PART_DP * c.resources.displayMetrics.density)

    /** 横の位置が、片側の幅 part の左右どちらにあるか: 0 左・1 右・-1 間 */
    fun side(x: Float, width: Int, part: Float): Int = if (x < part) 0 else if (x >= width - part) 1 else -1
}
