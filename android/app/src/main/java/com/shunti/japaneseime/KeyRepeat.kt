package com.shunti.japaneseime

import android.os.Handler
import android.os.SystemClock

/**
 * ⌫ と ◀ ▶ を押し続けたときの繰り返し。長く押すほど、段階的に速くする。
 * 前は 0.5 秒待ってから 0.1 秒ごとに 1 字ずつで、処理にかかった時間も足していた
 */
class KeyRepeat(private val timers: Handler) {
    /** 1 回の繰り返し: 次までの間 (ミリ秒) と、続けて何字分動かすか */
    class Step(val wait: Long, val times: Int)

    private var running: Runnable? = null

    /** most = 1 回に動かす字数の上限 (カーソルは行きすぎないように 1) */
    fun start(most: Int, action: () -> Unit) {
        stop()
        action()
        val t0 = SystemClock.uptimeMillis()
        var due = t0 + FIRST
        val r = object : Runnable {
            override fun run() {
                val s = step(SystemClock.uptimeMillis() - t0, most)
                for (i in 0 until s.times) if (running === this) action()
                if (running !== this) return   // 消し終えた・指を離した
                // 予定の時刻から数える (処理の時間を足さない)。遅れたぶんを取り返そうと詰め込みもしない
                due = maxOf(due + s.wait, SystemClock.uptimeMillis() + REST)
                timers.postAtTime(this, due)
            }
        }
        running = r
        timers.postAtTime(r, due)
    }

    fun stop() {
        running?.let { timers.removeCallbacks(it) }
        running = null
    }

    companion object {
        const val FIRST = 400L          // 押してから繰り返しが始まるまで
        private const val REST = 8L     // 画面を描く間を必ず空ける

        /** held = 押してからの時間 (ミリ秒)。most = 1 回に動かす字数の上限 */
        fun step(held: Long, most: Int) = when {
            held < 1200 -> Step(50, 1)
            held < 2500 -> Step(40, 1)
            held < 4000 || most < 2 -> Step(30, 1)
            else -> Step(36, 2)
        }
    }
}
