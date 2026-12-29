package com.shunti.japaneseime

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * 候補の削除 (2026-12-09)。HarmonyOS 版 SuppressedCandidates.ets と同じ。候補を長押しして消した (読み, 表記) の組を、
 * 読みごとに覚えて候補から外す。辞書や学習のどこから来た候補でも、出す直前に外すので同じように効く。
 * 読みそのもの (かな) は消せない (全部消えても確定できるように)。全部消えたら読みのかなを出す。
 * 設定の「削除した候補」から 1 つずつ・全部戻せる。その画面で自分で足すこともできる (2026-12-09)。
 * 読みを空けて足した表記は、読みに関係なくその表記を含む候補を出さない (読み "" の行に持つ)
 *
 * 保存は SharedPreferences "shunti" (設定の画面と IME は同じプロセスでも、開くたびに読み直す)
 */
object Suppressed {
    private const val PREFS = "shunti"
    private const val KEY = "suppressed_v1"
    private const val MAX_READINGS = 5000
    private const val MAX_PER_READING = 20

    private val map = LinkedHashMap<String, MutableList<String>>()   // 読み -> 消した表記 (消した順)

    /** 保存から読み直す (キーボードを開くたび・設定の画面を開くたび) */
    fun load(ctx: Context) {
        val p = ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE)
        map.clear()
        runCatching { map.putAll(parse(p.getString(KEY, "{}") ?: "{}")) }
    }

    internal fun addForTest(reading: String, surface: String) { map.getOrPut(reading) { ArrayList() }.add(surface) }

    /** 保存した形 → 読みごとの表記。読み "" (読みを空けて足した表記) の行も残す */
    internal fun parse(json: String): Map<String, MutableList<String>> {
        val out = LinkedHashMap<String, MutableList<String>>()
        val o = JSONObject(json)
        for (k in o.keys()) {
            val a = o.optJSONArray(k) ?: continue
            val l = ArrayList<String>()
            for (i in 0 until a.length()) a.optString(i).takeIf { it.isNotEmpty() }?.let { l.add(it) }
            if (l.isNotEmpty()) out[k] = l
        }
        return out
    }

    private fun save(ctx: Context) {
        val o = JSONObject()
        for ((k, v) in map) o.put(k, JSONArray(v))
        ctx.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
            .putString(KEY, o.toString()).apply()
    }

    /** reading の候補から surface を外す。断ったら false (空・読みのかなそのもの・読みごとの上限) */
    fun suppress(ctx: Context, reading: String, surface: String): Boolean {
        if (reading.isEmpty() || surface.isEmpty() || surface == reading) return false
        var list = map[reading]
        if (list == null) {
            if (map.size >= MAX_READINGS) map.keys.firstOrNull()?.let { map.remove(it) }   // いちばん前に消した読みを追い出す
            list = ArrayList()
            map[reading] = list
        }
        if (surface in list) return true
        if (list.size >= MAX_PER_READING) return false
        list.add(surface)
        save(ctx)
        return true
    }

    /** 消した候補と、読みを空けて足した表記を含む候補を外す。何も残らなければ読みのかなだけ */
    fun filter(reading: String, cands: List<String>): List<String> {
        val list = map[reading]
        val any = map[""]
        if ((list == null || list.isEmpty()) && (any == null || any.isEmpty())) return cands
        val kept = cands.filter { c -> (list == null || c !in list) && (any == null || any.none { it.isNotEmpty() && c.contains(it) }) }
        return if (kept.isNotEmpty()) kept else listOf(reading)
    }

    /** reading の候補として surface を出さないことになっているか */
    fun hidden(reading: String, surface: String): Boolean = filter(reading, listOf(surface)).firstOrNull() != surface

    /** 予測など読みの決まっていない並び: 読みを空けて足した表記を含むものだけ外す */
    fun filterAny(xs: List<String>): List<String> {
        val any = map[""] ?: return xs
        return xs.filter { c -> any.none { it.isNotEmpty() && c.contains(it) } }
    }

    /** 設定の画面で自分で足す。reading が空なら読みに関係なく隠す。足せなければ理由を返す */
    fun addManual(ctx: Context, reading: String, surface: String): String? {
        val r = reading.trim()
        val w = surface.trim()
        if (w.isEmpty()) return "表記を入れてください"
        if (r.isNotEmpty() && w == r) return "読みと同じ表記は消せません"
        val list = map.getOrPut(r) { ArrayList() }
        if (w in list) return "もう入っています"
        if (list.size >= (if (r.isEmpty()) 500 else MAX_PER_READING)) return "これ以上は足せません"
        list.add(w)
        save(ctx)
        return null
    }

    /** 設定の一覧: (読み, 表記)、新しく消した順 */
    fun rows(): List<Pair<String, String>> = map.entries.reversed().flatMap { e -> e.value.reversed().map { e.key to it } }

    fun restore(ctx: Context, reading: String, surface: String) {
        val l = map[reading] ?: return
        l.remove(surface)
        if (l.isEmpty()) map.remove(reading)
        save(ctx)
    }

    fun restoreAll(ctx: Context) { map.clear(); save(ctx) }
}
