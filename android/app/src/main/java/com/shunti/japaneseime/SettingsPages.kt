package com.shunti.japaneseime

import android.app.Activity
import android.graphics.Typeface
import android.graphics.drawable.Drawable
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher

/** 設定の部品の置き場所。MainActivity.build() は上から順に部品を作り、into() で行き先だけを替える */
internal enum class Part(val heading: String? = null) {
    SETUP,
    LAYOUT, TYPING("打ち方"), GLIDE, HAPTIC,
    COMPOSE, CANDS("候補"), MODEL("変換モデル"),
    THEME, SIZE("大きさと位置"), PLACE("置き方"),
    VOICE, DICT, LEARN, HIDDEN, HISTORY("クリップボード"), ABOUT, SUPPORT,
}

/** 設定のカテゴリ。key = 一覧に出す 1 字のキー */
internal enum class Page(val key: String, val title: String, vararg val parts: Part) {
    SETUP("始", "使い始める", Part.SETUP),
    KEYS("あ", "キー配列と操作", Part.LAYOUT, Part.TYPING, Part.GLIDE, Part.HAPTIC),
    CONVERT("変", "変換と候補", Part.COMPOSE, Part.CANDS, Part.MODEL),
    LOOK("見", "見た目と大きさ", Part.THEME, Part.SIZE, Part.PLACE),
    VOICE("声", "声の入力", Part.VOICE),
    DICT("辞", "ユーザー辞書", Part.DICT),
    LEARN("学", "学習と履歴", Part.LEARN, Part.HIDDEN, Part.HISTORY),
    ABOUT("？", "このアプリについて", Part.ABOUT, Part.SUPPORT),
}

/**
 * カテゴリに分けた設定の画面。広い画面 (タブレット・開いた折りたたみスマホ) は左に一覧・右に中身、
 * 狭い画面は一覧から中身へ進む。下の「試し打ち」はどのページでも出したままにして、変えた設定をその場で試せる
 */
