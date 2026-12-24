package com.shunti.japaneseime

import android.annotation.SuppressLint
import android.content.Context
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Handler
import android.os.Looper
import java.io.File
import java.util.concurrent.Executors

/**
 * 声の入力 (2026-12-09)。端末の中だけで認識する (ES4 の聞き取り + XS4L の変換、Windows の声の窓と同じ部品)。
 * 録音は 16 kHz・モノラル。押して話し、もう一度押すと認識する。最長 [MAX_SEC] 秒で自動で止まる。
 * 初めて開くときは、普通の辞書から音素の辞書を作ってキャッシュに控えるので数十秒かかる (次からは読むだけ)
 */
class VoiceEngine(private val ctx: Context) {
    enum class State { IDLE, LOADING, RECORDING, BUSY }

    var state = State.IDLE
        private set
    var onChange: (() -> Unit)? = null
    /** 認識の結果 (候補の文、1 位が先頭)。失敗・何も聞こえなければ空 */
    var onResult: ((List<String>) -> Unit)? = null
    var lastMs = 0L
        private set
    /** 最後の認識の文節ツリー (onResult の前に入る。作れなかった時は null) */
    var tree: VoiceTree? = null
        private set
    /** 録音中の声の強さ (周波数の帯ごと 0〜1、[BANDS] 本)。録音のスレッドから main へ送る */
    var onLevels: ((FloatArray) -> Unit)? = null
    /** 録音した長さ (秒) */
    val recordedSec: Float get() = n / RATE.toFloat()

    private val main = Handler(Looper.getMainLooper())
    private val worker = Executors.newSingleThreadExecutor()
    @Volatile private var opened = false
    @Volatile private var recording = false
    @Volatile private var gen = 0
    private var rec: AudioRecord? = null
    private var recThread: Thread? = null
    private var pcm = ShortArray(0)
    private var n = 0

    private fun set(s: State) { state = s; main.post { onChange?.invoke() } }

    /** 部品を開く (別のスレッドで。開いていれば何もしない) */
    fun prepare(done: (() -> Unit)? = null) {
        if (opened) { done?.let { main.post(it) }; return }
        worker.execute {
            if (!opened) {
                val hear = File(ctx.cacheDir, "voice_hear_ops.tsv")
                runCatching { ctx.assets.open("voice_hear_ops.tsv").use { i -> hear.outputStream().use { i.copyTo(it) } } }
                opened = nativeOpen(ctx.assets, ctx.cacheDir.path, hear.path) >= 0
            }
            done?.let { main.post(it) }
        }
    }

    /** ボタンを押した: 止まっていれば録音を始め、録音中なら止めて認識する */
    fun toggle() {
        when (state) {
            State.RECORDING -> stop()
            State.IDLE -> {
                if (!opened) {
                    set(State.LOADING)
                    val g = gen
                    prepare {
                        if (g != gen) return@prepare   // 準備中に閉じられた
                        if (opened) { state = State.IDLE; start() } else set(State.IDLE)
                    }
                } else start()
            }
            else -> {}
        }
    }

    @SuppressLint("MissingPermission")   // 呼ぶ側 (KkcIme) が権限を確かめてから
    private fun start() {
        val minBuf = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
        val r = runCatching {
            AudioRecord(MediaRecorder.AudioSource.VOICE_RECOGNITION, RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, maxOf(minBuf, RATE / 5 * 2))
        }.getOrNull()
        if (r == null || r.state != AudioRecord.STATE_INITIALIZED) { r?.release(); set(State.IDLE); onResult?.invoke(emptyList()); return }
        rec = r
        pcm = ShortArray(RATE * MAX_SEC)
        n = 0
        recording = true
        val g = gen
        r.startRecording()
        set(State.RECORDING)
        recThread = Thread {
            val buf = ShortArray(RATE / 50)   // 20 ms ずつ読んで、スペクトラムを動かす
            val spec = Spectrum()
            try {
                while (recording && g == gen && n < pcm.size) {
                    val k = r.read(buf, 0, minOf(buf.size, pcm.size - n))
                    if (k <= 0 || !recording || g != gen) break
                    System.arraycopy(buf, 0, pcm, n, k)
                    n += k
                    val lv = spec.levels(pcm, n)
                    main.post { onLevels?.invoke(lv) }
                }
            } finally {
                // 録音のスレッドが AudioRecord を止めて解放する (read の最中に release しない)
                runCatching { r.stop() }
                r.release()
            }
            if (recording && g == gen) main.post { if (state == State.RECORDING) stop() }   // 最長の長さに届いた
        }.also { it.start() }
    }

    private fun joinRecThread() {
        val t = recThread ?: return
        recThread = null
        if (t !== Thread.currentThread()) runCatching { t.join(500) }
    }

    private fun stop() {
        recording = false
        if (rec == null) return
        rec = null
        joinRecThread()   // 録音のスレッドが録音を終えて解放するのを待つ
        set(State.BUSY)
        val g = gen
        val len = n
        val x = FloatArray(len) { pcm[it] / 32768f }
        worker.execute {
            val t0 = System.currentTimeMillis()
            val out = if (len >= RATE / 4) nativeRecognize(x) else emptyArray()
            lastMs = System.currentTimeMillis() - t0
            val cands = if (out.size > 2) out.drop(2).filter { it.isNotEmpty() } else emptyList()
            val t = if (cands.isNotEmpty()) VoiceTree.parse(nativeTree()) else null
            main.post {
                if (g != gen) return@post   // 取り消した後の結果は捨てる
                state = State.IDLE
                tree = t
                onChange?.invoke()
                onResult?.invoke(cands)
            }
        }
    }

