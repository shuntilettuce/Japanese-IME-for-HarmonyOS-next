package com.shunti.japaneseime

import java.util.Calendar

object BunsetsuExtras {
    fun headTail(seg: String, tail: String): Pair<String, String> {
        if (tail.isEmpty() || !seg.endsWith(tail)) return seg to ""
        return seg.dropLast(tail.length) to tail
    }

    fun withSuffix(forms: List<String>, suffix: String): List<String> =
        if (suffix.isEmpty()) forms else forms.map { it + suffix }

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
