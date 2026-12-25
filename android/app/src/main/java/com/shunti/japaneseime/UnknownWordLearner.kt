package com.shunti.japaneseime

import org.json.JSONObject
import kotlin.math.abs

object UnknownWordLearner {
    const val UNKNOWN_PACK = "未知語"
    const val LEARN_THRESHOLD = 2
    const val MAX_SURFACE_LEN = 12
    const val MIN_SURFACE_LEN = 1
    const val MIN_READING_LEN = 2
    const val MAX_READING_LEN = 16
    const val MAX_RUN_FRAGMENTS = 8
    const val MAX_KEYS = 2000
    const val MAX_SURFACES_PER_KEY = 4

    enum class Confidence { None, Low, Mid, High }

    class PendingProposal(val reading: String, val surface: String, val level: Confidence)

    private class SurfaceState(var count: Int, var inferred: Boolean, var level: Confidence)

    private class InferredCandidate(
        val ok: Boolean,
        val reading: String,
        val level: Confidence,
        val score: Double,
        val seconds: Double,
    )

    var onKnownAssembly: ((String, String) -> Unit)? = null
    var onLearn: ((String, String, Boolean) -> Unit)? = null
    var onInferred: ((String, String) -> Unit)? = null
    /** 学習した語をユーザー辞書の「未知語」パックへ登録する通知 */
    var onRegister: ((List<Pair<String, String>>) -> Unit)? = null
    var hasWord: ((String, String) -> Boolean)? = null
    var learn: Boolean = true
    var infer: Boolean = true
    var now: () -> Long = { System.currentTimeMillis() }

    private var pending: PendingProposal? = null

    private val counts = LinkedHashMap<String, LinkedHashMap<String, SurfaceState>>()
    private val runReadings = ArrayList<String>()
    private val runSurfaces = ArrayList<String>()
    private var runTruncated = false
    private var abandonedReading = ""
    private var abandonedAt = 0L
    private var abandonedCommit = 0L
    private var deletedTail = ""
    private var deletedAt = 0L
    private var commitSeq = 0L
    private var runStarted = 0L
    private var runCommit = 0L
    private var runStartedOk = false

    private fun parseLevel(s: String): Confidence {
        if (s == "high") return Confidence.High
        if (s == "mid") return Confidence.Mid
        if (s == "low") return Confidence.Low
        return Confidence.None
    }

    private fun levelName(c: Confidence): String = when (c) {
        Confidence.High -> "high"
        Confidence.Mid -> "mid"
        Confidence.Low -> "low"
        Confidence.None -> ""
    }

    private fun isContentOnly(s: String): Boolean {
        if (s.isEmpty()) return false
        for (c in s) {
            val x = c.code
            val kanji = x in 0x4E00..0x9FFF
            val katakana = x in 0x30A1..0x30FC
            val iteration = x == 0x3005
            if (!kanji && !katakana && !iteration) return false
        }
        return true
    }

    private fun isAllHiragana(s: String): Boolean {
        if (s.isEmpty()) return false
        for (c in s) {
            val x = c.code
            val hira = x in 0x3041..0x309F
            val choon = x == 0x30FC
            if (!hira && !choon) return false
        }
        return true
    }

    private fun isAllKatakana(s: String): Boolean {
        if (s.isEmpty()) return false
        for (c in s) {
            val x = c.code
            val kata = x in 0x30A1..0x30F6
            val choon = x == 0x30FC
            if (!kata && !choon) return false
        }
        return true
    }

    private fun toHiragana(s: String): String = buildString {
        for (c in s) {
            val x = c.code
            append(if (x in 0x30A1..0x30F6) (x - 0x60).toChar() else c)
        }
    }

    private fun pieceHasReading(surface: String, segment: String, hasWordFn: ((String, String) -> Boolean)?): Boolean {
        if (surface.isEmpty() || segment.isEmpty()) return false
        if (hasWordFn != null && hasWordFn(segment, surface)) return true
        return isAllKatakana(surface) && segment == toHiragana(surface)
    }

