package com.shunti.japaneseime

import android.content.Context
import java.io.File

/**
 * 声の入力の学習 (β、2026-12-09。設定「声の入力の学習」、既定はオフ)。PC の声の窓 (voice_app.cpp) と同じ決まり。
 * 学ぶのは、文節の候補から選び直した時だけ (打ち直した文は、言ったことと別の事かもしれないので学ばない)。
 * 1. 語: 「認識の 1 位が X の区間で Y を選んだ」を数え、2 回から X が 1 位の区間の候補に Y があれば Y を 1 位にする。
 *    4 音素以上で、両方に漢字・カタカナ・英数字がある時だけ (助詞・同音の語を文脈なしで覚えると壊れる)
 * 2. 聞き間違いの癖: 選んだ候補を作った聞き間違いの型を +1、選ばれなかった 1 位の型を -1。3 回から、1 回 100・最大 500 だけ
 *    その型で作る候補のコストを動かす。学びすぎないよう控えめに
 * 記録は filesDir/voice_learn.tsv (W TAB X TAB Y TAB 回数 / O TAB 種類 TAB 正解 TAB 聞いた TAB 回数)
 */
class VoiceLearn(ctx: Context) {
    private val file = File(ctx.filesDir, "voice_learn.tsv")
    private val words = HashMap<Pair<String, String>, Int>()
    private val ops = HashMap<String, Int>()
    var enabled = false
        private set

    /** 設定と記録を読み直して、聞き間違いの型のコストをエンジンに当てる (録音を始める前・部品を開いた後に呼ぶ) */
    fun reload(on: Boolean) {
        enabled = on
        words.clear()
        ops.clear()
        if (on) runCatching {
            file.forEachLine { l ->
                val f = l.split('\t')
                if (f.size == 4 && f[0] == "W") words[f[1] to f[2]] = f[3].toIntOrNull() ?: 0
                else if (f.size == 5 && f[0] == "O") ops["${f[1]}\t${f[2]}\t${f[3]}"] = f[4].toIntOrNull() ?: 0
            }
        }
        applyOpBias()
    }

    fun reset() {
        file.delete()
        reload(enabled)
    }

    private fun opBias(n: Int): Int {
        val a = kotlin.math.abs(n)
        if (a < OP_MIN) return 0
        val v = minOf(OP_MAX, OP_STEP * (a - OP_MIN + 1))
        return if (n > 0) -v else v
    }

    private fun applyOpBias() {
        val t = StringBuilder()
        if (enabled) for ((k, n) in ops) { val b = opBias(n); if (b != 0) t.append(k).append('\t').append(b).append('\n') }
        runCatching { VoiceEngine.nativeOpBias(t.toString()) }
    }

    /** 認識の 1 位が top の区間で、覚えた語があれば返す (無ければ null) */
    fun pick(top: String, cands: List<String>): String? {
        if (!enabled) return null
        var best = 0
        var out: String? = null
        for (c in cands) { val n = words[top to c] ?: 0; if (n >= WORD_MIN && n > best) { best = n; out = c } }
        return out
    }

    private fun wordOk(w: String) = w.any { it in '一'..'鿿' || it in '゠'..'ヿ' || it.isLetterOrDigit() && it.code < 0x3000 || it in '０'..'ｚ' }

    /**
     * 送る時に、選び直した文節から学ぶ。segs = (始め, 終わり, 1 位, 送る表記, 選び直したか, 覚えた語を当てたか)
     */
    fun learn(tree: VoiceTree, segs: List<Seg>) {
        if (!enabled) return
        var changed = false
        for (s in segs) {
            if (s.s < 0) continue
            if (s.learned && s.picked) {   // 覚えた語を当てた所を、別の候補に替えた: 当てた語を 1 回引く
                for (k in words.keys.toList()) if (k.first == s.top && k.second != s.text && (words[k] ?: 0) > 0) { words[k] = words[k]!! - 1; changed = true }
            }
            if (!s.picked || s.text == s.top) continue
            if (s.e - s.s >= 4 && wordOk(s.top) && wordOk(s.text)) { words[s.top to s.text] = (words[s.top to s.text] ?: 0) + 1; changed = true }
            val c = tree.opsOf(s.s, s.e, s.text)
            val t = tree.opsOf(s.s, s.e, s.top)
            for (o in listOf(c.first, c.second)) if (o >= 0) { val n = runCatching { VoiceEngine.nativeOpName(o) }.getOrDefault(""); if (n.isNotEmpty()) { ops[n] = (ops[n] ?: 0) + 1; changed = true } }
            for (o in listOf(t.first, t.second)) if (o >= 0) { val n = runCatching { VoiceEngine.nativeOpName(o) }.getOrDefault(""); if (n.isNotEmpty()) { ops[n] = (ops[n] ?: 0) - 1; changed = true } }
        }
        if (!changed) return
        applyOpBias()
        runCatching {
            file.writeText(buildString {
                for ((k, n) in words) if (n != 0) append("W\t${k.first}\t${k.second}\t$n\n")
                for ((k, n) in ops) if (n != 0) append("O\t$k\t$n\n")
            })
        }
    }

    data class Seg(val s: Int, val e: Int, val top: String, val text: String, val picked: Boolean, val learned: Boolean)

    companion object {
        const val WORD_MIN = 2
        const val OP_MIN = 3
        const val OP_STEP = 100
        const val OP_MAX = 500
    }
}
