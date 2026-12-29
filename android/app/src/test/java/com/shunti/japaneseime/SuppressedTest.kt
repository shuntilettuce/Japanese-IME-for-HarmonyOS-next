package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

/** 削除した候補の保存を読み直す */
class SuppressedTest {
    @Test
    fun keepsRowsWithoutReading() {
        val m = Suppressed.parse("""{"":["ダメ"],"はし":["橋","","箸"],"から":[]}""")
        assertEquals(mapOf("" to listOf("ダメ"), "はし" to listOf("橋", "箸")), m)   // 読みを空けて足した表記も残る
    }
}