    private fun bestMatchedKana(target: String, surfaces: List<String>, hasWordFn: ((String, String) -> Boolean)?): Int {
        val l = target.length
        val k = surfaces.size
        if (l <= 0 || k <= 0) return -1
        val neg = -1000000
        val dp = Array(k + 1) { IntArray(l + 1) { neg } }
        dp[0][0] = 0
        for (i in 0..k) {
            for (p in 0..l) {
                val cur = dp[i][p]
                if (cur == neg) continue
                if (p < l && dp[i][p + 1] < cur) dp[i][p + 1] = cur
                if (i >= k) continue
                val surface = surfaces[i]
                for (q in p + 1..l) {
                    val seg = target.substring(p, q)
                    if (pieceHasReading(surface, seg, hasWordFn) && dp[i + 1][q] < cur + seg.length) {
                        dp[i + 1][q] = cur + seg.length
                    }
                    if (seg.length < 2) continue
                    for (j in 0 until seg.length) {
                        val shorter = seg.substring(0, j) + seg.substring(j + 1)
                        if (shorter.isEmpty() || !pieceHasReading(surface, shorter, hasWordFn)) continue
                        if (dp[i + 1][q] < cur + shorter.length) dp[i + 1][q] = cur + shorter.length
                    }
                }
            }
        }
        return dp[k][l]
    }

    private fun clearRun() {
        runReadings.clear()
        runSurfaces.clear()
        runTruncated = false
        runStartedOk = false
    }

    private fun bump(reading: String, surface: String, amount: Int, inferred: Boolean = false, level: Confidence = Confidence.None) {
        var entry = counts[reading]
        if (entry == null) {
            if (counts.size >= MAX_KEYS) evictWeakestKey()
            entry = LinkedHashMap()
            counts[reading] = entry
        }
        val existing = entry[surface]
        if (existing != null) {
            existing.count += amount
            if (inferred) existing.inferred = true
            if (level != Confidence.None) existing.level = level
            return
        }
        if (entry.size >= MAX_SURFACES_PER_KEY) return
        entry[surface] = SurfaceState(amount, inferred, level)
    }

    private fun offerQuasi(reading: String, surface: String, level: Confidence) {
        var entry = counts[reading]
        if (entry == null) {
            if (counts.size >= MAX_KEYS) evictWeakestKey()
            entry = LinkedHashMap()
            counts[reading] = entry
        }
        val existing = entry[surface]
        if (existing != null) {
            if (existing.inferred || existing.count >= LEARN_THRESHOLD) return
            if (existing.count <= 0) existing.count = 1
            if (existing.level != level) existing.level = level
            return
        }
        if (entry.size >= MAX_SURFACES_PER_KEY) return
        entry[surface] = SurfaceState(1, false, level)
    }

    private fun evictWeakestKey() {
        val keys = counts.keys.toList()
        if (keys.isEmpty()) return
        var weakest = keys[0]
        var weakestScore = Int.MAX_VALUE
        for (k in keys) {
            val entry = counts[k] ?: continue
            var best = 0
            for (s in entry.values) if (s.count > best) best = s.count
            if (best < weakestScore) {
                weakestScore = best
                weakest = k
            }
        }
        counts.remove(weakest)
    }

