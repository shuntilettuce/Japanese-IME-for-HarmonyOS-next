package com.shunti.japaneseime

/** QWERTY の字のキーを長押しして打つ記号 (並びは Gboard と同じ) */
object KeySymbols {
    private const val KEYS = "qwertyuiopasdfghjkl-zxcvbnm"
    private const val SYMBOLS = "%\\|=[]<>{}@#¥_&-+()/*\"':;!?"
    private const val WIDE = "()!?"   // かなではフリックのキーボードと同じく全角

    /** 設定: キーの長押しで記号を打つ */
    var Settings.keySymbols: Boolean
        get() = prefs.getBoolean("keySymbols", true)
        set(v) = prefs.edit().putBoolean("keySymbols", v).apply()

    /** キーの動作 ("char:q" など) に付いた記号。無ければ null */
    fun of(action: String, kana: Boolean): String? {
        if (action == "punct:.") return "/"   // 英字の形には、/ の付く ー のキーが無い
        if (!action.startsWith("char:") || action.length != 6) return null
        val c = SYMBOLS.getOrNull(KEYS.indexOf(action[5])) ?: return null
        return (if (kana && c in WIDE) c + 0xFEE0 else c).toString()
    }
}
