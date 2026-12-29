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
    fun mixDates() {
        val list = mutableListOf("今日の", "京の", "きょうの", "キョウの")
        BunsetsuExtras.mixDates(list, listOf("2026年9月26日の", "京の", "9月26日の", "9/26の"), 2)
        assertEquals(listOf("今日の", "京の", "2026年9月26日の", "きょうの", "9月26日の", "キョウの", "9/26の"), list)
    }

    @Test
    fun candidateToCommit() {
        val cands = listOf("お疲れ様でした", "お疲れ様", "お疲れさま")
        assertEquals("お疲れ様", BunsetsuExtras.candidateToCommit(cands, false, 0, "お疲れ様でした"))   // 打っていない「でした」を付けない
        assertEquals("お疲れ様でした", BunsetsuExtras.candidateToCommit(cands, false, 0, ""))
        assertEquals("お疲れさま", BunsetsuExtras.candidateToCommit(cands, true, 2, "お疲れ様でした"))
        assertEquals("木", BunsetsuExtras.candidateToCommit(listOf("木", "き", "記"), false, 2, ""))   // 選ぶのをやめた後は 1 位
        assertEquals("お疲れ様でした", BunsetsuExtras.candidateToCommit(listOf("お疲れ様でした"), false, 0, "お疲れ様でした"))
        assertEquals(null, BunsetsuExtras.candidateToCommit(emptyList(), false, 0, ""))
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