    private fun flush(isKnown: (String, String) -> Boolean) {
        if (!learn) {
            clearRun()
            return
        }
        val surfaces = runSurfaces
        val readings = runReadings
        val assembled = surfaces.size >= 2 || runTruncated
        if (!assembled || surfaces.isEmpty()) {
            clearRun()
            return
        }
        val surface = surfaces.joinToString("")
        val reading = readings.joinToString("")
        val runSurfaceList = surfaces.toList()
        val runOk = runStartedOk
        val runCommit = this.runCommit
        val runStarted = this.runStarted
        clearRun()

        if (surface.length < MIN_SURFACE_LEN || surface.length > MAX_SURFACE_LEN) return
        if (reading.length < MIN_READING_LEN || reading.length > MAX_READING_LEN) return
        if (!isAllHiragana(reading)) return
        if (!isContentOnly(surface)) return
        if (isKnown(reading, surface)) {
            onKnownAssembly?.invoke(reading, surface)
            abandonedReading = ""
            deletedTail = ""
            deletedAt = 0L
            return
        }
        val exact = abandonedReading.isNotEmpty() && reading == abandonedReading
        val nowMs = now()
        fun ageOf(t: Long): Double = if (nowMs > t) (nowMs - t) / 1000.0 else 0.0
        val hasWordFn = hasWord
        var best = InferredCandidate(false, "", Confidence.Low, 0.0, 0.0)
        fun consider(c: InferredCandidate) {
            if (!c.ok) return
            if (!best.ok || c.score > best.score + 1e-9 ||
                (abs(c.score - best.score) <= 1e-9 && c.seconds < best.seconds)) {
                best = c
            }
        }
        fun addCandidate(cand: String, high: Boolean, allowLow: Boolean, seconds: Double) {
            val total = cand.length
            if (high || cand == reading) {
                consider(InferredCandidate(true, cand, Confidence.High, 1.0, seconds))
                return
            }
            var matched = bestMatchedKana(cand, runSurfaceList, hasWordFn)
            if (matched < 0) matched = 0
            val score = if (total > 0) matched.toDouble() / total else 0.0
            if (matched >= total - 1) {
                consider(InferredCandidate(true, cand, Confidence.Mid, score, seconds))
            } else if (allowLow) {
                consider(InferredCandidate(true, cand, Confidence.Low, score, seconds))
            }
        }
        if (infer) {
            if (exact) {
                addCandidate(abandonedReading, true, false, ageOf(abandonedAt))
            } else if (runOk && abandonedReading.isNotEmpty()) {
                val n = abandonedReading.length
                if (runCommit == abandonedCommit && runStarted >= abandonedAt &&
                    runStarted - abandonedAt <= 60_000L && n >= surface.length && n <= surface.length * 4) {
                    addCandidate(abandonedReading, false, true, ageOf(abandonedAt))
                }
            }
            if (deletedTail.isNotEmpty()) {
                val age = ageOf(deletedAt)
                if (deletedTail.length >= reading.length && deletedTail.startsWith(reading)) {
                    addCandidate(reading, true, false, age)
                }
                val maxLen = minOf(deletedTail.length, MAX_READING_LEN)
                for (e in 2..maxLen) {
                    val cand = deletedTail.substring(0, e)
                    val matched = bestMatchedKana(cand, runSurfaceList, hasWordFn)
                    if (matched < 0 || matched < e - 1) continue
                    consider(InferredCandidate(true, cand, if (cand == reading) Confidence.High else Confidence.Mid, matched.toDouble() / e, age))
                }
            }
        }
        val confirmed = exact
        abandonedReading = ""
        deletedTail = ""
        deletedAt = 0L
        bump(reading, surface, 1)
        if (count(reading, surface) == LEARN_THRESHOLD) registerWord(reading, surface)
        if (infer && best.ok) {
            if (best.level == Confidence.Low) {
                offerQuasi(best.reading, surface, Confidence.Low)
            } else {
                pending = PendingProposal(best.reading, surface, best.level)
                onInferred?.invoke(best.reading, surface)
            }
        }
        onLearn?.invoke(reading, surface, confirmed)
    }

    private fun settleTail(isKnown: (String, String) -> Boolean) {
        if (!learn) {
            clearRun()
            return
        }
        if (runSurfaces.isEmpty()) return
        if (isContentOnly(runSurfaces.last())) return
        runSurfaces.removeAt(runSurfaces.size - 1)
        runReadings.removeAt(runReadings.size - 1)
        flush(isKnown)
    }

