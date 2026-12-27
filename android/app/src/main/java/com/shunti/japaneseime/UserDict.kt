package com.shunti.japaneseime

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/**
 * ユーザー辞書: 読み → 単語と品詞 (名詞・人名・地名・動詞 (五段・一段)・形容詞。HarmonyOS 版と同じ分け方)。
 *
 * AI 変換に合わせた使い方: 登録した語を辞書の語と同じく変換の網に入れ、モデルが文脈で採点する
 * (Engine.setUserWords)。読みが文の途中に出てきても候補になる (しゅんてぃはすごい → shuntiはすごい)。
 * 品詞は、辞書にある同じ品詞の代表語 (猫・山田・東京・書く・食べる・高い など) から品詞 ID とコストを写して決める。
 * 動詞と形容詞は、代表語の活用形 (書か・書き・書け・書い…) と同じ語尾の形も作って入れる (ググる → ググれば・ググった)。
 * 読みがちょうど一致したときは、候補の先頭にも出す (InputHandler)。端末の中のファイル (filesDir/userdict.json) にだけ保存する。
 */
class UserDict private constructor(private val file: File) {
    class Entry(
        val reading: String,
        val word: String,
        val pos: String = "noun",
        val group: String = "",
        val pack: String = "",
    )

    /** 網に入れる形: 読み・表記と、品詞を写す代表語の同じ形 */
    /** lid >= 0: 学習した語。辞書のその品詞の仲間の項目としてだけ置く (PC 版 UserDict::Form の lid。2026-11-09) */
    class Form(val reading: String, val surface: String, val tmplReading: String, val tmplSurface: String, val lid: Int = -1)

    private val entries = ArrayList<Entry>()

    /** 変わるたびに増える (キーボードが変換の網に入れ直すかを決めるのに使う) */
    @Volatile var version = 0
        private set

    init {
        if (file.exists()) runCatching {
            val a = JSONArray(file.readText())
            for (i in 0 until a.length()) {
                val o = a.getJSONObject(i)
                entries.add(
                    Entry(
                        o.getString("r"),
                        o.getString("w"),
                        o.optString("p", "noun"),
                        o.optString("g", ""),
                        o.optString("k", ""),
                    )
                )
            }
        }.onFailure { entries.clear(); keepBroken(file) }
    }

    @Synchronized
    fun list(): List<Entry> = entries.toList()

    /** 読み (ひらがな) にちょうど一致する登録語 (登録した順) */
    @Synchronized
    fun lookup(reading: String): List<String> = entries.filter { it.reading == reading }.map { it.word }

    /** 登録。読みはひらがなにそろえる。うまく登録できなければ理由 (できたら null) */
    @Synchronized
    fun add(reading: String, word: String, pos: String, group: String, pack: String = ""): String? {
        val r = toHiragana(reading.trim())
        val w = word.trim()
        if (r.isEmpty() || w.isEmpty()) return "読みと単語を入れてください"
        if (r.any { it !in 'ぁ'..'ゖ' && it != 'ー' }) return "読みはひらがなで入れてください"
        checkForm(r, w, pos, group)?.let { return it }
        if (entries.any { it.reading == r && it.word == w }) return "もう登録してあります"
        entries.add(Entry(r, w, pos, if (pos == "verb") group else "", pack))
        save()
        return null
    }

    /** 同じ (読み, 表記) がまだ無ければ、品詞を名詞として指定のパックへまとめて足す。足した数 */
    @Synchronized
    fun addMissing(items: List<Pair<String, String>>, pack: String): Int {
        var added = 0
        for ((reading, word) in items) {
            val r = toHiragana(reading.trim())
            val w = word.trim()
            if (r.isEmpty() || w.isEmpty()) continue
            if (r.any { it !in 'ぁ'..'ゖ' && it != 'ー' }) continue
            if (entries.any { it.reading == r && it.word == w }) continue
            entries.add(Entry(r, w, "noun", "", pack))
            added++
        }
        if (added > 0) save()
        return added
    }

