package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Test

class SentenceFlowTest {
    @Test
    fun backspaceRemovesWholeEmoji() {
        SentenceFlow.reset()
        repeat(2) {
            SentenceFlow.feed("お疲れ様😊")
            SentenceFlow.backspace("😊".length)   // 1 回の ⌫ で消える絵文字の長さは 2
            SentenceFlow.feed("。")
        }
        SentenceFlow.feed("お疲れ様")
        assertEquals(listOf("。"), SentenceFlow.predict())
        SentenceFlow.backspace(100)   // 覚えている分より多く消したら、前の節とのつながりも忘れる
        assertEquals(emptyList<String>(), SentenceFlow.predict())
    }
}