    @Synchronized
    fun setLearned(data: JSONObject?) {
        val next = LinkedHashMap<String, LinkedHashMap<String, SurfaceState>>()
        if (data != null) {
            for (reading in data.keys()) {
                val rawEntry = data.opt(reading)
                if (rawEntry !is JSONObject) continue
                val entry = LinkedHashMap<String, SurfaceState>()
                for (surface in rawEntry.keys()) {
                    val v = rawEntry.opt(surface)
                    when (v) {
                        is Number -> entry[surface] = SurfaceState(v.toInt(), false, Confidence.None)
                        is JSONObject -> {
                            val c = v.opt("count")
                            val count = if (c is Number) c.toInt() else 0
                            val inferred = v.opt("inferred") == true
                            val lv = v.opt("level")
                            var level = Confidence.None
                            if (lv is String) level = parseLevel(lv)
                            else if (inferred) level = Confidence.High
                            entry[surface] = SurfaceState(count, inferred, level)
                        }
                        else -> {}
                    }
                }
                next[reading] = entry
            }
        }
        counts.clear()
        counts.putAll(next)
        pending = null
        registerLearnedWords()
    }

    @Synchronized
    fun getLearned(): JSONObject {
        val out = JSONObject()
        for ((reading, entry) in counts) {
            val saved = JSONObject()
            for ((surface, s) in entry) {
                if (s.inferred || s.level != Confidence.None) {
                    val d = JSONObject()
                    d.put("count", s.count)
                    if (s.inferred) d.put("inferred", true)
                    if (s.level != Confidence.None) d.put("level", levelName(s.level))
                    saved.put(surface, d)
                } else {
                    saved.put(surface, s.count)
                }
            }
            out.put(reading, saved)
        }
        return out
    }

    @Synchronized
    fun learnedJson(): String = getLearned().toString()

    @Synchronized
    fun observe(reading: String, surface: String, isKnown: (String, String) -> Boolean) {
        if (!learn) {
            clearRun()
            return
        }
        if (reading.isEmpty() || surface.isEmpty()) {
            flush(isKnown)
            return
        }
        settleTail(isKnown)
        if (runSurfaces.isEmpty()) {
            runStarted = now()
            runCommit = commitSeq
            runStartedOk = true
        }
        runReadings.add(reading)
        runSurfaces.add(surface)
        if (runSurfaces.size > MAX_RUN_FRAGMENTS) clearRun()
    }

    @Synchronized
    fun confirmQuasi(reading: String, surface: String) {
        if (!learn) return
        var wasInferred = false
        var lv = Confidence.None
        var oldCount = 0
        val entry = counts[reading]
        val s = entry?.get(surface)
        if (s != null) {
            wasInferred = s.inferred
            lv = s.level
            oldCount = s.count
        }
        bump(reading, surface, 1)
        if (!wasInferred && lv == Confidence.Low && oldCount < LEARN_THRESHOLD) {
            val e = counts[reading]
            val ns = e?.get(surface)
            if (ns != null && ns.count >= LEARN_THRESHOLD) {
                ns.inferred = true
                onInferred?.invoke(reading, surface)
            }
        }
        if (count(reading, surface) == LEARN_THRESHOLD) registerWord(reading, surface)
    }

    @Synchronized
    fun noteAbandonedReading(reading: String) {
        if (!learn || !infer || reading.length < MIN_READING_LEN || reading.length > MAX_READING_LEN || !isAllHiragana(reading)) {
            abandonedReading = ""
            return
        }
        abandonedReading = reading
        abandonedAt = now()
        abandonedCommit = commitSeq
    }

    @Synchronized
    fun noteDeletedTail(reading: String) {
        if (!learn || !infer || reading.length < 2 || reading.length > 128 || !isAllHiragana(reading)) {
            deletedTail = ""
            deletedAt = 0L
            return
        }
        deletedTail = reading
        deletedAt = now()
    }

    @Synchronized
    fun noteCommit() {
        if (!learn) return
        commitSeq++
    }

    @Synchronized
    fun truncate(): Boolean {
        if (!learn) {
            clearRun()
            return false
        }
        if (runSurfaces.isEmpty()) return false
        val tail = runSurfaces.last()
        if (isAllHiragana(tail)) return false
        if (tail.length <= 1) {
            clearRun()
            return false
        }
        runSurfaces[runSurfaces.size - 1] = tail.substring(0, tail.length - 1)
        runTruncated = true
        return true
    }

    @Synchronized
    fun abandonRun() {
        clearRun()
    }

