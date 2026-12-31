package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class InlineFillTest {
    @Test
    fun visible() {
        assertEquals(0 to 100, InlineFill.visible(10, 100, 0, 300))    // 全部見える
        assertEquals(40 to 100, InlineFill.visible(10, 100, 50, 300))  // 左が隠れた
        assertEquals(0 to 50, InlineFill.visible(250, 100, 0, 300))    // 右が隠れた
        assertEquals(20 to 320, InlineFill.visible(0, 400, 20, 300))   // 窓より広い
        assertNull(InlineFill.visible(300, 100, 0, 300))
        assertNull(InlineFill.visible(0, 100, 100, 300))
    }
}
