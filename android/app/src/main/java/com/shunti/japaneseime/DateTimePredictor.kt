package com.shunti.japaneseime

import java.util.Calendar
import kotlin.math.roundToInt

/**
 * 日付・時刻の候補 (HarmonyOS 版 ime/DateTimePredictor.ets の移植。直すときは両方同じ中身にする)。
 * きょう → 今日の日付、いま → 今の時刻、あした → 明日の日付、ことし → 今年 (和暦つき)、らいしゅう → 来週の月曜〜日曜、
 * げつようび → 次の月曜の日付、20261018・10がつ18にち → 曜日つきの日付、2026ねん ⇔ れいわ8ねん。
 * 今の時刻は引数で受け取る (中で時計を読まない) ので、結果は引数だけで決まる。
 */
object DateTimePredictor {
    private val DOW = listOf("日", "月", "火", "水", "木", "金", "土")
    private val DOW_READINGS = listOf("にち", "げつ", "か", "すい", "もく", "きん", "ど")

    /** 数の読み (かな)。長い方から (貪欲に当てる)。種類は 1=数字、2=十・百・千、3=万・億・兆 */
    private class Piece(val k: String, val kind: Int, val v: Long)
    private val NUMBER_PIECES = listOf(
        Piece("きゅう", 1, 9), Piece("じゅう", 2, 10), Piece("ひゃく", 2, 100),
        Piece("びゃく", 2, 100), Piece("ぴゃく", 2, 100), Piece("ちょう", 3, 1000000000000),
        Piece("いち", 1, 1), Piece("さん", 1, 3), Piece("よん", 1, 4),
        Piece("ろく", 1, 6), Piece("なな", 1, 7), Piece("しち", 1, 7),
        Piece("はち", 1, 8), Piece("れい", 1, 0), Piece("ぜろ", 1, 0),
        Piece("いっ", 1, 1), Piece("ろっ", 1, 6), Piece("はっ", 1, 8),
        Piece("せん", 2, 1000), Piece("ぜん", 2, 1000), Piece("まん", 3, 10000),
        Piece("おく", 3, 100000000),
        Piece("に", 1, 2), Piece("し", 1, 4), Piece("ご", 1, 5),
        Piece("く", 1, 9),
    )
    private val SOKUON = listOf(
        Piece("じゅっ", 2, 10), Piece("じっ", 2, 10), Piece("ひゃっ", 2, 100), Piece("せっ", 2, 1000),
        Piece("いっ", 1, 1), Piece("ろっ", 1, 6), Piece("はっ", 1, 8),
    )

    private val DAY_OFFSETS = mapOf(
        "きょう" to 0, "ほんじつ" to 0,
        "あした" to 1, "あす" to 1, "みょうにち" to 1,
        "きのう" to -1, "さくじつ" to -1,
        "あさって" to 2, "みょうごにち" to 2, "しあさって" to 3,
        "おととい" to -2, "いっさくじつ" to -2, "さきおととい" to -3,
    )

    private val YEAR_OFFSETS = mapOf(
        "ことし" to 0, "こんねん" to 0,
        "らいねん" to 1, "みょうねん" to 1,
        "きょねん" to -1, "さくねん" to -1,
        "さらいねん" to 2,
    )

    private val MONTH_OFFSETS = mapOf("こんげつ" to 0, "らいげつ" to 1, "せんげつ" to -1)

    /** 曜日をつける読みの週。週は月曜はじまり */
    private val WEEKDAY_WEEKS = listOf("さらいしゅう" to 2, "らいしゅう" to 1, "こんしゅう" to 0, "せんしゅう" to -1)

    /** 週の範囲 (月曜〜日曜) */
    private val WEEK_RANGES = mapOf("らいしゅう" to 1, "こんしゅう" to 0, "せんしゅう" to -1)

    private val TIME_READINGS = setOf("いま", "げんざい", "ただいま")

    private val ERAS = listOf("れいわ" to 2018, "へいせい" to 1988, "しょうわ" to 1925)

    private val SPECIAL_DAYS = mapOf(
        "ついたち" to 1, "ふつか" to 2, "みっか" to 3, "よっか" to 4, "いつか" to 5, "むいか" to 6, "なのか" to 7,
        "ようか" to 8, "ここのか" to 9, "とおか" to 10, "じゅうよっか" to 14, "はつか" to 20, "にじゅうよっか" to 24, "みそか" to 30,
    )

    private val EIGHT_DIGITS = Regex("[0-9]{8}")

    /** 令和 (2019-05-01 から) の年。それより前は null */
    private fun wareki(year: Int, month: Int, day: Int): String? {
        if (year > 2019 || (year == 2019 && (month > 5 || (month == 5 && day >= 1)))) {
            val r = year - 2018
            return if (r == 1) "令和元年" else "令和${r}年"
        }
        return null
    }

    /** 年の和暦 (令和・平成・昭和)。year は 1926 以上 */
    private fun eraYear(year: Int): String {
        val (name, base) = if (year >= 2019) "令和" to 2018 else if (year >= 1989) "平成" to 1988 else "昭和" to 1925
        return if (year - base == 1) "${name}元年" else "$name${year - base}年"
    }

