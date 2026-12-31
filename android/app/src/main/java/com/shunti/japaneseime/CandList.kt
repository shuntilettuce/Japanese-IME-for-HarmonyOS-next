package com.shunti.japaneseime

import android.annotation.SuppressLint
import android.app.Dialog
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.os.Build
import android.view.View
import android.view.ViewGroup
import android.window.OnBackInvokedCallback
import android.window.OnBackInvokedDispatcher
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView

/** 候補の帯の 1 行。候補どうしの間に薄い区切り線を引く (候補の印 WORD を付けた子の間だけ) */
open class CandRow(ctx: Context, private val line: Int) : LinearLayout(ctx) {
    private val dp = resources.displayMetrics.density
    private val paint = Paint().apply { color = line; strokeWidth = maxOf(1f, dp * 0.75f) }

    init { isBaselineAligned = false }   // 絵文字の候補だけ上下にずれないように

    protected open fun rowLines(canvas: Canvas, paint: Paint) {}

    override fun dispatchDraw(canvas: Canvas) {
        super.dispatchDraw(canvas)
        for (i in 1 until childCount) {
            val a = getChildAt(i - 1)
            val b = getChildAt(i)
            // 選んでいる候補の色や枠 (背景) が区切りになる所には引かない
            if (a.tag !== WORD || b.tag !== WORD || a.top != b.top || a.background != null || b.background != null) continue
            val half = minOf(b.height / 2f, 10 * dp)
            val cy = (b.top + b.bottom) / 2f
            canvas.drawLine(b.left.toFloat(), cy - half, b.left.toFloat(), cy + half, paint)
        }
        rowLines(canvas, paint)
    }

    companion object {
        val WORD = Any()

        /** 文字の色から区切り線の色を作る (どのテーマでも薄く見えるように) */
        fun lineColor(text: Int): Int = (text and 0x00FFFFFF) or (0x59 shl 24)
    }
}

/** 候補を折り返して何行かに並べる (issue #96)。子は横に詰め、幅を超えたら次の行へ。fill なら行の幅いっぱいに広げ、行の間にも線を引く */
class WrapRow(ctx: Context, line: Int, private val fill: Boolean = false) : CandRow(ctx, line) {
    private var rows: List<IntRange> = emptyList()

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        for (i in 0 until childCount) {
            val c = getChildAt(i)
            c.measure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.AT_MOST), heightSpec(c))
        }
        val widths = IntArray(childCount) { getChildAt(it).measuredWidth }
        rows = CandLayout.rows(widths, w)
        if (fill) {
            val wide = CandLayout.stretch(widths, rows, w)
            for (i in 0 until childCount) if (wide[i] != widths[i]) {
                val c = getChildAt(i)
                c.measure(MeasureSpec.makeMeasureSpec(wide[i], MeasureSpec.EXACTLY), heightSpec(c))
            }
        }
        setMeasuredDimension(w, rows.sumOf { rowHeight(it) })
    }

    private fun heightSpec(c: View): Int =
        if (c.layoutParams.height > 0) MeasureSpec.makeMeasureSpec(c.layoutParams.height, MeasureSpec.EXACTLY)
        else MeasureSpec.makeMeasureSpec(0, MeasureSpec.UNSPECIFIED)

    private fun rowHeight(r: IntRange): Int = r.maxOf { getChildAt(it).measuredHeight }

    override fun onLayout(changed: Boolean, l: Int, t: Int, r: Int, b: Int) {
        var y = 0
        for (row in rows) {
            var x = 0
            for (i in row) {
                val c = getChildAt(i)
                c.layout(x, y, x + c.measuredWidth, y + c.measuredHeight)
                x += c.measuredWidth
            }
            y += rowHeight(row)
        }
    }

    override fun rowLines(canvas: Canvas, paint: Paint) {
        if (!fill) return
        for (row in rows.drop(1)) {
            val y = getChildAt(row.first).top.toFloat()
            canvas.drawLine(0f, y, width.toFloat(), y, paint)
        }
    }
}

