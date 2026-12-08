package com.shunti.japaneseime

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.text.TextPaint
import android.text.TextUtils
import android.view.MotionEvent
import android.view.View

/**
 * 声の入力の画面 (2026-12-09)。声の入力の間はキーボードの場所に出す。
 * - 録音中: 声に合わせて動くスペクトラムと、大きい「確定」(録音を止めて変換する)
 * - 結果: Windows の声の窓と同じ文節ツリー。文節を押すと、その区間の候補と区切りの「短く」「長く」。
 *   文節を選んでいない時は、ほかの文 (文全体の 2〜4 位)。大きい「確定」で今の文を入れる
 */
class VoicePanel(context: Context, private val haptic: () -> Unit) : View(context) {
    interface Host {
        fun voiceStop()                 // 録音中の確定: 止めて変換する
        fun voiceCancel()               // 録音・結果を捨ててキーボードに戻る
        fun voiceCommit(text: String)   // 文を入れる
    }

    var host: Host? = null
    var theme: Map<String, Int> = emptyMap()
    var totalH = 0f

    enum class Mode { RECORDING, BUSY, RESULT }
    var mode = Mode.RECORDING
        private set
    private var busyLabel = ""
    private var sec = 0f
    private val levels = FloatArray(VoiceEngine.BANDS)

    // 結果
    private var tree: VoiceTree? = null
    private var cands: List<String> = emptyList()
    // top = 認識の 1 位 (学習の鍵)、picked = 候補から選び直した、learned = 覚えた語で 1 位を置き換えた (12/09 声の学習)
    private data class Seg(val s: Int, val e: Int, var text: String, val top: String = text, var picked: Boolean = false, var learned: Boolean = false)
    /** 声の入力の学習 (設定でオフなら null か enabled = false) */
    var learn: VoiceLearn? = null
    private val segs = ArrayList<Seg>()
    private var sel = -1
    private var more = false

    private val dp = resources.displayMetrics.density
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = TextPaint(Paint.ANTI_ALIAS_FLAG).apply { typeface = JpFont.get(context) }

    // 押せる所 (onDraw が書く)
    private var hitConfirm = RectF()
    private var hitCancel = RectF()
    private var hitShort = RectF()
    private var hitLong = RectF()
    private var hitMore = RectF()
    private val hitSegs = ArrayList<RectF>()
    private val hitCands = ArrayList<RectF>()
    private val hitAlts = ArrayList<RectF>()

    fun showRecording() {
        mode = Mode.RECORDING
        sec = 0f
        levels.fill(0f)
        invalidate()
    }

    fun showBusy(label: String) {
        mode = Mode.BUSY
        busyLabel = label
        invalidate()
    }

    fun setLevels(lv: FloatArray, seconds: Float) {
        // 上がる時は半分ずつ、下がる時はゆっくり (動きを落ち着かせる)
        for (i in levels.indices) levels[i] = if (lv[i] > levels[i]) levels[i] * 0.5f + lv[i] * 0.5f else levels[i] * 0.85f + lv[i] * 0.15f
        sec = seconds
        if (mode == Mode.RECORDING) invalidate()
    }

    fun showResult(c: List<String>, t: VoiceTree?) {
        mode = Mode.RESULT
        cands = c
        tree = t
        segs.clear()
        sel = -1
        more = false
        if (t != null && !fillFrom(0)) segs.clear()   // ツリーが文の最後まで届かなければ、文の候補だけを並べる
        if (t != null) for (sg in segs) learn?.pick(sg.top, t.cands(sg.s, sg.e))?.let { if (it != sg.text) { sg.text = it; sg.learned = true } }
        invalidate()
    }

    private fun sentence() = segs.joinToString("") { it.text }

    /** 位置 p から最後までの最良の区切りを segs の後ろに足す。最後まで届かなければ false (足さない) */
    private fun fillFrom(p: Int): Boolean {
        val t = tree ?: return false
        val b = t.bestFrom(p)
        if (p < t.n && (b.isEmpty() || b.last().second != t.n)) return false
        for ((s, e) in b) segs.add(Seg(s, e, t.textOf(s, e)))
        return true
    }

