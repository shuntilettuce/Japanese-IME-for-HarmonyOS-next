package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

class ModeKeyTest {
    private fun now(alpha: Boolean, numeric: Boolean) = ModeKey.marks(true)[ModeKey.current(alpha, numeric)]

    @Test
    fun current() {
        assertEquals("あ", now(alpha = false, numeric = false))
        assertEquals("A", now(alpha = true, numeric = false))
        assertEquals("1", now(alpha = true, numeric = true))    // 英字から数字パッドに回した
        assertEquals("1", now(alpha = false, numeric = true))
        assertEquals(listOf("あ", "A"), ModeKey.marks(false))
    }
}