    @Synchronized
    fun endRun(isKnown: (String, String) -> Boolean) {
        if (!learn) {
            clearRun()
            return
        }
        settleTail(isKnown)
        flush(isKnown)
    }

    @Synchronized
    fun pendingProposal(): PendingProposal? = if (learn) pending else null

    @Synchronized
    fun confirmPending(): Boolean {
        if (!learn) {
            pending = null
            return false
        }
        val p = pending ?: return false
        pending = null
        bump(p.reading, p.surface, 1, true, p.level)
        registerWord(p.reading, p.surface)
        return true
    }

    @Synchronized
    fun confirmPending(reading: String, surface: String): Boolean {
        if (!learn) {
            pending = null
            return false
        }
        if (reading.isEmpty() || surface.isEmpty()) return false
        val p = pending ?: return false
        pending = null
        bump(reading, surface, 1, true, p.level)
        registerWord(reading, surface)
        return true
    }

    @Synchronized
    fun cancelPending(): Boolean {
        if (pending == null) return false
        pending = null
        return true
    }

    @Synchronized
    fun forget(reading: String, surface: String): Boolean {
        if (pending?.reading == reading && pending?.surface == surface) pending = null
        val entry = counts[reading] ?: return false
        if (!entry.containsKey(surface)) return false
        entry.remove(surface)
        if (entry.isEmpty()) counts.remove(reading)
        return true
    }

    private fun registerWord(reading: String, surface: String) {
        if (!learn) return
        onRegister?.invoke(listOf(reading to surface))
    }

    /** すでに学習済みの語 (しきい値に届いたもの・推し量って確認したもの) を登録へ渡す (読み込み時の移行) */
    @Synchronized
    fun registerLearnedWords() {
        if (!learn) return
        val cb = onRegister ?: return
        val pairs = ArrayList<Pair<String, String>>()
        for ((reading, entry) in counts) {
            for ((surface, s) in entry) {
                if (s.count >= LEARN_THRESHOLD || s.inferred) pairs.add(reading to surface)
            }
        }
        if (pairs.isNotEmpty()) cb(pairs)
    }

    @Synchronized
    fun count(reading: String, surface: String): Int = if (!learn) 0 else counts[reading]?.get(surface)?.count ?: 0

    @Synchronized
    fun isQuasi(reading: String, surface: String): Boolean {
        val c = count(reading, surface)
        return c > 0 && c < LEARN_THRESHOLD
    }

    @Synchronized
    fun isInferred(reading: String, surface: String): Boolean = learn && (counts[reading]?.get(surface)?.inferred ?: false)

    @Synchronized
    fun level(reading: String, surface: String): Confidence =
        if (learn) counts[reading]?.get(surface)?.level ?: Confidence.None else Confidence.None

    @Synchronized
    fun inferredFlags(reading: String, surfaces: List<String>): BooleanArray {
        val out = BooleanArray(surfaces.size)
        if (!learn) return out
        val entry = counts[reading] ?: return out
        for (i in surfaces.indices) {
            val s = entry[surfaces[i]]
            if (s != null) out[i] = s.inferred
        }
        return out
    }

    @Synchronized
    fun candidates(reading: String): List<String> {
        if (!learn) return emptyList()
        val entry = counts[reading] ?: return emptyList()
        val ranked = ArrayList<Pair<String, Int>>()
        for ((surface, s) in entry) {
            if (s.count >= LEARN_THRESHOLD) ranked.add(surface to s.count)
        }
        ranked.sortByDescending { it.second }
        return ranked.map { it.first }
    }

    @Synchronized
    fun quasiCandidates(reading: String): List<String> {
        if (!learn) return emptyList()
        val entry = counts[reading] ?: return emptyList()
        val ranked = ArrayList<Pair<String, Int>>()
        for ((surface, s) in entry) {
            if (s.count > 0 && s.count < LEARN_THRESHOLD) ranked.add(surface to s.count)
        }
        ranked.sortByDescending { it.second }
        return ranked.map { it.first }
    }
}

fun inferredNotice(surface: String, reading: String): String =
    "「${surface}」を「${reading}」で覚えますか"
