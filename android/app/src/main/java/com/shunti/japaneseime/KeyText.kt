package com.shunti.japaneseime

import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF

/** キーの字の大きさ。どの配列も、字の大きさは fitScale の値に掛けて決めているので、そこに倍率を掛ける */
object KeyText {
    const val MIN = 80
    const val MAX = 150

    /** 設定の値 (%)。キーボードを作るときに KkcIme が入れる */
    @Volatile var percent = 100

    /**
     * base = fitScale が決めた大きさ。w・h = キーの大きさ、refW・refH = その配列の基準のキーの大きさ (どちらも px)。
     * 大きくするのは、真ん中の字が上下左右の小さい字に重ならない所まで
     */
    fun scale(base: Float, w: Float, h: Float, refW: Float, refH: Float, percent: Int = this.percent): Float {
        val f = base * percent / 100f
        return if (percent <= 100) f else minOf(f, maxOf(base, limit(w, h, refW, refH)))
    }

    private fun limit(w: Float, h: Float, refW: Float, refH: Float): Float {
        if (refW < refH * 0.6f) {   // QWERTY (31 × 61)。小さい字は右上だけなので、縦か横のどちらかで離れていればよい
            val dp = refW / 31
            return minOf(maxOf(h / (41 * dp), w / (42 * dp)), w / (24 * dp))   // 後ろの分は「記号」がキーに収まる幅
        }
        val room = if (refH > refW * 0.8f) 1.35f else 1.17f   // フリック (66 × 61)・GODAN (66 × 48)
        return room * minOf(w / refW, h / refH)
    }
}

/** 大文字のキーの矢印。フォントの ⇧ は絵が小さいので、⌫ と同じくらいの大きさで描く */
object ShiftMark {
    private val pen = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeJoin = Paint.Join.ROUND; strokeCap = Paint.Cap.ROUND }
    private val arrow = Path()

    /** state: 0 オフ・1 次の 1 字だけ大文字・2 ずっと大文字 (下に線)。unit = 1dp に字の倍率を掛けたもの */
    fun draw(canvas: Canvas, rect: RectF, unit: Float, color: Int, state: Int) {
        val u = minOf(unit, (rect.width() - 4 * unit) / 18f)
        val x = rect.centerX()
        val y = rect.centerY() - (if (state == 2) 2 * u else 0f)
        arrow.rewind()
        arrow.moveTo(x, y - 8 * u)
        arrow.lineTo(x + 8.5f * u, y + 0.5f * u)
        arrow.lineTo(x + 4 * u, y + 0.5f * u)
        arrow.lineTo(x + 4 * u, y + 7 * u)
        arrow.lineTo(x - 4 * u, y + 7 * u)
        arrow.lineTo(x - 4 * u, y + 0.5f * u)
        arrow.lineTo(x - 8.5f * u, y + 0.5f * u)
        arrow.close()
        pen.color = color
        pen.strokeWidth = 1.5f * u
        pen.style = if (state > 0) Paint.Style.FILL_AND_STROKE else Paint.Style.STROKE
        canvas.drawPath(arrow, pen)
        if (state == 2) canvas.drawLine(x - 4 * u, y + 11 * u, x + 4 * u, y + 11 * u, pen)
    }
}

/** 設定: キーの字の大きさ (%)。100 = 標準 */
internal var Settings.keyTextPercent: Int
    get() = prefs.getInt("keyTextPercent", 100).coerceIn(KeyText.MIN, KeyText.MAX)
    set(v) = prefs.edit().putInt("keyTextPercent", v).apply()
