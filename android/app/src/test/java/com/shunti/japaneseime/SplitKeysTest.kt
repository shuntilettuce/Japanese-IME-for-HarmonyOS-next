package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SplitKeysTest {
    @Test
    fun wanted() {
        assertFalse(SplitKeys.wanted(0, 411, 411))    // スマホ
        assertFalse(SplitKeys.wanted(0, 915, 411))    // スマホの横向き: 自動では分けない
        assertTrue(SplitKeys.wanted(0, 690, 690))     // 開いた折りたたみスマホ
        assertFalse(SplitKeys.wanted(0, 380, 690))    // タブレットの画面を半分ずつ使っている
        assertTrue(SplitKeys.wanted(0, 1280, 800))
        assertTrue(SplitKeys.wanted(1, 915, 411))     // いつも: スマホでも横向きなら分ける
        assertFalse(SplitKeys.wanted(1, 411, 411))
        assertFalse(SplitKeys.wanted(2, 1280, 800))
    }

    @Test
    fun side() {
        assertEquals(0, SplitKeys.side(10f, 1000, 400f))
        assertEquals(-1, SplitKeys.side(500f, 1000, 400f))
        assertEquals(1, SplitKeys.side(600f, 1000, 400f))
    }
}