    /** 数の読み (2 字以上のかな)。読めなければ -1 */
    private fun parseKana(seg: String): Long {
        if (seg.length < 2) return -1
        val sokuon = SOKUON.firstOrNull { seg.endsWith(it.k) }
        val body = if (sokuon == null) seg else seg.dropLast(sokuon.k.length)
        val pieces = ArrayList<Piece>()
        var i = 0
        while (i < body.length) {
            val p = NUMBER_PIECES.firstOrNull { body.startsWith(it.k, i) } ?: return -1
            val prev = pieces.lastOrNull()?.k ?: ""
            if ((p.k == "ぜん" || p.k == "びゃく") && prev != "さん") return -1
            if (p.k == "ぴゃく" && prev != "ろっ" && prev != "はっ") return -1
            pieces.add(p)
            i += p.k.length
        }
        if (sokuon != null) pieces.add(sokuon)
        var total = 0L
        var group = 0L
        var lastSmall = 100000L
        var digit: Long? = null
        for (p in pieces) {
            when (p.kind) {
                1 -> {
                    if (digit != null) return -1
                    digit = p.v
                }
                2 -> {
                    if (p.v >= lastSmall) return -1
                    group += (digit ?: 1) * p.v
                    digit = null
                    lastSmall = p.v
                }
                else -> {
                    group += digit ?: 0
                    if (group == 0L) return -1
                    total += group * p.v
                    group = 0
                    digit = null
                    lastSmall = 100000
                }
            }
        }
        val value = total + group + (digit ?: 0)
        if (value == 0L && !(pieces.size == 1 && pieces[0].kind == 1)) return -1
        return value
    }

    /** 数の読み 1 語 (算用数字 or かな)。読めないか、年月日には大きすぎれば -1 */
    private fun parseNumber(seg: String): Int {
        val v = when {
            seg.isEmpty() -> -1L
            seg.all { it in '0'..'9' || it in '０'..'９' } ->
                seg.fold(0L) { x, c -> minOf(x * 10 + (if (c >= '０') c - '０' else c - '0'), 1000000L) }
            seg.length == 1 -> when (seg[0]) { 'に' -> 2L; 'し' -> 4L; 'ご' -> 5L; 'く' -> 9L; else -> -1L }
            else -> parseKana(seg)
        }
        return if (v < 1000000) v.toInt() else -1
    }

    /** 曜日の読み (にちようび…どようび / にちよう…どよう) -> 0=日..6=土。当たらなければ -1 */
    private fun weekdayOf(s: String): Int = DOW_READINGS.indexOfFirst { s == it + "ようび" || s == it + "よう" }

    /** month は 1 始まり。月・日のはみ出しは前後の月へ繰り越す */
    private fun date(year: Int, month: Int, day: Int): Calendar =
        Calendar.getInstance().apply { clear(); set(year, month - 1, day) }

    private fun Calendar.year() = get(Calendar.YEAR)
    private fun Calendar.month() = get(Calendar.MONTH) + 1
    private fun Calendar.day() = get(Calendar.DAY_OF_MONTH)
    private fun Calendar.weekday() = get(Calendar.DAY_OF_WEEK) - 1

    private fun dateForms(d: Calendar): List<String> {
        val y = d.year()
        val m = d.month()
        val day = d.day()
        val dow = DOW[d.weekday()]
        val out = mutableListOf(
            "${y}年${m}月${day}日", "${y}年${m}月${day}日($dow)", "${m}月${day}日", "${m}月${day}日($dow)", "${m}月${day}日(${dow}曜日)",
            "$m/$day", "$m/$day($dow)", "$y/$m/$day",
        )
        // 月・日を 2 桁にそろえた形 (2027/01/02)。どちらも 2 桁なら上と同じ
        if (m < 10 || day < 10) out.add("$y/" + "$m".padStart(2, '0') + "/" + "$day".padStart(2, '0'))
        out.add("$y-$m-$day")
        wareki(y, m, day)?.let {
            out.add("$it${m}月${day}日")
            out.add("$it${m}月${day}日($dow)")
        }
        out.add("$y" + "$m".padStart(2, '0') + "$day".padStart(2, '0'))
        return out
    }

    /** <数>がつ<数>にち の日付に曜日をつけた形 */
    private fun dateDowForms(year: Int, month: Int, day: Int): List<String> {
        val dow = DOW[date(year, month, day).weekday()]
        return listOf("${month}月${day}日($dow)", "${month}月${day}日(${dow}曜日)", "$month/$day($dow)", "${year}年${month}月${day}日($dow)")
    }

    private fun timeForms(d: Calendar): List<String> {
        val h = d.get(Calendar.HOUR_OF_DAY)
        val mm = d.get(Calendar.MINUTE)
        val mm2 = if (mm < 10) "0$mm" else "$mm"
        val ampm = if (h < 12) "午前" else "午後"
        val h12 = if (h % 12 == 0) 12 else h % 12
        return listOf("$h:$mm2", "${h}時${mm}分", "$ampm${h12}時${mm}分", "${d.month()}月${d.day()}日 $h:$mm2")
    }

