package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class KeySymbolsTest {
    private fun row(keys: String, kana: Boolean) = keys.map { KeySymbols.of("char:$it", kana) }.joinToString("")

    @Test
    fun rows() {
        assertEquals("%\\|=[]<>{}", row("qwertyuiop", true))
        assertEquals("@#¥_&-+（）/", row("asdfghjkl-", true))
        assertEquals("*\"':;！？", row("zxcvbnm", true))
        assertEquals("@#¥_&-+()", row("asdfghjkl", false))
        assertEquals("*\"':;!?", row("zxcvbnm", false))
    }

    @Test
    fun others() {
        assertEquals("/", KeySymbols.of("punct:.", false))
        assertNull(KeySymbols.of("punct:。", true))
        assertNull(KeySymbols.of("digit:1", true))
        assertNull(KeySymbols.of("space", true))
        assertNull(KeySymbols.of("shift", false))
    }
}
