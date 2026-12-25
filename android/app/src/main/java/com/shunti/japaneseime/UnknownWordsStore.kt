package com.shunti.japaneseime

import android.os.Handler
import android.os.Looper
import org.json.JSONObject
import java.io.File
import java.util.concurrent.Executors

class UnknownWordsStore private constructor(private val file: File) {
    private val handler = Handler(Looper.getMainLooper())
    private val saver = Executors.newSingleThreadExecutor { r ->
        Thread(r, "shunti-unknown-words").apply { isDaemon = true }
    }
    private val saveTask = Runnable { saveNow() }
    private var savePending = false
    private var dirty = false

    init {
        if (file.exists()) {
            runCatching {
                val o = JSONObject(file.readText())
                UnknownWordLearner.setLearned(o)
            }.onFailure {
                UnknownWordLearner.setLearned(null)
                keepBroken(file)
            }
        }
    }

    @Synchronized
    fun scheduleSave() {
        dirty = true
        if (savePending) return
        savePending = true
        handler.postDelayed(saveTask, SAVE_DELAY_MS)
    }

    @Synchronized
    fun saveNow() {
        if (savePending) {
            handler.removeCallbacks(saveTask)
            savePending = false
        }
        if (!dirty) return
        dirty = false
        saver.execute {
            val json = runCatching { UnknownWordLearner.learnedJson() }.getOrNull()
            if (json == null || !writeAtomic(file, json)) markDirty()
        }
    }

    @Synchronized
    private fun markDirty() {
        dirty = true
    }

    @Synchronized
    fun clear() {
        UnknownWordLearner.setLearned(null)
        dirty = true
        saveNow()
    }

    /** ユーザー辞書から消した語を学習からも忘れる (すぐ登録し直さない) */
    @Synchronized
    fun forget(reading: String, surface: String) {
        if (UnknownWordLearner.forget(reading, surface)) {
            dirty = true
            saveNow()
        }
    }

    companion object {
        private const val SAVE_DELAY_MS = 500L
        private var instance: UnknownWordsStore? = null

        @Synchronized
        fun get(context: android.content.Context): UnknownWordsStore =
            instance ?: UnknownWordsStore(File(context.filesDir, "unknown_words.json")).also { instance = it }
    }
}
