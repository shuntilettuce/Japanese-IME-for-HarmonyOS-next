package com.shunti.japaneseime

import android.content.res.AssetManager

/**
 * 確定した後に出す続き: 「今」を確定したら「から帰る」。
 * 自分が前に打った文の続きは SentenceFlow.continuations が出す。ここは、まだ覚えていないうちに出す分で、
 * assets/next_phrases.tsv (自作の表: 前の語 TAB 続き TAB 続き…。~ は語の終わりの形) と、名詞の後の助詞
 */
object NextPhrases {
    private var table: Map<String, List<String>> = emptyMap()
    private var longest = 0
    private val PARTICLES = listOf("は", "の", "が", "を", "に", "で", "と", "も")

    @Synchronized
    fun load(am: AssetManager) {
        if (table.isEmpty()) runCatching { am.open("next_phrases.tsv").bufferedReader().useLines { set(it) } }
    }

    internal fun set(lines: Sequence<String>) {
        val m = HashMap<String, List<String>>()
        for (l in lines) {
            if (l.isBlank() || l.startsWith("#")) continue
            val f = l.split('\t').map { it.trim() }.filter { it.isNotEmpty() }
            if (f.size > 1) m[f[0]] = f.drop(1)
        }
        table = m
        longest = m.keys.maxOfOrNull { it.length } ?: 0
    }

    private fun kanji(c: Char) = c in '\u4E00'..'\u9FFF' || c in '\u3400'..'\u4DBF' || c == '々'
    private fun kata(c: Char) = c in 'ァ'..'ヺ' || c == 'ー'
    private fun latin(c: Char) = c in 'a'..'z' || c in 'A'..'Z' || c in 'ａ'..'ｚ' || c in 'Ａ'..'Ｚ'

    private fun hira(c: Char) = c in 'ぁ'..'ゖ'

    /** 語の途中から当てない: 「只今」の「今」・「ぶどう」の「どう」。ひらがなだけの語は、前がひらがななら別の語の一部かもしれない */
    private fun startsWord(s: String, i: Int) = i == 0 || !(
        (kanji(s[i]) && kanji(s[i - 1])) || (kata(s[i]) && kata(s[i - 1])) || (latin(s[i]) && latin(s[i - 1])) ||
            (hira(s[i - 1]) && (i until s.length).all { hira(s[it]) || kata(s[it]) }))

    /** text = いまの節の、カーソルの前まで。いちばん長く合う語の続き */
    fun after(text: String): List<String> {
        val s = text.trimEnd()
        if (s.isEmpty()) return emptyList()
        for (n in minOf(longest, s.length) downTo 1) {
            val i = s.length - n
            val k = s.substring(i)
            table["~$k"]?.let { return it }   // ~ の付いた行: です・ました のように、前の語に続く形
            if (startsWord(s, i)) table[k]?.let { return it }
        }
        val c = s.last()
        return if (kanji(c) || kata(c) || latin(c)) PARTICLES else emptyList()
    }
}