    /** 選んでいる文節の区切りを動かす (dir = -1 短く・+1 長く)。後ろを最後まで並べられる一番近い終わりへ */
    private fun moveEnd(dir: Int) {
        val t = tree ?: return
        val cur = segs.getOrNull(sel) ?: return
        var ends = t.endsFrom(cur.s)
        if (dir < 0) ends = ends.reversed()
        for (e in ends) {
            if ((dir < 0 && e >= cur.e) || (dir > 0 && e <= cur.e)) continue
            val keep = segs.map { it.copy() }
            while (segs.size > sel) segs.removeAt(segs.size - 1)
            segs.add(Seg(cur.s, e, t.textOf(cur.s, e)))
            if (fillFrom(e)) { more = false; return }
            segs.clear(); segs.addAll(keep)
        }
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), totalH.toInt())
    }

    private fun col(k: String) = theme[k] ?: 0xFF808080.toInt()

    private fun box(c: Canvas, r: RectF, label: String, bg: Int, fg: Int, sizeSp: Float, center: Boolean = true) {
        paint.color = bg
        c.drawRoundRect(r, 8 * dp, 8 * dp, paint)
        text.color = fg
        text.textSize = sizeSp * dp
        val pad = 10 * dp
        val s = TextUtils.ellipsize(label, text, r.width() - 2 * pad, TextUtils.TruncateAt.END).toString()
        val w = text.measureText(s)
        val x = if (center) r.centerX() - w / 2 else r.left + pad
        val y = r.centerY() - (text.descent() + text.ascent()) / 2
        c.drawText(s, x, y, text)
    }

    override fun onDraw(c: Canvas) {
        val W = width.toFloat()
        val H = height.toFloat()
        val m = 8 * dp
        hitSegs.clear(); hitCands.clear(); hitAlts.clear()
        hitShort.setEmpty(); hitLong.setEmpty(); hitMore.setEmpty()
        c.drawColor(col("panelBg"))
        // 下の行: 取り消し (小) と確定 (大)
        val bh = 56 * dp
        val by = H - bh - m
        hitCancel = RectF(m, by, m + (W - 3 * m) * 0.3f, by + bh)
        hitConfirm = RectF(hitCancel.right + m, by, W - m, by + bh)
        val confirmOk = mode == Mode.RECORDING || (mode == Mode.RESULT && (segs.isNotEmpty() || cands.isNotEmpty()))
        box(c, hitCancel, "取り消し", col("specialBg"), col("textPrimary"), 16f)
        box(c, hitConfirm, "確定", if (confirmOk) col("accent") else col("specialBg"), if (confirmOk) col("onAccent") else col("textSecondary"), 20f)
        val top = m
        val bottom = by - m

        when (mode) {
            Mode.RECORDING -> {
                // スペクトラム: 中央から上下に伸びる棒
                val n = levels.size
                val gap = 3 * dp
                val bw = (W - 2 * m - gap * (n - 1)) / n
                val mid = (top + bottom) / 2 + 8 * dp
                val maxH = (bottom - top - 28 * dp) / 2
                paint.color = col("accent")
                for (i in 0 until n) {
                    val h = maxOf(2 * dp, levels[i] * maxH)
                    val x = m + i * (bw + gap)
                    c.drawRoundRect(RectF(x, mid - h, x + bw, mid + h), bw / 2, bw / 2, paint)
                }
                text.color = col("textSecondary")
                text.textSize = 13 * dp
                c.drawText("話してください  %.1f 秒".format(sec), m, top + 14 * dp, text)
            }
            Mode.BUSY -> {
                text.color = col("textSecondary")
                text.textSize = 18 * dp
                val w = text.measureText(busyLabel)
                c.drawText(busyLabel, W / 2 - w / 2, (top + bottom) / 2, text)
            }
            Mode.RESULT -> drawResult(c, W, top, bottom, m)
        }
    }

    private fun drawResult(c: Canvas, W: Float, top: Float, bottom: Float, m: Float) {
        var y = top
        if (segs.isEmpty()) {
            // ツリーが無い: 文の候補を縦に (押すと入れる)
            val rh = 40 * dp
            for ((i, s) in cands.withIndex()) {
                if (y + rh > bottom) break
                val r = RectF(m, y, W - m, y + rh)
                box(c, r, s, if (i == 0) col("accentSoft") else col("keyBg"), col("textPrimary"), 17f, center = false)
                hitAlts.add(r)
                y += rh + 4 * dp
            }
            return
        }
        // 文節 (折り返して並べる)
        val sh = 42 * dp
        var x = m
        text.textSize = 19 * dp
        for ((i, s) in segs.withIndex()) {
            val w = minOf(text.measureText(s.text) + 22 * dp, W - 2 * m)
            if (x + w > W - m) { x = m; y += sh + 4 * dp }
            val r = RectF(x, y, x + w, y + sh)
            box(c, r, s.text, if (i == sel) col("accent") else col("keyBg"), if (i == sel) col("onAccent") else col("textPrimary"), 19f)
            hitSegs.add(r)
            x += w + 4 * dp
        }
        y += sh + 8 * dp
        val t = tree
        val cur = segs.getOrNull(sel)
        if (cur != null && t != null) {
            // 区切りの調整
            val bw = 76 * dp
            val bh = 32 * dp
            hitShort = RectF(m, y, m + bw, y + bh)
            hitLong = RectF(hitShort.right + 4 * dp, y, hitShort.right + 4 * dp + bw, y + bh)
            box(c, hitShort, "短く", col("specialBg"), col("textPrimary"), 14f)
            box(c, hitLong, "長く", col("specialBg"), col("textPrimary"), 14f)
            val list = t.cands(cur.s, cur.e)
            if (!more && list.size > 6) {
                hitMore = RectF(W - m - bw, y, W - m, y + bh)
                box(c, hitMore, "もっと", col("specialBg"), col("textPrimary"), 14f)
            }
            y += bh + 6 * dp
            // 区間の候補 (3 列)
            val nc = minOf(list.size, if (more) 12 else 6)
            val cw = (W - 2 * m - 8 * dp) / 3
            val ch = 38 * dp
            for (k in 0 until nc) {
                val r = RectF(m + (k % 3) * (cw + 4 * dp), y + (k / 3) * (ch + 4 * dp), m + (k % 3) * (cw + 4 * dp) + cw, y + (k / 3) * (ch + 4 * dp) + ch)
                if (r.bottom > bottom) break
                box(c, r, list[k], if (list[k] == cur.text) col("accentSoft") else col("keyBg"), col("textPrimary"), 16f)
                hitCands.add(r)
            }
        } else if (cands.size > 1) {
            // ほかの文 (文全体の候補の 2 位から)
            text.color = col("textSecondary")
            text.textSize = 12 * dp
            c.drawText("ほかの文", m, y + 12 * dp, text)
            y += 18 * dp
            val rh = 36 * dp
            for (i in 1 until minOf(cands.size, 4)) {
                if (y + rh > bottom) break
                val r = RectF(m, y, W - m, y + rh)
                box(c, r, cands[i], col("keyBg"), col("textPrimary"), 15f, center = false)
                hitAlts.add(r)
                y += rh + 4 * dp
            }
        }
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(ev: MotionEvent): Boolean {
        if (ev.action != MotionEvent.ACTION_UP) return true
        val x = ev.x
        val y = ev.y
        val h = host ?: return true
        if (hitCancel.contains(x, y)) { haptic(); h.voiceCancel(); return true }
        if (hitConfirm.contains(x, y)) {
            when (mode) {
                Mode.RECORDING -> { haptic(); h.voiceStop() }
                Mode.RESULT -> {
                    val s = if (segs.isNotEmpty()) sentence() else cands.firstOrNull()
                    if (!s.isNullOrEmpty()) {
                        haptic()
                        tree?.let { t -> if (segs.isNotEmpty()) learn?.learn(t, segs.map { VoiceLearn.Seg(it.s, it.e, it.top, it.text, it.picked, it.learned) }) }
                        h.voiceCommit(s)
                    }
                }
                else -> {}
            }
            return true
        }
        if (mode != Mode.RESULT) return true
        for ((i, r) in hitSegs.withIndex()) if (r.contains(x, y)) {
            haptic(); sel = if (sel == i) -1 else i; more = false; invalidate(); return true
        }
        if (hitShort.contains(x, y)) { haptic(); moveEnd(-1); invalidate(); return true }
        if (hitLong.contains(x, y)) { haptic(); moveEnd(+1); invalidate(); return true }
        if (hitMore.contains(x, y)) { haptic(); more = true; invalidate(); return true }
        val cur = segs.getOrNull(sel)
        if (cur != null) {
            val list = tree?.cands(cur.s, cur.e) ?: emptyList()
            for ((k, r) in hitCands.withIndex()) if (r.contains(x, y) && k < list.size) {
                haptic(); cur.text = list[k]; cur.picked = true; invalidate(); return true
            }
        }
        for ((i, r) in hitAlts.withIndex()) if (r.contains(x, y)) {
            // ツリーが無い時は 1 位から、ある時は 2 位から並べている
            val s = cands.getOrNull(if (segs.isEmpty()) i else i + 1)
            if (s != null) { haptic(); h.voiceCommit(s) }
            return true
        }
        return true
    }
}