    /**
     * まとめて登録 (issue #87)。形は userdict.json (JSON の配列) か、1 行 1 語の 読み・単語・品詞 (タブ区切り / CSV)。
     * MS-IME の一覧の出力・Google 日本語入力 (Mozc) の書き出し・PC 版の書き出しもこの形。品詞は MS-IME の名前でも内部の名前でもよい。
     * 保存は 1 回だけ。(登録できた数, 登録できなかった行の説明)
     */
    @Synchronized
    fun importText(text: String, pack: String = ""): Pair<Int, List<String>> {
        val body = text.removePrefix("\uFEFF").trim()
        val rows = ArrayList<Triple<String, String, String>>()   // 読み, 単語, 品詞 (名前のまま)
        val groups = ArrayList<String>()
        val bad = ArrayList<String>()
        if (body.startsWith("[")) {
            val a = runCatching { JSONArray(body) }.getOrNull() ?: return 0 to listOf("JSON として読めませんでした")
            for (i in 0 until a.length()) {
                val o = a.optJSONObject(i) ?: continue
                rows.add(Triple(o.optString("r"), o.optString("w"), o.optString("p", "noun")))
                groups.add(o.optString("g", ""))
            }
        } else {
            for (line in body.lines()) {
                val l = line.trimEnd('\r')
                if (l.isBlank() || l.startsWith("!") || l.startsWith("#")) continue   // MS-IME の一覧の頭の行・注釈
                val f = if ('\t' in l) l.split('\t') else splitCsv(l)
                if (f.size < 2) { bad.add("$l (読みと単語の 2 つがありません)"); continue }
                rows.add(Triple(f[0], f[1], f.getOrElse(2) { "" }))
                groups.add("")
            }
        }
        var added = 0
        for ((i, row) in rows.withIndex()) {
            val (pos, g0) = posFromLabel(row.third)
            val group = groups[i].ifEmpty { g0 }
            val r = toHiragana(row.first.trim())
            val w = row.second.trim()
            val err = when {
                r.isEmpty() || w.isEmpty() -> "読みか単語が空です"
                r.any { it !in 'ぁ'..'ゖ' && it != 'ー' } -> "読みはひらがなだけです"
                else -> checkForm(r, w, pos, group)
            }
            if (err != null) { bad.add("${row.first} → ${row.second} ($err)"); continue }
            if (entries.any { it.reading == r && it.word == w }) continue   // もうある語は数えずに飛ばす
            entries.add(Entry(r, w, pos, if (pos == "verb") group else "", pack))
            added++
        }
        if (added > 0) save()
        return added to bad
    }

    /** 書き出しの形 (PC 版の UserDict::Format と同じ 3 つ) */
    enum class Format { MSIME, CSV, MOZC }

    /** MS-IME の品詞名 (CSV も同じ名前。PC 版 ms_label と同じ) */
    private fun msLabel(e: Entry) = when (e.pos) {
        "person" -> "人名"
        "place" -> "地名その他"
        "verb" -> if (e.group == "ichidan") "動詞一段" else "動詞五段"
        "adjective" -> "形容詞"
        else -> "名詞"
    }

    /** Google 日本語入力 / Mozc の品詞名。五段の動詞は行まで (PC 版 mozc_label と同じ) */
    private fun mozcLabel(e: Entry): String {
        if (e.pos == "place") return "地名"
        if (e.pos != "verb") return msLabel(e)
        if (e.group == "ichidan") return "動詞一段"
        val row = mapOf('う' to "ワ", 'く' to "カ", 'ぐ' to "ガ", 'す' to "サ", 'つ' to "タ", 'ぬ' to "ナ", 'ぶ' to "バ", 'む' to "マ", 'る' to "ラ")
        return "動詞" + (row[e.reading.lastOrNull()] ?: "ラ") + "行五段"
    }

