package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** 複合語を辞書の語ごとの文節に分ける (PC 版 split_compounds と同じ決まり) */
class CompoundSplitTest {
    private val dict = setOf(
        "しぜん" to "自然", "げんご" to "言語", "しょり" to "処理", "しぜんげんご" to "自然言語",
        "にほんご" to "日本語", "にほん" to "日本", "ご" to "語", "にゅうりょく" to "入力", "しすてむ" to "システム", "しす" to "シス",
        "しん" to "新", "かんせん" to "幹線",
    )
    private fun split(r: String, s: String) = BunsetsuExtras.splitCompound(r, s) { a, b -> (a to b) in dict }

    @Test fun mostPieces() = assertEquals(listOf("しぜん" to "自然", "げんご" to "言語", "しょり" to "処理"), split("しぜんげんごしょり", "自然言語処理"))
    @Test fun noSingleCharAndNoKatakanaCut() =
        assertEquals(listOf("にほんご" to "日本語", "にゅうりょく" to "入力", "しすてむ" to "システム"), split("にほんごにゅうりょくしすてむ", "日本語入力システム"))
    @Test fun keepsWhenOnlySingleCharSplit() = assertNull(split("しんかんせん", "新幹線"))
    @Test fun skipsKanaAndShort() { assertNull(split("いいてんき", "いい天気")); assertNull(split("しぜん", "自然")) }
}
