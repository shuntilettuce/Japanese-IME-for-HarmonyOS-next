package com.shunti.japaneseime

import java.util.Calendar

object BunsetsuExtras {
    /**
     * 確定する候補。候補を選んでいる間は選んでいるもの、入力中は 1 位の変換。
     * 決まり文句の予測 (phrase) は先頭に出すが、打っていない言葉が付くので、押して選んだときだけ確定する (PC 版と同じ)
     */
    fun candidateToCommit(cands: List<String>, selecting: Boolean, index: Int, phrase: String): String? =
        if (selecting) cands.getOrNull(index) else cands.firstOrNull { it != phrase } ?: cands.firstOrNull()

    /**
     * 辞書の長い複合語 (自然言語処理・日本語入力システム) を、辞書の語の組み合わせで文節に分ける (PC 版 Composer::split_compounds と同じ決まり。
     * ユーザー 2026-12-25)。表記はそのまま (つないだ表記が元と同じ分け方だけ)。対象は表記が漢字・カタカナだけで読みが 4 字以上の語。
     * 欠片の表記はどれも 2 字以上、カタカナの続きの途中では切らない。その中で欠片が多いほどよい。分けられなければ null
     */
    fun splitCompound(reading: String, surface: String, hasWord: (String, String) -> Boolean): List<Pair<String, String>>? {
        fun kata(c: Char) = c in 'ァ'..'ヺ' || c == 'ー'
        fun kanji(c: Char) = c in '\u4E00'..'\u9FFF' || c in '\u3400'..'\u4DBF'
        val rn = reading.length
        val sn = surface.length
        if (rn < 4 || rn > 24 || sn < 2 || sn > 16 || !surface.all { kanji(it) || kata(it) }) return null
        val inf = Int.MAX_VALUE
        val best = Array(rn + 1) { IntArray(sn + 1) { inf } }   // 欠片の数の符号を反転した物 (小さいほどよい)
        val from = Array(rn + 1) { arrayOfNulls<IntArray>(sn + 1) }
        best[0][0] = 0
        for (i in 0 until rn) for (j in 0 until sn) {
            if (best[i][j] == inf) continue
            for (i2 in i + 1..minOf(rn, i + 8)) for (j2 in j + 2..minOf(sn, j + 6)) {
                if (i == 0 && i2 == rn && j2 == sn) continue   // 分けない形 (元の語) は数えない
                if (j2 < sn && kata(surface[j2 - 1]) && kata(surface[j2])) continue
                if (!hasWord(reading.substring(i, i2), surface.substring(j, j2))) continue
                val v = best[i][j] - 1
                if (v < best[i2][j2]) { best[i2][j2] = v; from[i2][j2] = intArrayOf(i, j) }
            }
        }
        if (best[rn][sn] == inf) return null
        val parts = ArrayList<Pair<String, String>>()
        var i = rn
        var j = sn
        while (i > 0) {
            val f = from[i][j]!!
            parts.add(reading.substring(f[0], i) to surface.substring(f[1], j))
            i = f[0]
            j = f[1]
        }
        parts.reverse()
        return parts
    }

    fun headTail(seg: String, tail: String): Pair<String, String> {
        if (tail.isEmpty() || !seg.endsWith(tail)) return seg to ""
        return seg.dropLast(tail.length) to tail
    }

    fun withSuffix(forms: List<String>, suffix: String): List<String> =
        if (suffix.isEmpty()) forms else forms.map { it + suffix }

    /**
     * 日付・時刻の形を at 番目から 1 つおきに混ぜる。続けて並べると形の多い日付がほかの表記を後ろへ押し出す (PC 版の日付の提案と同じ)
     */
    fun mixDates(list: MutableList<String>, dates: List<String>, at: Int) {
        var pos = at
        for (d in dates) {
            if (d in list) continue
            list.add(minOf(pos, list.size), d)
            pos += 2
        }
    }

    fun isDateOrNumber(head: String, tail: String, text: String, now: Calendar): Boolean {
        if (tail.isEmpty()) {
            return text in DateTimePredictor.predict(head, now) || text in NumberFormatter.predict(head)
        }
        if (!text.endsWith(tail)) return false
        val base = text.dropLast(tail.length)
        return base in DateTimePredictor.predict(head, now) || base in NumberFormatter.predict(head)
    }

    fun isSuggestionKindNonLearning(kind: Int, s: String, aiTop: String, seg: String): Boolean =
        kind != 8 && (kind == 9 || (s != aiTop && s != seg))

    fun readingWithinFirstFive(list: MutableList<String>, reading: String) {
        val at = list.indexOf(reading)
        if (at > 4) {
            list.removeAt(at)
            list.add(4, reading)
        }
    }

    fun withCurrentFirst(list: List<String>, current: String): List<String> {
        val out = ArrayList(list)
        val at = out.indexOf(current)
        if (at >= 0) out.removeAt(at)
        out.add(0, current)
        return out
    }
}
