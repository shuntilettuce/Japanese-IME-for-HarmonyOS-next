package com.shunti.japaneseime

/**
 * 声の入力の文節ツリー (2026-12-09)。Windows の声の窓 (voice_heard_core.h の Tree) と同じ形。
 * 位置は聞いた音素の位置。span = 区間ごとの候補 (よい順)、suf = その区間のエッジから最後までの最良のコスト、sufText = そのエッジの表記
 */
class VoiceTree(
    val n: Int,
    private val span: Map<Pair<Int, Int>, List<String>>,
    private val ops: Map<Pair<Int, Int>, List<Pair<Int, Int>>>,   // 候補ごとの聞き間違いの操作 (12/09 声の学習)
    private val suf: Map<Pair<Int, Int>, Double>,
    private val sufText: Map<Pair<Int, Int>, String>,
) {
    fun cands(s: Int, e: Int): List<String> = span[s to e] ?: emptyList()
    fun opsOf(s: Int, e: Int, text: String): Pair<Int, Int> {
        val i = cands(s, e).indexOf(text)
        return if (i < 0) -1 to -1 else ops[s to e]?.getOrNull(i) ?: (-1 to -1)
    }
    fun textOf(s: Int, e: Int): String = sufText[s to e] ?: ""

    /** 位置 p から最後までの最良の区切り。1 位の文の区切りは bestFrom(0) */
    fun bestFrom(start: Int): List<Pair<Int, Int>> {
        val out = ArrayList<Pair<Int, Int>>()
        var p = start
        while (p < n) {
            var be = -1
            var bc = Double.MAX_VALUE
            for ((k, c) in suf) if (k.first == p && (c < bc || (c == bc && k.second > be))) { bc = c; be = k.second }
            if (be < 0) break
            out.add(p to be)
            p = be
        }
        return out
    }

    /** 位置 s から始まる候補のある区間の終わり (小さい順) */
    fun endsFrom(s: Int): List<Int> = span.keys.filter { it.first == s }.map { it.second }.sorted()

    companion object {
        fun parse(a: Array<String>): VoiceTree? {
            if (a.isEmpty()) return null
            val n = a[0].toIntOrNull() ?: return null
            val span = HashMap<Pair<Int, Int>, List<String>>()
            val ops = HashMap<Pair<Int, Int>, List<Pair<Int, Int>>>()
            val suf = HashMap<Pair<Int, Int>, Double>()
            val st = HashMap<Pair<Int, Int>, String>()
            for (i in 1 until a.size) {
                val f = a[i].split('\t')
                if (f.size < 4) continue
                val k = (f[0].toIntOrNull() ?: continue) to (f[1].toIntOrNull() ?: continue)
                f[2].toDoubleOrNull()?.let { suf[k] = it }
                if (f[3].isNotEmpty()) st[k] = f[3]
                if (f.size > 4) {
                    val c = f.subList(4, f.size).map { it.split('\u0001') }
                    span[k] = c.map { it[0] }
                    ops[k] = c.map { (it.getOrNull(1)?.toIntOrNull() ?: -1) to (it.getOrNull(2)?.toIntOrNull() ?: -1) }
                }
            }
            return VoiceTree(n, span, ops, suf, st)
        }
    }
}
