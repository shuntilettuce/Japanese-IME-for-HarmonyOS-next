package com.shunti.japaneseime

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.os.Handler
import android.os.Looper
import android.view.MotionEvent
import android.view.View

/**
 * QWERTY のキーボード (HarmonyOS 版 components/KeyboardView.ets)。かなモードではローマ字で打つ。
 * 5 段: 数字 / q〜p / a〜l (かなでは最後に ー) / ⇧ z〜m ⌫ / [あA1] [記号] [、] [空白] [。] [確定]。
 * 配置の表は Tables (HarmonyOS 版から生成)。描画も当たり判定も自前。
 */
@SuppressLint("ViewConstructor")
class QwertyKeyboardView(
    context: Context,
    private val h: InputHandler,
    private val tables: Tables,
    private val haptic: () -> Unit,
    private val special: (String) -> Unit,   // 長押しの操作 ("onehand-left" / "onehand-right")
) : View(context) {

    var theme: Map<String, Int> = tables.LIGHT_THEME
        set(v) { field = v; invalidate() }
    var totalH = 0f

    private val dp = resources.displayMetrics.density
    private val keyPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER; typeface = JpFont.get(context) }
    private val rect = RectF()

    /** キー 1 つ: 表示・動作・幅 (1 = 普通のキー) */
    private data class Key(val label: String, val action: String, val w: Float = 1f)

    private var shift = 0   // 0 なし, 1 次の 1 字だけ大文字, 2 ずっと大文字
    private var pressed: Key? = null
    private var activeId = -1   // 押しているキーの指
    private var laidOut: List<Pair<Key, RectF>> = emptyList()
    private val timers = Handler(Looper.getMainLooper())
    private var repeating: Runnable? = null

    private val kana get() = h.inputMode == InputHandler.InputMode.HIRAGANA

    // ---- グライド入力 (HarmonyOS 版 KeyboardView.ets の onGlideTouch と同じ。2026-12-08) ----
    /** 設定のグライド入力 (既定オフ) */
    var glide = false
    private var gTrack = false       // 字のキーの上で押して、なぞりを集めている
    private var gActive = false      // なぞりと決まった (このあと指を離してもキーの打鍵にしない)
    private var gPts = ArrayList<Float>()   // 軌跡 (x, y の並び、この View の座標)
    private var gX0 = 0f
    private var gY0 = 0f
    private var gBusy = false        // 途中結果を計算中 (重なったら次の分は飛ばす)
    private var gPrevAt = 0L
    private var gSeq = 0             // なぞりの番号 (前のなぞりの途中結果が遅れて届いたら捨てる)
    private var glidePrev = ""       // 途中結果 (今指を離したら入る語)。指の上に浮かせる
    private var glidePrevX = 0f
    private var glidePrevY = 0f
    private val trailPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeJoin = Paint.Join.ROUND
        strokeCap = Paint.Cap.ROUND
    }
    private val trailPath = Path()

    /** なぞりで解くキー (かなは ー も)。英字の形では ー が無い */
    private fun glideKeys() = if (kana) GLIDE_KEYS else GLIDE_KEYS.replace("-", "")

    private fun glideRect(c: Char): RectF? = laidOut.firstOrNull { it.first.action == "char:$c" }?.second

    /** キーの横の間隔 (q と w の中心の距離) */
    private fun keyPitch(): Float {
        val q = glideRect('q')
        val w = glideRect('w')
        return if (q != null && w != null) w.centerX() - q.centerX() else width / 10f
    }

    private fun onGlideKey(x: Float, y: Float): Boolean {
        val k = keyAt(x, y) ?: return false
        return k.action.startsWith("char:") && k.action.substring(5).let { it.length == 1 && it[0] in glideKeys() }
    }

    private fun resetGlide() {
        gTrack = false
        gActive = false
        gSeq++
        glidePrev = ""
    }

    /** キーの中心と軌跡を、キーの横の間隔を 1 にした単位にする。返り値 = (キーの文字, キーの中心, 軌跡) */
    private fun glideArgs(): Triple<String, FloatArray, FloatArray> {
        val p = keyPitch()
        val ks = StringBuilder()
        val kxy = ArrayList<Float>()
        for (c in glideKeys()) {
            val r = glideRect(c) ?: continue
            ks.append(c)
            kxy.add(r.centerX() / p)
            kxy.add(r.centerY() / p)
        }
        return Triple(ks.toString(), kxy.toFloatArray(), FloatArray(gPts.size) { gPts[it] / p })
    }

    private fun caps() = if (shift == 2) 2 else if (shift == 1) 1 else 0

    /** 途中結果: 0.1 秒ごとに、今までの軌跡で解いて指の上に出す。計算中なら飛ばす */
    private fun updateGlidePreview() {
        val now = System.currentTimeMillis()
        if (gBusy || now - gPrevAt < 100 || gPts.size < 8) return
        gBusy = true
        gPrevAt = now
        val seq = gSeq
        val (ks, kxy, pts) = glideArgs()
        val lx = gPts[gPts.size - 2]
        val ly = gPts[gPts.size - 1]
        h.glidePreview(ks, kxy, pts, caps()) { t ->
            gBusy = false
            if (seq != gSeq || !gActive) return@glidePreview
            glidePrev = t
            glidePrevX = maxOf(48 * dp, lx)
            glidePrevY = maxOf(34 * dp, ly - 1.1f * keyPitch())   // 上の段でも欄の外に切れないように
            invalidate()
        }
    }

    private fun finishGlide() {
        val (ks, kxy, pts) = glideArgs()
        haptic()
        // 英字の大文字: Shift なら頭だけ、Caps Lock なら全部 (Shift はキーを打った時と同じく 1 回で戻す)
        val c = caps()
        if (shift == 1) shift = 0
        h.handleGlide(ks, kxy, pts, c)
    }

    private fun drawGlide(canvas: Canvas) {
        if (!gActive || gPts.size < 4) return
        trailPath.reset()
        val from = maxOf(0, gPts.size - 120) and 1.inv()
        trailPath.moveTo(gPts[from], gPts[from + 1])
        var i = from + 2
        while (i + 1 < gPts.size) { trailPath.lineTo(gPts[i], gPts[i + 1]); i += 2 }
        trailPaint.color = theme.getValue("accent")
        trailPaint.alpha = 153   // 0.6
        trailPaint.strokeWidth = 5 * dp
        canvas.drawPath(trailPath, trailPaint)
        if (glidePrev.isEmpty()) return
        text.textSize = 18 * dp
        val tw = text.measureText(glidePrev)
        val bh = 18 * dp + 8 * dp
        rect.set(glidePrevX - tw / 2 - 12 * dp, glidePrevY - bh, glidePrevX + tw / 2 + 12 * dp, glidePrevY)
        keyPaint.color = theme.getValue("candidateBg")
        keyPaint.setShadowLayer(4 * dp, 0f, 1 * dp, theme.getValue("shadowColor"))
        canvas.drawRoundRect(rect, 16 * dp, 16 * dp, keyPaint)
        keyPaint.clearShadowLayer()
        text.color = theme.getValue("textPrimary")
        canvas.drawText(glidePrev, rect.centerX(), rect.centerY() - (text.descent() + text.ascent()) / 2, text)
    }

    private val modeKey = ModeKey(context)

    /** 字のキーの長押しで記号を打つ (KeySymbols)。右上に小さく出す */
    var symbols = false
    private fun symbolOf(k: Key?) = if (symbols && k != null) KeySymbols.of(k.action, kana) else null

    private fun typeSymbol(s: String) {
        resetGlide()   // 記号を打った後に指をずらしても、なぞりにしない
        press(Key(s, (if (s in "！？") "punct:" else "digit:") + s))
        invalidate()
    }

    private fun drawSymbol(canvas: Canvas, s: String, fit: Float) {
        text.color = theme.getValue("textSecondary")
        text.textSize = 12 * dp * fit
        canvas.drawText(s, rect.right - 8 * dp * fit, rect.top + 13 * dp * fit, text)
    }

    /** 左右に分けるときの片側の幅 (0 = 分けない)。段ごとに「左 5 つ分・間・右 5 つ分」に並べる (SplitKeys) */
    var split = 0f

    /** Gboard の分割と同じ並び: v は左右の両方に置き、空白は間をまたぐ。gap = 間の幅 (キーいくつ分か) */
    private fun splitRows(rs: List<List<Key>>, gap: Float): List<List<Key>> {
        fun List<Key>.of(a: String) = first { it.action == a }
        fun List<Key>.width() = sumOf { it.w.toDouble() }.toFloat()
        fun join(l: List<Key>, r: List<Key>) = l + Key("", "gap", gap + 5f - l.width()) + r + Key("", "gap", 5f - r.width())
        val z = rs[3]
        val letters = z.subList(1, z.size - 1)   // z x c v b n m
        val b = rs[4]
        val p = b.filter { it.action.startsWith("punct:") }
        val l = listOf(b.of("mode").copy(w = 1.2f), b.of("symbol").copy(w = 1f), p[0].copy(w = 0.9f))
        val r = listOf(p[1].copy(w = 0.9f), b.of("left").copy(w = 0.9f), b.of("right").copy(w = 0.9f), b.of("enter").copy(w = 1.4f))
        return rs.take(3).map { join(it.take(5), it.drop(5)) } + listOf(
            join(listOf(z.of("shift").copy(w = 1f)) + letters.take(4), letters.drop(3) + z.of("del").copy(w = 1f)),
            l + b.of("space").copy(w = gap + 10f - l.width() - r.width()) + r,
        )
    }

    private fun rows(): List<List<Key>> {
        val r = tables.QWERTY_ROWS
        val row1 = if (kana) r[1] else tables.QWERTY_ROW1_ALPHANUMERIC
        fun letters(l: List<String>) = l.map { Key(it, "char:$it") }
        val modeLabel = if (kana) "あA" else "Aあ"
        val space = when {
            !kana -> "space"
            else -> h.spaceLabel("空白")
        }
        return listOf(
            tables.QWERTY_NUMBER_ROW.map { Key(it, "digit:$it") },
            letters(r[0]),
            letters(row1),
            listOf(Key(if (shift == 2) "⇪" else "⇧", "shift", 1.5f)) + letters(r[2]) + Key("⌫", "del", 1.5f),
            // ◄/► はスペースの右に並べる (長押しで続けて動く)。幅の合計は 10
            listOf(
                Key(modeLabel, "mode", 1.3f), Key("記号", "symbol", 1.1f), Key(if (kana) "、" else ",", "punct:" + if (kana) "、" else ",", 0.9f),
                Key(space, "space", 2.6f), Key("◀", "left", 0.9f), Key("▶", "right", 0.9f),
                Key(if (kana) "。" else ".", "punct:" + if (kana) "。" else ".", 0.9f),
                Key(h.enterLabel(), "enter", 1.4f),
            ),
        )
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension(MeasureSpec.getSize(widthMeasureSpec), totalH.toInt())
    }

    override fun onDraw(canvas: Canvas) {
        keyPaint.color = theme.getValue("panelBg")
        canvas.drawRect(0f, 0f, width.toFloat(), height.toFloat(), keyPaint)
        val unit = if (split > 0) split / 5f else width / 10f
        val rs = rows().let { if (split > 0) splitRows(it, width / unit - 10f) else it }
        val rowH = (height - 8 * dp) / rs.size
        val fit = fitScale(unit - 5 * dp, rowH - 6 * dp, 31 * dp, 61 * dp)   // 基準は幅 360dp・高さ 100% のキー (KeyboardView の fitScale)
        val out = ArrayList<Pair<Key, RectF>>()
        for ((ri, row) in rs.withIndex()) {
            val total = row.sumOf { it.w.toDouble() }.toFloat()
            var x = (width - total * unit) / 2   // 9 字の段は真ん中に寄せる
            val top = 4 * dp + ri * rowH
            for (k in row) {
                if (k.action == "gap") { x += k.w * unit; continue }
                val r = RectF(x, top, x + k.w * unit, top + rowH)
                out.add(k to r)
                rect.set(r.left + 2.5f * dp, r.top + 3 * dp, r.right - 2.5f * dp, r.bottom - 3 * dp)
                val special = !k.action.startsWith("char:") && !k.action.startsWith("digit:") && k.action != "space"
                keyPaint.color = theme.getValue(
                    when {
                        k == pressed -> if (special) "funcBg" else "accentSoft"
                        k.action == "enter" && h.inputState != InputHandler.InputState.IDLE -> "accent"
                        k.action == "shift" && shift > 0 -> "accent"
                        special -> "specialBg"
                        else -> "keyBg"
                    },
                )
                canvas.drawRoundRect(rect, 7 * dp, 7 * dp, keyPaint)
                val onAccent = (k.action == "enter" && h.inputState != InputHandler.InputState.IDLE) || (k.action == "shift" && shift > 0)
                text.color = theme.getValue(if (onAccent) "onAccent" else "textPrimary")
                if (k.action == "shift") { ShiftMark.draw(canvas, rect, dp * fit, text.color, shift); x += k.w * unit; continue }
                val label = if (k.action.startsWith("char:") && shift > 0) k.label.uppercase() else k.label
                text.textSize = (if (label.length > 1) 13 else if (ri == 0) 16 else 19) * dp * fit
                if (k.action == "mode") modeKey.draw(canvas, rect, dp * fit, theme, h)
                else canvas.drawText(label, rect.centerX(), rect.centerY() - (text.descent() + text.ascent()) / 2, text)
                symbolOf(k)?.let { drawSymbol(canvas, it, fit) }
                x += k.w * unit
            }
        }
        laidOut = out
        drawGlide(canvas)
    }

    private fun keyAt(x: Float, y: Float) = laidOut.firstOrNull { it.second.contains(x, y) }?.first

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                // 2 本目の指が触れたら、前の指のキーをその時点で確定して、新しい指に移る (速く打つと指が重なる)
                if (e.actionMasked == MotionEvent.ACTION_POINTER_DOWN) {
                    // 2 本目の指 (速い打鍵) が来たらなぞりはやめる。なぞりと決まった後なら前の指は打鍵にしない
                    if (gActive) pressed = null
                    resetGlide()
                    release()
                }
                val i = e.actionIndex
                activeId = e.getPointerId(i)
                pressed = keyAt(e.getX(i), e.getY(i))
                if (e.actionMasked == MotionEvent.ACTION_DOWN && glide && split == 0f) {   // 左右に分けたときは、間をまたいでなぞれない
                    resetGlide()
                    gTrack = onGlideKey(e.getX(i), e.getY(i))
                    gPts = arrayListOf(e.getX(i), e.getY(i))
                    gX0 = e.getX(i)
                    gY0 = e.getY(i)
                }
                haptic()
                longFired = false
                when (pressed?.action) {
                    "del" -> startRepeat { h.handleBackspace() }
                    "left" -> startRepeat { h.handleCursorLeft() }
                    "right" -> startRepeat { h.handleCursorRight() }
                    "symbol" -> armLong("onehand-left")    // 長押しで片手 (左)。もう一度で元に戻る
                    "space" -> armLong("onehand-right")    // 長押しで片手 (右)
                }
                symbolOf(pressed)?.let { armLong(SYM + it) }
                invalidate()
            }
            MotionEvent.ACTION_MOVE -> {
                // 押したまま隣のキーへずらしたら、離した所のキーにする (打ち間違いを直せる)
                val i = e.findPointerIndex(activeId)
                if (gTrack && i >= 0) {
                    // 途中の点 (履歴) も拾う (速くなぞると 1 回の MOVE に何点も入る)
                    for (hh in 0 until e.historySize) { gPts.add(e.getHistoricalX(i, hh)); gPts.add(e.getHistoricalY(i, hh)) }
                    gPts.add(e.getX(i))
                    gPts.add(e.getY(i))
                    if (!gActive && Math.hypot((e.getX(i) - gX0).toDouble(), (e.getY(i) - gY0).toDouble()) > GLIDE_START * keyPitch()) {
                        gActive = true
                        cancelLong()
                        pressed = null
                    }
                    if (gActive) {
                        updateGlidePreview()
                        invalidate()
                        return true
                    }
                }
                val k = if (i >= 0) keyAt(e.getX(i), e.getY(i)) else null
                if (k != null && k != pressed && pressed?.action !in setOf("del", "left", "right")) {
                    cancelLong()
                    pressed = k
                    invalidate()
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                if (gActive && e.getPointerId(e.actionIndex) == activeId) {   // なぞりの終わり: キーの打鍵にしない
                    gPts.add(e.getX(e.actionIndex))
                    gPts.add(e.getY(e.actionIndex))
                    pressed = null
                    release()
                    finishGlide()
                    resetGlide()
                    invalidate()
                    return true
                }
                gTrack = false
                if (e.getPointerId(e.actionIndex) == activeId) release()   // 前の指が後から離れたときは確定済み
                invalidate()
            }
            MotionEvent.ACTION_CANCEL -> {
                resetGlide()
                stopRepeat()
                cancelLong()
                pressed = null
                activeId = -1
                invalidate()
            }
        }
        return true
    }

    /** 押している指のキーを確定する */
    private fun release() {
        stopRepeat()
        cancelLong()
        if (!longFired) pressed?.let { press(it) }
        pressed = null
        activeId = -1
    }

    private fun press(k: Key) {
        val a = k.action
        when {
            a.startsWith("char:") -> {
                val c = a.substring(5)
                h.handleKeyPress(if (shift > 0) c.uppercase() else c)   // かなでも Shift で大文字 (そこから英字のまま、PC と同じ)
                if (shift == 1) shift = 0
            }
            a.startsWith("punct:") && kana -> h.handlePunctKey(a.substringAfter(':'))
            a.startsWith("digit:") || a.startsWith("punct:") -> {
                val c = a.substringAfter(':')
                when {
                    !kana -> h.handleKeyPress(c)
                    h.inputState == InputHandler.InputState.IDLE -> h.insertText(c)
                    else -> h.handleDirectKana(c)
                }
            }
            a == "shift" -> shift = (shift + 1) % 3
            a == "space" -> h.handleSpaceKey()
            a == "enter" -> h.handleEnterKey()
            a == "mode" -> h.cycleInputMode()
            a == "symbol" -> {
                h.commitTopCandidate()
                h.subMode = InputHandler.SubMode.SYMBOL
                h.updateView()
            }
        }
    }

    private var longFired = false
    private var longPress: Runnable? = null

    private fun armLong(action: String) {
        val r = Runnable {
            longFired = true
            haptic()
            if (action.startsWith(SYM)) typeSymbol(action.substring(SYM.length)) else special(action)
        }
        longPress = r
        timers.postDelayed(r, KeyboardView.LONG_MS)
    }

    private fun cancelLong() {
        longPress?.let { timers.removeCallbacks(it) }
        longPress = null
    }

    private fun startRepeat(action: () -> Unit) {
        action()
        val r = object : Runnable {
            override fun run() {
                action()
                timers.postDelayed(this, 100)
            }
        }
        repeating = r
        timers.postDelayed(r, 500)
    }

    private fun stopRepeat() {
        repeating?.let { timers.removeCallbacks(it) }
        repeating = null
    }

    companion object {
        private const val SYM = "sym:"
        private const val GLIDE_KEYS = "qwertyuiopasdfghjkl-zxcvbnm"
        // 押した所からキーの横の間隔のこの倍だけ動いたらなぞりとみなす (打鍵のずれでは届かない)
        private const val GLIDE_START = 0.8
    }
}