    /** 録音を捨てて止める (キーボードを閉じた時) */
    fun cancel() {
        gen++
        when (state) {
            State.LOADING -> set(State.IDLE)   // あとで始まる start() を止める
            State.RECORDING -> {
                recording = false
                rec = null
                joinRecThread()
                set(State.IDLE)
            }
            State.BUSY -> set(State.IDLE)   // あとで届く結果を捨てる
            else -> {}
        }
    }

    companion object {
        const val RATE = 16000
        const val MAX_SEC = 20
        const val BANDS = 28

        init { System.loadLibrary("kkc") }

        @JvmStatic private external fun nativeOpen(am: android.content.res.AssetManager, cache: String, hear: String): Int
        @JvmStatic private external fun nativeRecognize(pcm: FloatArray): Array<String>
        @JvmStatic private external fun nativeTree(): Array<String>
        @JvmStatic external fun nativeOpName(i: Int): String
        @JvmStatic external fun nativeOpBias(tsv: String)
        @JvmStatic external fun nativeClose()
    }
}

/** 録音の最後の 512 サンプル (32 ms) の FFT を、80 Hz〜7 kHz の対数の間隔の帯にまとめる */
private class Spectrum {
    private val N = 512
    private val re = FloatArray(N)
    private val im = FloatArray(N)
    private val win = FloatArray(N) { (0.5 - 0.5 * Math.cos(2 * Math.PI * it / (N - 1))).toFloat() }
    private val edges = IntArray(VoiceEngine.BANDS + 1) { i ->
        val f = 80.0 * Math.pow(7000.0 / 80.0, i / VoiceEngine.BANDS.toDouble())
        (f * N / VoiceEngine.RATE).toInt().coerceIn(1, N / 2)
    }

    private val db = FloatArray(VoiceEngine.BANDS)
    private var floor = 0f      // 0 から始めて、最初の小さい値ですぐ下がる
    private var peak = -100f

    fun levels(pcm: ShortArray, n: Int): FloatArray {
        val out = FloatArray(VoiceEngine.BANDS)
        if (n < N) return out
        for (i in 0 until N) { re[i] = pcm[n - N + i] / 32768f * win[i]; im[i] = 0f }
        fft()
        for (b in 0 until VoiceEngine.BANDS) {
            val lo = edges[b]
            val hi = maxOf(edges[b + 1], lo + 1)
            var e = 0f
            for (k in lo until hi) e = maxOf(e, re[k] * re[k] + im[k] * im[k])
            db[b] = 10 * Math.log10(e + 1e-12).toFloat()
        }
        // 12/09 デッドゾーンを自動で: 帯の中の値で、静かな時の底 (floor) と声の山 (peak) を追い、その間を 0〜1 にする。
        // 底は下がる時はすぐ・上がる時はゆっくり、山は上がる時はすぐ・下がる時はゆっくり。幅は少なくとも 30 dB
        val hi = db.maxOrNull() ?: -100f
        // 底は帯の平均の低い所で追う (1 本の帯の揺れで底が下がりすぎないように)。底から 12 dB は 0 (デッドゾーン)、
        // 幅は少なくとも 45 dB。山はゆっくり下げる (大声の後も棒が大きく動き続けないように)
        val avg = db.average().toFloat()
        floor = if (avg < floor) avg else floor + (avg - floor) * 0.005f
        peak = if (hi > peak) hi else peak + (hi - peak) * 0.005f
        // 12/09 起動直後がほぼ無音 (端末によってはデジタルの 0 に近い) だと、底が下がりすぎて小さな雑音でも棒が振り切れた。
        // 底は -40 dB より下げない (小さい雑音の大きさ)。上も声の目安 (10 dB、0.1 の振幅の声で約 20 dB) より下げない
        val bottom = maxOf(floor, -40f) + 12f
        val top = maxOf(peak, bottom + 45f, 10f)
        for (b in 0 until VoiceEngine.BANDS) out[b] = ((db[b] - bottom) / (top - bottom)).coerceIn(0f, 1f)
        return out
    }

    private fun fft() {
        var j = 0
        for (i in 1 until N) {
            var bit = N shr 1
            while (j and bit != 0) { j = j xor bit; bit = bit shr 1 }
            j = j xor bit
            if (i < j) { val t = re[i]; re[i] = re[j]; re[j] = t }
        }
        var len = 2
        while (len <= N) {
            val ang = -2 * Math.PI / len
            for (i in 0 until N step len) {
                for (k in 0 until len / 2) {
                    val c = Math.cos(ang * k).toFloat()
                    val s = Math.sin(ang * k).toFloat()
                    val a = i + k
                    val b = a + len / 2
                    val tr = re[b] * c - im[b] * s
                    val ti = re[b] * s + im[b] * c
                    re[b] = re[a] - tr; im[b] = im[a] - ti
                    re[a] += tr; im[a] += ti
                }
            }
            len = len shl 1
        }
    }
}
