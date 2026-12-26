package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File

/** ユーザー辞書の取り込み・書き出し (issue #87) */
class UserDictImportTest {
    private fun fresh(): UserDict {
        val f = File.createTempFile("userdict", ".json")
        f.delete()
        f.deleteOnExit()
        return UserDict.openForTest(f)
    }

    @Test
    fun importsTsvWithMsImeLabels() {
        val d = fresh()
        val (n, bad) = d.importText("!Microsoft IME Dictionary Tool\nかお\t(^_^)\t顔文字\nやまだ\t山田太郎\t人名\nぐぐる\tググる\t動詞\nたべる\t食べる\t一段動詞\n")
        assertEquals(4, n)
        assertTrue(bad.isEmpty())
        val byWord = d.list().associateBy { it.word }
        assertEquals("noun", byWord["(^_^)"]!!.pos)   // 顔文字はこの版では名詞
        assertEquals("person", byWord["山田太郎"]!!.pos)
        assertEquals("godan", byWord["ググる"]!!.group)
        assertEquals("ichidan", byWord["食べる"]!!.group)
    }

    @Test
    fun importsJsonAndCsvAndSkipsDuplicates() {
        val d = fresh()
        assertEquals(1, d.importText("[{\"r\":\"えもい\",\"w\":\"エモい\",\"p\":\"adjective\"}]").first)
        val (n, _) = d.importText("えもい,エモい\nかお,\"(\"\"o\"\")\"\n")
        assertEquals(1, n)   // えもい はもうある
        assertTrue(d.list().any { it.word == "(\"o\")" })
    }

    @Test
    fun reportsBadRows() {
        val d = fresh()
        val (n, bad) = d.importText("ww\t笑\nはしる\t走った\t動詞\nひとつだけ\n")
        assertEquals(0, n)
        assertEquals(3, bad.size)
    }

    @Test
    fun exportRoundTrips() {
        val a = fresh()
        a.importText("かお\t(^_^)\t名詞\nたべる\t食べる\t一段動詞\nやまだ\t山田\t人名\n")
        a.importText("かく\t書く\t五段動詞\n")
        for (f in UserDict.Format.values()) {
            val bytes = a.exportBytes(f)
            val text = if (f == UserDict.Format.MSIME) String(bytes, 2, bytes.size - 2, Charsets.UTF_16LE) else String(bytes, Charsets.UTF_8)
            val b = fresh()
            assertEquals(4, b.importText(text).first)
            assertEquals(a.list().map { Triple(it.reading, it.word, it.pos + it.group) }, b.list().map { Triple(it.reading, it.word, it.pos + it.group) })
        }
    }
}