    /** 書き出すバイト列 (PC 版 export_bytes と同じ中身)。MS-IME は UTF-16 (BOM つき)、CSV は BOM つき UTF-8、Mozc は UTF-8 */
    @Synchronized
    fun exportBytes(f: Format, pack: String? = null): ByteArray {
        val want = entries.filter { pack == null || it.pack == pack }
        return when (f) {
            Format.MSIME -> {
                val o = StringBuilder("!Microsoft IME Dictionary Tool\r\n!shunti IME から書き出し\r\n")
                if (!pack.isNullOrEmpty()) o.append("!パック: ").append(pack).append("\r\n")
                for (e in want) o.append(e.reading).append('\t').append(e.word).append('\t').append(msLabel(e)).append("\r\n")
                byteArrayOf(0xFF.toByte(), 0xFE.toByte()) + o.toString().toByteArray(Charsets.UTF_16LE)
            }
            Format.CSV -> {
                fun q(t: String) = if (t.none { it == ',' || it == '"' || it == '\r' || it == '\n' }) t else "\"" + t.replace("\"", "\"\"") + "\""
                val o = StringBuilder("\uFEFF")
                for (e in want) o.append(q(e.reading)).append(',').append(q(e.word)).append(',').append(msLabel(e)).append("\r\n")
                o.toString().toByteArray(Charsets.UTF_8)
            }
            Format.MOZC -> {
                val o = StringBuilder()
                for (e in want) o.append(e.reading).append('\t').append(e.word).append('\t').append(mozcLabel(e)).append("\t\n")
                o.toString().toByteArray(Charsets.UTF_8)
            }
        }
    }

    // ---- パック (PC 版の UserDict と同じ操作。2026-12-26)

    /** パックの名前 (名前の順)。未収録 (空) は入れない */
    @Synchronized
    fun packs(): List<String> = entries.map { it.pack }.filter { it.isNotEmpty() }.distinct().sorted()

    /** pack が null なら全部、空文字なら未収録、それ以外はそのパックの語 */
    @Synchronized
    fun list(pack: String?): List<Entry> = if (pack == null) entries.toList() else entries.filter { it.pack == pack }

    /** パックの名前を変える (同じ名前のパックがあればまとまる) */
    @Synchronized
    fun renamePack(from: String, to: String) {
        val t = to.trim()
        if (from.isEmpty() || t.isEmpty() || from == t) return
        for (i in entries.indices) if (entries[i].pack == from) entries[i] = entries[i].copyWith(pack = t)
        save()
    }

    /** パックを消す。withWords なら中の語も消し、そうでなければ語は残して未収録に戻す。消した語の数 */
    @Synchronized
    fun removePack(name: String, withWords: Boolean): Int {
        if (name.isEmpty()) return 0
        var n = 0
        if (withWords) { val before = entries.size; entries.removeAll { it.pack == name }; n = before - entries.size }
        else for (i in entries.indices) if (entries[i].pack == name) entries[i] = entries[i].copyWith(pack = "")
        save()
        return n
    }

    /** 語を別のパックへ移す (空文字なら未収録へ) */
    @Synchronized
    fun moveToPack(e: Entry, pack: String) {
        for (i in entries.indices) if (entries[i].reading == e.reading && entries[i].word == e.word) entries[i] = entries[i].copyWith(pack = pack.trim())
        save()
    }

    private fun Entry.copyWith(pack: String) = Entry(reading, word, pos, group, pack)

    @Synchronized
    fun remove(e: Entry) {
        entries.removeAll { it.reading == e.reading && it.word == e.word }
        save()
    }

    /** 変換の網に入れる形の一覧 */
    @Synchronized
    fun engineForms(): List<Form> = entries.flatMap { forms(it) }

    private fun save() {
        version++
        val a = JSONArray()
        for (e in entries) {
            val o = JSONObject().put("r", e.reading).put("w", e.word).put("p", e.pos).put("g", e.group)
            if (e.pack.isNotEmpty()) o.put("k", e.pack)
            a.put(o)
        }
        writeAtomic(file, a.toString())
    }