    private fun weekRangeForms(monday: Calendar): List<String> {
        val sunday = date(monday.year(), monday.month(), monday.day() + 6)
        return listOf(
            "${monday.month()}月${monday.day()}日〜${sunday.month()}月${sunday.day()}日",
            "${monday.month()}/${monday.day()}〜${sunday.month()}/${sunday.day()}",
        )
    }

    private class MonthDay(val year: Int?, val month: Int, val day: Int)

    /** 和暦の年の読み (れいわ8・へいせいがん) -> 西暦。元号で始まらなければ null、数が読めなければ -1 */
    private fun eraToYear(s: String): Int? {
        val (era, base) = ERAS.firstOrNull { s.startsWith(it.first) } ?: return null
        val n = s.substring(era.length).let { if (it == "がん") 1 else parseNumber(it) }
        return if (n < 0) -1 else base + n
    }

    /** <数>がつ<数>にち [<数>ねん 付きも] */
    private fun parseMonthDay(reading: String): MonthDay? {
        val g = reading.indexOf("がつ")
        if (g < 0) return null
        val before = reading.substring(0, g)
        val after = reading.substring(g + 2)
        val n = before.indexOf("ねん")
        var year: Int? = null
        if (n >= 0) {
            val yr = before.substring(0, n)
            year = eraToYear(yr) ?: parseNumber(yr)
            if (year < 1) return null
        }
        val month = parseNumber(if (n >= 0) before.substring(n + 2) else before)
        if (month !in 1..12) return null
        val day = SPECIAL_DAYS[after] ?: if (after.endsWith("にち")) parseNumber(after.dropLast(2)) else -1
        if (day !in 1..31) return null
        return MonthDay(year, month, day)
    }

    /** reading の日付・時刻の候補 (now の時点で)。日付・時刻の読みでなければ空 */
    fun predict(reading: String, now: Calendar): List<String> {
        // 数字 8 桁の日付。ありえない日付は出さない
        val digits = reading.map { if (it in '０'..'９') '0' + (it - '０') else it }.joinToString("")
        if (EIGHT_DIGITS.matches(digits)) {
            val y = digits.substring(0, 4).toInt()
            val m = digits.substring(4, 6).toInt()
            val day = digits.substring(6, 8).toInt()
            val d = date(y, m, day)
            if (y in 1900..2100 && d.year() == y && d.month() == m && d.day() == day) return dateForms(d)
        }
        val y = now.year()
        val m = now.month()
        val day = now.day()
        DAY_OFFSETS[reading]?.let { return dateForms(date(y, m, day + it)) }
        YEAR_OFFSETS[reading]?.let { off ->
            return listOfNotNull("${y + off}年", wareki(y + off, 6, 15))   // 年の半ば: 元号が変わる年でもどちらか決まる
        }
        if (reading in TIME_READINGS) return timeForms(now)
        val today = now.weekday()
        if (reading == "ようび" || reading == "なんようび") return listOf("${DOW[today]}曜日", DOW[today], "(${DOW[today]})")
        val monday = day - (today + 6) % 7   // 今週の月曜
        WEEK_RANGES[reading]?.let { return weekRangeForms(date(y, m, monday + it * 7)) }
        MONTH_OFFSETS[reading]?.let { off ->
            val t = date(y, m + off, 1)
            return listOf("${t.year()}年${t.month()}月", "${t.month()}月")
        }
        // こんしゅうのげつようび・らいしゅうのきんようび … (の の有無どちらも)
        for ((week, off) in WEEKDAY_WEEKS) {
            if (!reading.startsWith(week)) continue
            val w = weekdayOf(reading.substring(week.length).removePrefix("の"))
            if (w >= 0) return dateForms(date(y, m, monday + (w + 6) % 7 + off * 7))
        }
        // 曜日だけ (げつようび …): 今日か次のその曜日
        val w = weekdayOf(reading)
        if (w >= 0) return dateForms(date(y, m, day + (w - today + 7) % 7))
        parseMonthDay(reading)?.let { md ->
            var year = md.year ?: y
            if (md.year == null) {   // 年が無ければ近い方の年 (2 か月より前に過ぎた日付は来年)
                val past = (date(y, m, day).timeInMillis - date(y, md.month, md.day).timeInMillis) / 86400000.0
                if (past.roundToInt() >= 60) year++
            }
            if (md.day > date(year, md.month, 1).getActualMaximum(Calendar.DAY_OF_MONTH)) return emptyList()
            return dateDowForms(year, md.month, md.day)
        }
        // <数>ねん (西暦 -> 和暦) / れいわ<数>ねん … (和暦 -> 西暦)
        if (reading.endsWith("ねん")) {
            val body = reading.dropLast(2)
            val fromEra = eraToYear(body)
            if (fromEra != null) return if (fromEra > ERAS.first { body.startsWith(it.first) }.second) listOf("${fromEra}年") else emptyList()
            val n = parseNumber(body)
            if (n in 1926..2100) return listOf(eraYear(n))
        }
        return emptyList()
    }
}
