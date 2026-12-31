package com.shunti.japaneseime

import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Rect
import android.graphics.drawable.Icon
import android.os.Bundle
import android.util.Size
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InlineSuggestionsRequest
import android.view.inputmethod.InlineSuggestionsResponse
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.inline.InlineContentView
import android.widget.inline.InlinePresentationSpec

/**
 * 端末の自動入力 (SMS の認証コード・パスワード管理アプリの ID やパスワードなど) の候補を、候補の帯に出す。
 * 候補は端末が別に描く部品で、選ぶまで中身はキーボードに渡らない。SMS もパスワードもこのアプリは読まない。Android 11 以降
 */
@android.annotation.TargetApi(30)
internal class InlineFill(private val c: Context, private val changed: () -> Unit) {
    private val dp = c.resources.displayMetrics.density
    private fun px(v: Int) = (v * dp).toInt()
    private var views: List<InlineContentView> = emptyList()
    private var turn = 0   // 応答の番号 (前の欄の候補が遅れて届いたら捨てる)
    val any get() = views.isNotEmpty()

    /** 候補の数・大きさ・見た目を端末に伝える */
    fun request(theme: Map<String, Int>, width: Int): InlineSuggestionsRequest {
        val spec = InlinePresentationSpec.Builder(Size(px(32), px(HEIGHT)), Size(maxOf(px(120), width * 7 / 10), px(HEIGHT))).setStyle(style(theme)).build()
        return InlineSuggestionsRequest.Builder(listOf(spec)).setMaxSuggestionCount(MAX).build()
    }

    /** 端末から候補が届いた (空なら消す)。部品はできた順に届くので、そろってから並べる */
    fun onResponse(r: InlineSuggestionsResponse) {
        val my = ++turn
        val list = r.inlineSuggestions
        if (list.isEmpty()) { set(emptyList()); return }
        val made = arrayOfNulls<InlineContentView>(list.size)
        var left = list.size
        for ((i, s) in list.withIndex()) {
            val wrap = ViewGroup.LayoutParams.WRAP_CONTENT
            s.inflate(c, Size(wrap, wrap), c.mainExecutor) { v ->   // 作れなかった候補は null
                if (my != turn) return@inflate
                made[i] = v
                if (--left == 0) set(made.filterNotNull())
            }
        }
    }

    fun clear() {
        turn++
        if (any) set(emptyList())
    }

    private fun set(v: List<InlineContentView>) {
        if (v.isEmpty() && views.isEmpty()) return
        views = v
        row?.let { fill(it) }
        changed()
    }

    // ---- 帯
    private var row: LinearLayout? = null

    /** 候補を並べる所。キーボードを作り直すたびに作る。tail = 後ろに置く部品 (貼り付け) */
    fun strip(tail: View): View {
        val r = LinearLayout(c).apply { gravity = Gravity.CENTER_VERTICAL }
        val s = HorizontalScrollView(c).apply {
            isHorizontalScrollBarEnabled = false
            addView(r, FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT))
            visibility = View.GONE
            // 候補は別の面に描かれるので、送って帯の外に出た分は自分で切り取る (⚙ などに重なる)
            setOnScrollChangeListener { _, _, _, _, _ -> clip(this, r) }
            r.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> clip(this, r) }
        }
        r.tag = tail
        row = r
        fill(r)
        return s
    }

    private fun fill(r: LinearLayout) {
        r.removeAllViews()
        for (v in views) {
            (v.parent as? ViewGroup)?.removeView(v)
            // 大きさは端末が決めて layoutParams に入れてある (自動にすると 0 になって見えない)
            r.addView(v, LinearLayout.LayoutParams(v.layoutParams.width, v.layoutParams.height).apply { leftMargin = px(4) })
        }
        val tail = r.tag as View
        (tail.parent as? ViewGroup)?.removeView(tail)
        r.addView(tail, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT))
    }

    private fun clip(s: HorizontalScrollView, r: LinearLayout) {
        for (i in 0 until r.childCount) {
            val v = r.getChildAt(i) as? InlineContentView ?: continue
            val seen = visible(v.left, v.width, s.scrollX, s.width)
            v.clipBounds = if (seen == null) Rect(0, 0, 0, 0) else Rect(seen.first, 0, seen.second, v.height)
        }
    }

    /** androidx.autofill の InlineSuggestionUi (v1) の見た目の指定。部品を足さずに、同じ形の Bundle を作る */
    private fun style(theme: Map<String, Int>): Bundle {
        fun part(kind: String, f: Bundle.() -> Unit) = Bundle().apply { putBoolean(kind, true); f() }
        fun text(color: String, sp: Float) = part("text_view_style") {
            putInt("text_color", theme.getValue(color))
            putInt("text_size_unit", TypedValue.COMPLEX_UNIT_SP)
            putFloat("text_size", sp)
        }
        fun chip(side: Int) = part("view_style") {
            putParcelable("background", Icon.createWithResource(c, R.drawable.inline_chip).setTintList(ColorStateList.valueOf(theme.getValue("keyBg"))))
            putIntArray("padding", intArrayOf(px(side), 0, px(side), 0))
        }
        val v1 = part("style_v1") {
            putBundle("chip_style", chip(12))
            putBundle("single_icon_chip_style", chip(8))
            putBundle("title_style", text("textPrimary", 15f))
            putBundle("subtitle_style", text("textSecondary", 12f))
        }
        return Bundle().apply {
            putStringArrayList("androidx.autofill.inline.ui.version:key", arrayListOf(VERSION))
            putBundle(VERSION, v1)
        }
    }

    companion object {
        private const val VERSION = "androidx.autofill.inline.ui.version:v1"
        private const val HEIGHT = 36   // 帯の 1 行 (44dp) に収まる高さ
        private const val MAX = 8

        /** 送った位置 scroll・幅 width の窓から見える、部品の左右の端 (部品の中の位置)。見えなければ null */
        fun visible(left: Int, w: Int, scroll: Int, width: Int): Pair<Int, Int>? {
            val a = maxOf(0, scroll - left)
            val b = minOf(w, scroll + width - left)
            return if (a < b) a to b else null
        }
    }
}

/** 設定: 端末の自動入力の候補を帯に出す */
internal var Settings.inlineFill: Boolean
    get() = prefs.getBoolean("inlineFill", true)
    set(v) = prefs.edit().putBoolean("inlineFill", v).apply()
