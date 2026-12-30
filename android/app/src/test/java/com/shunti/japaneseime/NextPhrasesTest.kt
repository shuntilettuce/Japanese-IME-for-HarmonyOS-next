package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

class NextPhrasesTest {
    private fun load() = File("src/main/assets/next_phrases.tsv").useLines { NextPhrases.set(it) }

    @Test
    fun table() {
        load()
        assertEquals("から帰る", NextPhrases.after("今").first())
        assertEquals("ね", NextPhrases.after("今から帰る").first())
        assertEquals("ございます", NextPhrases.after("昨日は、ありがとう".substringAfter("、")).first())
        assertEquals("。", NextPhrases.after("明日は休みです").first())
        assertEquals("を送ります", NextPhrases.after("会議の資料").first())
    }

    @Test
    fun notInsideWords() {
        load()
        assertEquals("は", NextPhrases.after("只今").first())   // 「今」の続きは出さず、助詞だけ
        assertTrue("する？" !in NextPhrases.after("ぶどう"))
        assertEquals(emptyList<String>(), NextPhrases.after(""))
        assertEquals(emptyList<String>(), NextPhrases.after("きれいに"))
        assertEquals("は", NextPhrases.after("新しいパソコン").first())
    }

    @Test
    fun ownSentences() {
        SentenceFlow.reset()
        repeat(2) { SentenceFlow.feed("今から迎えに行くね"); SentenceFlow.feed("。") }
        SentenceFlow.feed("今日は寒い。")   // 1 回だけの文は出さない
        SentenceFlow.feed("今")
        assertEquals(listOf("から迎えに行くね"), SentenceFlow.continuations())
        SentenceFlow.feed("から")
        assertEquals(listOf("迎えに行くね"), SentenceFlow.continuations())
        SentenceFlow.reset()
        assertEquals(emptyList<String>(), SentenceFlow.continuations())
    }

    @Test
    fun offMeansNotKept() {   // 設定がオフの間は、打った文を続きとして覚えない
        SentenceFlow.reset()
        SentenceFlow.keepClauses = false
        repeat(2) { SentenceFlow.feed("駅前で待っているよ"); SentenceFlow.feed("。") }
        SentenceFlow.keepClauses = true
        SentenceFlow.feed("駅前で")
        assertEquals(emptyList<String>(), SentenceFlow.continuations())
        SentenceFlow.reset()
    }
}
