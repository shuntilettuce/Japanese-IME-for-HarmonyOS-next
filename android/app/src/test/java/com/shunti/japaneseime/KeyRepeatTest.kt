package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class KeyRepeatTest {
    /** ms の間押し続けたときに動く字数 */
    private fun count(ms: Long, most: Int): Int {
        var n = 1
        var t = KeyRepeat.FIRST
        while (t <= ms) { val s = KeyRepeat.step(t, most); n += s.times; t += s.wait }
        return n
    }

    /** 軽く押しただけでは 1 字。長く押すほど、1 秒あたりの字数が増える */
    @Test
    fun getsFaster() {
        assertEquals(1, count(390, 2))
        for (most in 1..2) {
            val perSecond = (1..6).map { count(it * 1000L, most) - count((it - 1) * 1000L, most) }
            for (i in 1 until perSecond.size) assertTrue("$most: $perSecond", perSecond[i] >= perSecond[i - 1] - 1)   // 数える区切りのずれで 1 字は揺れる
        }
        assertTrue(count(3000, 2) in 55..75)    // 前は 26 字
        assertTrue(count(5000, 2) > 120)        // 前は 46 字
    }

    /** カーソルは 1 回に 1 字ずつ */
    @Test
    fun cursorMovesOneByOne() {
        for (t in 0L..6000L step 100) assertEquals(1, KeyRepeat.step(t, 1).times)
        assertTrue(count(5000, 1) < count(5000, 2))
    }
}