    companion object {
        private var instance: UserDict? = null

        @Synchronized
        fun get(context: Context): UserDict = instance ?: UserDict(File(context.filesDir, "userdict.json")).also { instance = it }

        /** 試験用: ファイルを指定して開く (共有の instance は使わない) */
        internal fun openForTest(file: File) = UserDict(file)

        fun toHiragana(s: String) = buildString { for (c in s) append(if (c in 'ァ'..'ヶ') c - 0x60 else c) }

        /** 品詞の名前 (MS-IME の名前・内部の名前) → (内部の品詞, 動詞の種類)。この版に無い品詞 (顔文字・短縮よみなど) は名詞 */
        fun posFromLabel(label: String): Pair<String, String> {
            val l = label.trim()
            if (l in POS_LABELS.keys) return l to (if (l == "verb") "godan" else "")
            return when {
                "人名" in l || l == "姓" || l == "名" -> "person" to ""
                "地名" in l -> "place" to ""
                "感動詞" in l || "形容動詞" in l -> "noun" to ""   // 「動詞」を含むので動詞より先に (PC 版と同じ)
                "一段" in l -> "verb" to "ichidan"
                "動詞" in l -> "verb" to "godan"
                "形容詞" in l -> "adjective" to ""
                else -> "noun" to ""
            }
        }

        /** CSV の 1 行 (" で囲んだ欄と "" を扱う) */
        private fun splitCsv(line: String): List<String> {
            val out = ArrayList<String>()
            val cur = StringBuilder()
            var q = false
            var i = 0
            while (i < line.length) {
                val c = line[i]
                when {
                    q && c == '"' && i + 1 < line.length && line[i + 1] == '"' -> { cur.append('"'); i++ }
                    c == '"' -> q = !q
                    !q && c == ',' -> { out.add(cur.toString()); cur.setLength(0) }
                    else -> cur.append(c)
                }
                i++
            }
            out.add(cur.toString())
            return out
        }

        /** 品詞の表示名 */
        val POS_LABELS = linkedMapOf("noun" to "名詞", "person" to "人名", "place" to "地名", "verb" to "動詞", "adjective" to "形容詞")

        // 品詞を写す代表語 (どれも辞書にあることを確かめてある)
        private val NOUN_TMPL = mapOf("noun" to ("ねこ" to "猫"), "person" to ("やまだ" to "山田"), "place" to ("とうきょう" to "東京"))

        /** 五段: 終止形の最後のかな → 代表語と、活用の語尾 (未然・連用・終止・仮定・意志・音便) */
        private val GODAN = mapOf(
            'う' to Triple("かう", "買う", "わいうえおっ"), 'く' to Triple("かく", "書く", "かきくけこい"),
            'ぐ' to Triple("およぐ", "泳ぐ", "がぎぐげごい"), 'す' to Triple("はなす", "話す", "さしすせそ"),
            'つ' to Triple("まつ", "待つ", "たちつてとっ"), 'ぬ' to Triple("しぬ", "死ぬ", "なにぬねのん"),
            'ぶ' to Triple("あそぶ", "遊ぶ", "ばびぶべぼん"), 'む' to Triple("よむ", "読む", "まみむめもん"),
            'る' to Triple("はしる", "走る", "らりるれろっ"),
        )
        private val ICHIDAN = listOf("", "る", "れ", "ろ", "よ")        // 代表語 食べる
        private val ADJ = listOf("い", "く", "かっ", "けれ", "かろ", "き", "さ", "そう")   // 代表語 高い

        /** 動詞・形容詞は、読みと表記の終わりが活用の形に合っているか */
        private fun checkForm(r: String, w: String, pos: String, group: String): String? = when (pos) {
            "verb" -> when {
                group == "ichidan" && !(r.endsWith("る") && w.endsWith("る")) -> "一段の動詞は「る」で終わる形で入れてください (例: たべる / 食べる)"
                group != "ichidan" && (r.last() !in GODAN || w.last() != r.last()) -> "動詞は終止形で、読みと単語の最後を同じかなにしてください (例: ぐぐる / ググる)"
                else -> null
            }
            "adjective" -> if (r.endsWith("い") && w.endsWith("い")) null else "形容詞は「い」で終わる形で入れてください (例: えもい / エモい)"
            else -> null
        }

        private fun forms(e: Entry): List<Form> {
            val r = e.reading
            val w = e.word
            fun stemForms(tr: String, ts: String, cut: Int, sufs: List<String>) =
                sufs.map { Form(r.dropLast(cut) + it, w.dropLast(cut) + it, tr.dropLast(cut) + it, ts.dropLast(cut) + it) }
            return when (e.pos) {
                "verb" -> if (e.group == "ichidan") stemForms("たべる", "食べる", 1, ICHIDAN)
                else GODAN[r.last()]?.let { (tr, ts, sufs) -> stemForms(tr, ts, 1, sufs.map { it.toString() }) } ?: emptyList()
                "adjective" -> stemForms("たかい", "高い", 1, ADJ)
                else -> NOUN_TMPL[e.pos]?.let { (tr, ts) -> listOf(Form(r, w, tr, ts)) } ?: emptyList()
            }
        }
    }
}