/** 候補の並べ方の計算 (画面が無くても試せるように分けてある) */
object CandLayout {
    /** 幅 w に収まるように、行ごとの子の範囲を決める。1 つで幅を超える候補は、それだけで 1 行 */
    fun rows(widths: IntArray, w: Int): List<IntRange> {
        val out = ArrayList<IntRange>()
        var from = 0
        var x = 0
        for (i in widths.indices) {
            if (i > from && x + widths[i] > w) { out.add(from until i); from = i; x = 0 }
            x += widths[i]
        }
        if (from < widths.size) out.add(from until widths.size)
        return out
    }

    /** 行の余りを、その行の候補に同じだけ配って右端をそろえる。最後の行は広げない (1 つだけ残ったときに間延びする) */
    fun stretch(widths: IntArray, rows: List<IntRange>, w: Int): IntArray {
        val out = widths.copyOf()
        for (row in rows.dropLast(1)) {
            val n = row.last - row.first + 1
            val rest = maxOf(0, w - row.sumOf { widths[it] })
            for ((k, i) in row.withIndex()) out[i] += rest / n + (if (k < rest % n) 1 else 0)
        }
        return out
    }
}

/**
 * 候補の一覧: 帯の右端の印で開き、帯とキーの場所いっぱいに候補を並べる。右上の印・戻る・候補を選ぶ、のどれかで閉じる。
 * 高さは覆う部品 (帯とキー) と同じにする。キーボードの高さが変わると、入力欄のアプリの画面が動いてしまう
 */
@SuppressLint("ViewConstructor")
class CandList(
    ctx: Context,
    theme: Map<String, Int>,
    private val covered: List<View>,
    private val window: () -> Dialog?,
    private val onClose: () -> Unit,
) : LinearLayout(ctx) {
    val row = WrapRow(ctx, CandRow.lineColor(theme.getValue("textSecondary")), fill = true)
    val scroll = ScrollView(ctx).apply {
        isVerticalScrollBarEnabled = false
        addView(row, ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
    }
    val isOpen get() = visibility == View.VISIBLE

    init {
        val side = (44 * resources.displayMetrics.density).toInt()
        orientation = HORIZONTAL
        visibility = View.GONE
        addView(scroll, LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f))
        addView(arrow(ctx, theme, "候補の一覧を閉じる", onClose).apply { rotation = 180f }, LayoutParams(side, side))
    }

    fun open() {
        if (isOpen) return
        layoutParams = layoutParams.apply { height = covered.sumOf { it.height } }
        for (v in covered) v.visibility = View.GONE
        scroll.scrollTo(0, 0)
        visibility = View.VISIBLE
        catchBack(true)
    }

    fun close() {
        if (!isOpen) return
        catchBack(false)
        visibility = View.GONE
        for (v in covered) v.visibility = View.VISIBLE
        row.removeAllViews()
    }

    private var back: Any? = null

    /** 開いている間だけ「戻る」を受け取る。Android 13 から、戻る操作はキーとして届かず、そのままだとキーボードごと閉じる */
    private fun catchBack(on: Boolean) {
        if (Build.VERSION.SDK_INT < 33) return   // 前の版は onKeyUp に届く
        val d = window()?.onBackInvokedDispatcher ?: return
        if (on) back = OnBackInvokedCallback { onClose() }.also { d.registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_OVERLAY, it) }
        else (back as? OnBackInvokedCallback)?.let { d.unregisterOnBackInvokedCallback(it); back = null }
    }

    companion object {
        fun arrow(ctx: Context, theme: Map<String, Int>, label: String, onClick: () -> Unit) = ImageView(ctx).apply {
            setImageDrawable(ctx.getDrawable(R.drawable.ic_expand)?.mutate()?.apply { setTint(theme.getValue("textPrimary")) })
            scaleType = ImageView.ScaleType.CENTER
            contentDescription = label
            setOnClickListener { onClick() }
        }
    }
}
