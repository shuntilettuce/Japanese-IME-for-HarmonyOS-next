package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Calendar

class BunsetsuExtrasTest {
    private fun now(): Calendar = Calendar.getInstance().apply {
        clear()
        set(2026, Calendar.DECEMBER, 25, 12, 0)
    }

    @Test
    fun headTail() {
        assertEquals("きょう" to "の", BunsetsuExtras.headTail("きょうの", "の"))
        assertEquals("きょうの" to "", BunsetsuExtras.headTail("きょうの", ""))
        assertEquals("きょうの" to "", BunsetsuExtras.headTail("きょうの", "ん"))
        assertEquals("" to "の", BunsetsuExtras.headTail("の", "の"))
    }

    @Test
    fun withSuffix() {
        assertEquals(listOf("12月25日の", "2026/12/25の"), BunsetsuExtras.withSuffix(listOf("12月25日", "2026/12/25"), "の"))
        assertEquals(listOf("12月25日"), BunsetsuExtras.withSuffix(listOf("12月25日"), ""))
    }

    @Test
    fun dateAndNumberWithTail() {
        val n = now()
        val dates = DateTimePredictor.predict("きょう", n)
        assertTrue(dates.isNotEmpty())
        assertTrue(BunsetsuExtras.isDateOrNumber("きょう", "の", dates[0] + "の", n))
        assertFalse(BunsetsuExtras.isDateOrNumber("きょう", "の", dates[0], n))
        assertFalse(BunsetsuExtras.isDateOrNumber("きょう", "の", "今日の", n))
        val numbers = NumberFormatter.predict("2000")
        assertTrue(numbers.isNotEmpty())
        assertTrue(BunsetsuExtras.isDateOrNumber("2000", "えん", numbers[0] + "えん", n))
        assertFalse(BunsetsuExtras.isDateOrNumber("2000", "えん", numbers[0], n))
    }

    @Test
    fun suggestionNonLearning() {
        assertTrue(BunsetsuExtras.isSuggestionKindNonLearning(2, "2026年12月25日", "今日", "きょう"))
        assertTrue(BunsetsuExtras.isSuggestionKindNonLearning(9, "😺", "猫", "ねこ"))
        assertFalse(BunsetsuExtras.isSuggestionKindNonLearning(2, "今日", "今日", "きょう"))
        assertFalse(BunsetsuExtras.isSuggestionKindNonLearning(8, "今日", "今日", "きょう"))
        assertFalse(BunsetsuExtras.isSuggestionKindNonLearning(2, "きょう", "今日", "きょう"))
    }

    @Test
    fun placement() {
        val list = ArrayList(listOf("a", "b", "c", "d", "e", "f", "g"))
        BunsetsuExtras.readingWithinFirstFive(list, "f")
        assertEquals(listOf("a", "b", "c", "d", "f", "e", "g"), list)
        assertEquals(listOf("x", "a", "b", "c", "d", "f", "e", "g"), BunsetsuExtras.withCurrentFirst(list, "x"))
        assertEquals(listOf("d", "a", "b", "c", "f", "e", "g"), BunsetsuExtras.withCurrentFirst(list, "d"))
    }
}
