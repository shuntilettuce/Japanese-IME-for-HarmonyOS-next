package com.shunti.japaneseime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface

/** 「あA1」キーの字。並びは いつも あ・A・1 のままで、今のモードの字だけを大きく太く出す */
class ModeKey(context: Context) {
    private val now = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.create(JpFont.get(context), Typeface.BOLD) }
    private val rest = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = JpFont.get(context) }

    /** unit = 1dp にキーの大きさの倍率を掛けたもの */
    fun draw(canvas: Canvas, rect: RectF, unit: Float, theme: Map<String, Int>, h: InputHandler) {
        val cur = current(h.inputMode == InputHandler.InputMode.ALPHANUMERIC, h.subMode == InputHandler.SubMode.NUMERIC)
        val marks = marks(h.settings.numericPad || cur == 2)
        fun p(i: Int) = if (i == cur) now else rest
        now.textSize = 22 * unit
        rest.textSize = 12 * unit
        val gap = 1.5f * unit
        fun width() = marks.indices.sumOf { p(it).measureText(marks[it]).toDouble() }.toFloat() + gap * (marks.size - 1)
        val room = rect.width() - 4 * unit
        if (width() > room) {   // 幅の狭いキーでは、はみ出さない大きさに
            val s = (room - gap * (marks.size - 1)) / (width() - gap * (marks.size - 1))
            now.textSize *= s
            rest.textSize *= s
        }
        now.color = theme.getValue("textPrimary")
        rest.color = theme.getValue("textSecondary")
        var x = rect.centerX() - width() / 2
        val y = rect.centerY() - (now.descent() + now.ascent()) / 2   // 下をそろえる
        for ((i, m) in marks.withIndex()) {
            canvas.drawText(m, x, y, p(i))
            x += p(i).measureText(m) + gap
        }
    }

    companion object {
        /** 今のモード: 0 かな・1 英字・2 数字パッド (数字パッドの間も、もとのかな・英字は覚えている) */
        fun current(alpha: Boolean, numeric: Boolean) = if (numeric) 2 else if (alpha) 1 else 0

        /** 数字パッドに回さない設定なら 1 は書かない */
        fun marks(numeric: Boolean) = if (numeric) listOf("あ", "A", "1") else listOf("あ", "A")
    }
}