internal class SettingsPages(
    private val a: Activity,
    private val label: (String, Float, Boolean, Boolean) -> TextView,   // 字, 大きさ, 太字, 薄い色
    private val color: (Int) -> Int,          // テーマの色
    private val onColor: (Int) -> Int,        // その色の上に載せる字の色
    private val ripple: () -> Drawable?,
    private val dark: Boolean,
    private val summary: (Page) -> String,    // 一覧に出す、いまの設定
) {
    private val dp = a.resources.displayMetrics.density
    private fun px(v: Int) = (v * dp).toInt()

    private val screenDp = a.resources.configuration.screenWidthDp
    val twoPane = twoPane(screenDp)
    private val listDp = listWidth(screenDp)

    /** 中身の幅 (px)。横に並べるか縦に並べるかを決めるのに使う */
    val contentWidth = px(minOf(if (twoPane) screenDp - listDp else screenDp, MAX_CONTENT + 2 * SIDE) - 2 * SIDE)

    private val boxes = Part.values().associateWith { p ->
        vertical().apply { p.heading?.let { addView(label(it, 18f, true, false), wide(28)) } }
    }
    fun box(p: Part): LinearLayout = boxes.getValue(p)

    private val columns = Page.values().associateWith { page ->
        vertical().apply {
            if (twoPane) addView(label(page.title, 24f, true, false), wide(0).apply { bottomMargin = px(8) })
            for (p in page.parts) addView(box(p), wide(0))
        }
    }
    private val rows = Page.values().associateWith { Row(it) }

    private val list = ScrollView(a).apply {
        addView(vertical().apply {
            setPadding(px(8), px(8), px(8), px(16))
            for (r in rows.values) addView(r.view, wide(2))
        })
    }
    private val holder = LinearLayout(a).apply { setPadding(px(SIDE), px(16), px(SIDE), px(32)) }
    private val detail = ScrollView(a).apply { addView(holder) }

    private val tryField = EditText(a).apply {
        hint = "試し打ち"
        typeface = JpFont.get(a)
        maxLines = 3
    }

    val root = vertical().apply {
        isFocusableInTouchMode = true   // 開いてすぐに入力欄へ入って、キーボードが出ないように
        addView(LinearLayout(a).apply {
            if (twoPane) {
                addView(list, LinearLayout.LayoutParams(px(listDp), MATCH))
                addView(detail, LinearLayout.LayoutParams(0, MATCH, 1f))
            } else {
                addView(list, LinearLayout.LayoutParams(MATCH, MATCH))
                addView(detail, LinearLayout.LayoutParams(MATCH, MATCH))
            }
        }, LinearLayout.LayoutParams(MATCH, 0, 1f))
        addView(View(a).apply { setBackgroundColor(color(android.R.attr.colorControlHighlight)) }, LinearLayout.LayoutParams(MATCH, px(1)))
        addView(LinearLayout(a).apply {
            setPadding(px(SIDE - 4), px(4), px(SIDE - 4), px(4))
            addView(tryField, wide(0))
        })
        // 画面の端まで描く端末 (Android 15 以降) で、状態バー・ナビゲーションバー・出ているキーボードに重ならないように
        setOnApplyWindowInsetsListener { v, insets ->
            if (Build.VERSION.SDK_INT >= 30) {
                val b = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout() or WindowInsets.Type.ime())
                v.setPadding(b.left, b.top, b.right, b.bottom)
            }
            insets
        }
    }

    /** 使う人が選んだページ (null = 一覧)。広い画面で初めから出しているだけのページは入れない */
    var chosen: Page? = null
        private set
    private var shown: Page? = null

    /** 画面を作り終えたら呼ぶ */
    fun start(page: Page?, first: Page) {
        if (page != null) open(page, animate = false) else if (twoPane) show(first, animate = false) else showList()
        refresh()
    }

    fun open(page: Page, animate: Boolean = true) {
        chosen = page
        show(page, animate)
        if (!twoPane) setBack(true)
    }

    private fun show(page: Page, animate: Boolean) {
        val same = shown == page
        shown = page
        if (!same) {
            holder.removeAllViews()
            holder.addView(columns.getValue(page), LinearLayout.LayoutParams(contentWidth, ViewGroup.LayoutParams.WRAP_CONTENT))
            detail.scrollTo(0, 0)
        }
        if (!twoPane) {
            list.visibility = View.GONE
            detail.visibility = View.VISIBLE
            a.actionBar?.apply { title = page.title; setDisplayHomeAsUpEnabled(true) }
            if (animate) {   // 一覧から進んだことが分かるように、右から少しだけ動かす
                detail.translationX = 32 * dp
                detail.alpha = 0f
                detail.animate().translationX(0f).alpha(1f).setDuration(160).start()
            }
        }
        for ((p, r) in rows) r.select(twoPane && p == page)
    }

    private fun showList() {
        chosen = null
        list.visibility = View.VISIBLE
        detail.visibility = View.GONE
        a.actionBar?.apply { title = a.title; setDisplayHomeAsUpEnabled(false) }
        setBack(false)
        refresh()
    }

    /** 中身から一覧へ戻る。戻る先が無ければ false */
    fun back(): Boolean {
        if (twoPane || chosen == null) return false
        showList()
        return true
    }

    // Android 13 以降の「戻る」。中身を見ている間だけ受け取る (一覧ではアプリを閉じる)
    private var backCallback: Any? = null
    private fun setBack(on: Boolean) {
        if (Build.VERSION.SDK_INT < 33 || on == (backCallback != null)) return
        val d = a.onBackInvokedDispatcher
        if (on) backCallback = OnBackInvokedCallback { back() }.also { d.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT, it) }
        else { d.unregisterOnBackInvokedCallback(backCallback as OnBackInvokedCallback); backCallback = null }
    }

    var scrollY: Int
        get() = detail.scrollY
        set(v) { detail.post { detail.scrollTo(0, v) } }

    /** 今のページの中の、その部品が見える所まで動かす */
    fun reveal(v: View) {
        detail.post {
            val at = IntArray(2); val top = IntArray(2)
            v.getLocationInWindow(at); detail.getLocationInWindow(top)
            detail.smoothScrollBy(0, at[1] - top[1] - px(16))
        }
    }

    fun refresh() { for (r in rows.values) r.update() }

    // ---- 設定を変えたとき: 一覧の字を直し、試し打ちにキーボードが出ていれば、その場で作り直させる
    private val main = Handler(Looper.getMainLooper())
    private val apply = Runnable {
        refresh()
        if (tryField.hasFocus()) (a.getSystemService(Activity.INPUT_METHOD_SERVICE) as InputMethodManager).restartInput(tryField)
    }

    fun changed() {
        main.removeCallbacks(apply)
        main.postDelayed(apply, 150)   // つまみを動かしている間は、止まるまで待つ
    }

    fun stop() = main.removeCallbacks(apply)

    // ---- 部品
    private fun vertical() = LinearLayout(a).apply { orientation = LinearLayout.VERTICAL }
    private fun wide(top: Int) = LinearLayout.LayoutParams(MATCH, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = px(top) }
    private fun rounded(c: Int, r: Int) = GradientDrawable().apply { setColor(c); cornerRadius = px(r).toFloat() }

    /** 一覧の 1 行: 1 字のキー・名前・いまの設定 */
    private inner class Row(private val page: Page) {
        private val cap = TextView(a).apply {
            text = page.key
            gravity = Gravity.CENTER
            typeface = Typeface.create(JpFont.get(a), Typeface.BOLD)
            setTextSize(TypedValue.COMPLEX_UNIT_DIP, 18f)   // キーの大きさは決まっているので、字も端末の文字の大きさに合わせない
            importantForAccessibility = View.IMPORTANT_FOR_ACCESSIBILITY_NO
        }
        private val now = label("", 13f, false, true).apply { setPadding(0, 0, 0, 0) }
        val view = LinearLayout(a).apply {
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = px(64)
            setPadding(px(12), px(8), px(12), px(8))
            addView(cap, LinearLayout.LayoutParams(px(40), px(40)))
            addView(vertical().apply {
                addView(label(page.title, 16f, false, false).apply { setPadding(0, 0, 0, 0) })
                addView(now, wide(2))
            }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { leftMargin = px(14) })
            isClickable = true
            isFocusable = true
            foreground = ripple()
            clipToOutline = true
            setOnClickListener { open(page) }
        }

        init { select(false) }

        fun select(on: Boolean) {
            val accent = color(android.R.attr.colorAccent)
            view.isSelected = on
            view.background = rounded(if (on) (accent and 0x00FFFFFF) or 0x24000000 else 0, 16)
            cap.background = rounded(if (on) accent else if (dark) 0xFF3A3D43.toInt() else 0xFFE1E4E8.toInt(), 7)   // 角はキーと同じ
            cap.setTextColor(if (on) onColor(accent) else color(android.R.attr.textColorPrimary))
        }

        fun update() {
            now.text = summary(page)
            now.visibility = if (now.text.isEmpty()) View.GONE else View.VISIBLE
        }
    }

    companion object {
        private const val MATCH = ViewGroup.LayoutParams.MATCH_PARENT
        private const val SIDE = 20
        private const val MAX_CONTENT = 640   // 大きいタブレットで、行が長くなりすぎないように

        fun twoPane(screenDp: Int) = screenDp >= 600
        fun listWidth(screenDp: Int) = (screenDp * 2 / 5).coerceIn(240, 340)
    }
}
