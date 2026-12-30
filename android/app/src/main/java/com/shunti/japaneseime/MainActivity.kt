package com.shunti.japaneseime

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Typeface
import android.net.Uri
import android.os.Bundle
import android.text.method.LinkMovementMethod
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView

/**
 * アプリの画面 = 設定画面。キーボードを使えるようにする手順、試し打ち、振動・見た目・学習の設定、ライセンスなど。
 * 部品は Android 標準のものだけ (AndroidX を使わない)。設定はキーボードを次に開いたときに反映される。
 */
class MainActivity : Activity() {
    private lateinit var settings: Settings
    private lateinit var haptics: Haptics
    private lateinit var col: LinearLayout
    private lateinit var step1: TextView
    private lateinit var step2: TextView
    private lateinit var pages: SettingsPages
    private lateinit var dictAdd: View
    private lateinit var dictReading: EditText
    private lateinit var dictList: LinearLayout
    /** 辞書の一覧で見ているパック: null = すべて、"" = 未収録、それ以外 = そのパック (PC 版の設定と同じ見方。2026-12-26) */
    private var dictPack: String? = null
    private var dictPackNew: String? = null   // 作ったばかりでまだ語の無いパック (語を入れるまで一覧に出す)
    private lateinit var dictPackChips: LinearLayout
    private lateinit var dictPackOps: LinearLayout
    private lateinit var dictTarget: TextView
    private lateinit var dictCount: TextView
    private lateinit var dictFileResult: TextView
    private lateinit var suppList: LinearLayout
    private val dp get() = resources.displayMetrics.density

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        settings = Settings(this)
        haptics = Haptics(this)
        pages = SettingsPages(this, { t, sp, bold, second -> text(t, sp, bold, second) }, ::themeColor, ::onColor, ::selectableBg, isDark(), ::summary)
        col = pages.box(Part.SETUP)
        setContentView(pages.root)
        build()
        pages.start(savedInstanceState?.getString("page")?.let { n -> Page.values().find { it.name == n } }, if (ready()) Page.KEYS else Page.SETUP)
        if (savedInstanceState == null) jumpTo(intent) else pages.scrollY = savedInstanceState.getInt("scroll")
    }

    /** 折りたたみスマホの開け閉めなどで画面を作り直しても、同じページを出す */
    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString("page", pages.chosen?.name)
        outState.putInt("scroll", pages.scrollY)
    }

    override fun onDestroy() {
        pages.stop()
        super.onDestroy()
    }

    @Deprecated("Android 12 まで。13 からは SettingsPages が受け取る")
    @Suppress("DEPRECATION")
    override fun onBackPressed() {
        if (!pages.back()) super.onBackPressed()
    }

    override fun onOptionsItemSelected(item: android.view.MenuItem): Boolean =
        (item.itemId == android.R.id.home && pages.back()) || super.onOptionsItemSelected(item)

    /** これから作る部品の行き先 */
    private fun into(p: Part) { col = pages.box(p) }

    /** 一覧に出す、いまの設定 */
    private fun summary(p: Page): String = when (p) {
        Page.SETUP -> if (ready()) "使えます" else "まだ使えません"
        Page.KEYS -> {
            val kana = when (settings.kanaLayout) { "FLICK" -> "フリック"; "GODAN" -> "GODAN"; else -> "QWERTY" }
            val alpha = if (settings.alphaLayout == "FLICK") "フリック" else "QWERTY"
            if (kana == alpha) "かなも英字も$kana" else "かなは$kana、英字は$alpha"
        }
        Page.CONVERT -> (if (settings.model == "light") "軽量" else "標準") + "モデル、ライブ変換は" +
            (if (!settings.liveDisplay) "オフ" else if (settings.liveWait) "遅延" else "常時")
        Page.LOOK -> listOf("端末に合わせる", "ライト", "ダーク").getOrElse(settings.theme) { "" } + "、高さ ${settings.heightPercent}%"
        Page.VOICE -> if (settings.voiceEnabled) "オン" else "オフ"
        Page.DICT -> "${UserDict.get(this).list(null).size} 語"
        Page.LEARN -> "AI学習は" + (if (settings.aiLearn) "オン" else "オフ")
        Page.ABOUT -> "バージョン " + packageManager.getPackageInfo(packageName, 0).versionName
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        jumpTo(intent)
    }

    /** キーボードのメニューの「辞書に登録」から来たときは、ユーザー辞書の所へ */
    private fun jumpTo(intent: Intent?) {
        // キーボードのマイクから来た (録音の権限が無い): 権限を求める
        if (intent?.getStringExtra("section") == "mic") {
            pages.open(Page.VOICE, animate = false)
            if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                requestPermissions(arrayOf(android.Manifest.permission.RECORD_AUDIO), REQ_MIC)
            return
        }
        if (intent?.getStringExtra("section") != "dict") return
        pages.open(Page.DICT, animate = false)
        pages.reveal(dictAdd)
        dictReading.requestFocus()
    }

    override fun onResume() {
        super.onResume()
        updateSteps()
        refreshSuppressed()   // キーボードで消した候補を読み直す
        pages.refresh()       // キーボードの ⚙ で変えた設定
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) { updateSteps(); pages.refresh() }   // キーボードの選択の画面から戻ったとき
    }

    private fun px(v: Int) = (v * dp).toInt()

    // ---------------------------------------------------------------- 画面の組み立て
    private fun build() {
        col.addView(text("文脈を読む AI 変換（shuntelligence）で打つ、日本語のフリックキーボード。変換は端末の中だけで行い、通信はしません。", 14f, secondary = true))

        section("キーボードを使えるようにする")
        step1 = text("", 15f)
        col.addView(step1)
        col.addView(button("キーボードの設定を開く") { startActivity(Intent(android.provider.Settings.ACTION_INPUT_METHOD_SETTINGS)) })
        step2 = text("", 15f)
        col.addView(step2)
        col.addView(button("キーボードを切り替える") { (getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager).showInputMethodPicker() })
        // 試し打ちの欄は、どのページでも画面の下にある (SettingsPages)

        into(Part.LAYOUT)
        col.addView(text("かなの配列", 14f, secondary = true))
        val kanaLayouts = listOf("FLICK", "QWERTY", "GODAN")
        col.addView(radios(listOf("フリック", "QWERTY (ローマ字)", "GODAN (ローマ字)"), kanaLayouts.indexOf(settings.kanaLayout).coerceAtLeast(0)) {
            settings.kanaLayout = kanaLayouts[it]
        })
        col.addView(switch("GODAN を左右反転", settings.godanMirror) { settings.godanMirror = it }, lp(top = 4))
        col.addView(text("英字の配列", 14f, secondary = true), lp(top = 8))
        col.addView(radios(listOf("QWERTY", "フリック"), if (settings.alphaLayout == "FLICK") 1 else 0) {
            settings.alphaLayout = if (it == 1) "FLICK" else "QWERTY"
        })
        into(Part.COMPOSE)
        // ライブ変換 (入力中の文字も変換して表示): PC 版と同じ オフ・遅延 (打つ手が止まってから)・常時 (2026-12-06)
        col.addView(text("ライブ変換 (入力中の文字も変換して表示)", 14f, secondary = true), lp(top = 8))
        col.addView(radios(listOf("オフ", "遅延", "常時"), if (!settings.liveDisplay) 0 else if (settings.liveWait) 1 else 2) {
            settings.liveDisplay = it > 0
            settings.liveWait = it == 1
        })
        col.addView(text("遅延は、打つ手が止まってから変換します。", 12f, secondary = true))
        col.addView(switch("句読点を入力中の文字にする", settings.punctComposing) { settings.punctComposing = it }, lp(top = 8))
        col.addView(text("オンにすると、何も打っていない時の句読点 (、。！？…) もすぐには確定せず、続けて打った字と一緒に確定します。", 12f, secondary = true))
        into(Part.GLIDE)
        col.addView(switch("グライド入力", settings.glideEnabled) { settings.glideEnabled = it }, lp(top = 8))
        col.addView(text("QWERTY のキーをなぞって入力する (ローマ字・英語)", 12f, secondary = true))
        into(Part.VOICE)
        col.addView(switch("声の入力", settings.voiceEnabled) {
            settings.voiceEnabled = it
            if (it && checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != android.content.pm.PackageManager.PERMISSION_GRANTED)
                requestPermissions(arrayOf(android.Manifest.permission.RECORD_AUDIO), REQ_MIC)
        }, lp(top = 8))
        col.addView(text("何も入力していない時、候補バーの左端にマイクが出ます。押して話し、もう一度押すと変換します。声はこの端末の中だけで変換し、外には送りません。初めて使う時は準備に 30 秒ほどかかります", 12f, secondary = true))
        col.addView(switch("マイクを候補バーの右端に置く", settings.micRight) { settings.micRight = it }, lp(top = 8))
        col.addView(switch("声の入力の学習", settings.voiceLearn) { settings.voiceLearn = it }, lp(top = 8))
        col.addView(text("文節の候補を選び直すと、その語と聞き間違いの癖を少しずつ覚えます", 12f, secondary = true))
        col.addView(button("声の学習をリセット") {
            AlertDialog.Builder(this)
                .setMessage("声の入力で覚えた語と聞き間違いの癖をすべて消しますか？")
                .setPositiveButton("消す") { _, _ -> java.io.File(filesDir, "voice_learn.tsv").delete() }
                .setNegativeButton("やめる", null)
                .show()
        }, lp(top = 4))
        into(Part.GLIDE)
        col.addView(switch("あA キーで数字パッドにも切り替える", settings.numericPad) { settings.numericPad = it }, lp(top = 8))
        col.addView(text("オンにすると、あA キーで 日本語 → 英字 → 数字 → 日本語 と回ります。", 12f, secondary = true))


        into(Part.MODEL)
        col.addView(radios(listOf("標準 (S8)", "軽量 (XS5)"), if (settings.model == "light") 1 else 0) {
            settings.model = if (it == 1) "light" else "standard"
        })
        col.addView(text("変換が遅いと感じる端末では軽量にしてください。次にキーボードを開いたときから変わります。", 12f, secondary = true))

        into(Part.HAPTIC)
        section("振動")
        val strength = radios(listOf("弱", "中", "強"), settings.hapticStrength) {
            settings.hapticStrength = it
            haptics.tick(it)   // 強さを選んだら一度鳴らす
        }
        col.addView(switch("キー入力時の振動", settings.haptic) {
            settings.haptic = it
            for (i in 0 until strength.childCount) strength.getChildAt(i).isEnabled = it
            if (it) haptics.tick(settings.hapticStrength)
        })
        col.addView(text("強さ", 14f, secondary = true), lp(top = 8))
        col.addView(strength)
        for (i in 0 until strength.childCount) strength.getChildAt(i).isEnabled = settings.haptic
        col.addView(text("端末の「タッチ時の振動」の設定に関係なく鳴ります。", 12f, secondary = true))

        into(Part.THEME)
        col.addView(text("テーマ", 14f, secondary = true))
        col.addView(radios(listOf("端末に合わせる", "ライト", "ダーク"), settings.theme) { settings.theme = it })
        into(Part.SIZE)
        val hLabel = text("", 14f, secondary = true)
        fun showH(v: Int) { hLabel.text = "キーボードの高さ  $v%" }
        showH(settings.heightPercent)
        col.addView(hLabel, lp(top = 12))
        col.addView(SeekBar(this).apply {
            max = (Settings.HEIGHT_MAX - Settings.HEIGHT_MIN) / 5
            progress = (settings.heightPercent - Settings.HEIGHT_MIN) / 5
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar, p: Int, fromUser: Boolean) {
                    val v = Settings.HEIGHT_MIN + p * 5
                    showH(v)
                    if (fromUser) { settings.heightPercent = v; pages.changed() }
                }
                override fun onStartTrackingTouch(s: SeekBar) {}
                override fun onStopTrackingTouch(s: SeekBar) {}
            })
        })
        col.addView(slider("キーボードの下の余白 (画面下のボタンと重なるとき)", "dp", 0, 48, 4, settings.bottomExtraDp) {
            settings.bottomExtraDp = it
        }, lp(top = 8))
        col.addView(slider("キーボードの幅", "%", Settings.WIDTH_MIN, 100, 5, settings.widthPercent) { settings.widthPercent = it }, lp(top = 8))
        col.addView(slider("キーボードの位置 (0 = 左、50 = 真ん中、100 = 右)", "", 0, 100, 10, settings.offsetPercent) {
            settings.offsetPercent = it
        }, lp(top = 8))
        into(Part.PLACE)
        col.addView(text("片手モード", 14f, secondary = true), lp(top = 12))
        col.addView(radios(listOf("オフ", "左手", "右手"), listOf("off", "left", "right").indexOf(settings.oneHanded).coerceAtLeast(0)) {
            settings.oneHanded = listOf("off", "left", "right")[it]
            if (it != 0) settings.floating = false
        })
        col.addView(switch("フローティング (画面の上の好きな所に小さく出す)", settings.floating) { settings.floating = it }, lp(top = 8))
        col.addView(text("フローティングは上端のつまみで動かせます。片手・フローティングは、キーボードの ⚙ からも切り替えられます。", 12f, secondary = true))
        into(Part.THEME)
        col.addView(switch("フリックの上下左右の字を出す", settings.flickHints) { settings.flickHints = it }, lp(top = 8))
        into(Part.TYPING)
        col.addView(switch("トグル入力 (同じキーを続けて押すと あ→い→う)", settings.toggleInput) { settings.toggleInput = it }, lp(top = 8))
        into(Part.CANDS)
        col.addView(text("候補の行の数", 14f, secondary = true), lp(top = 8))
        col.addView(radios(listOf("1 行", "2 行", "3 行"), (settings.candRows - 1).coerceIn(0, 2)) { settings.candRows = it + 1 })
        into(Part.COMPOSE)
        col.addView(switch("英数モードで打った字も変換する (全角の英数字など)", settings.alphaConvert) { settings.alphaConvert = it }, lp(top = 8))
        into(Part.TYPING)
        col.addView(text("フリックと一緒に使えます。別の字を続けたい時は、少し待つか別のキーを押します。", 12f, secondary = true))
        into(Part.PLACE)
        col.addView(text("下の「試し打ち」にはすぐに、ほかのアプリではキーボードを次に開いたときに反映されます。", 12f, secondary = true))

        into(Part.DICT)
        col.addView(text(
            "登録した単語は、AI 変換が文の中でもほかの語と比べて選びます (しゅんてぃはすごい → shuntiはすごい)。" +
                "動詞・形容詞は活用した形 (ググれば・ググった) でも変換されます。",
            13f, secondary = true,
        ))
        // HarmonyOS 版の設定と同じく、まとまりごとに角の丸いカードに分ける (ユーザー 2026-12-26「ボタンの重なり・場所が分かりにくい」)
        // 1. パック: 横に並んだ札から選ぶ。選んだパックの操作はその下に
        val packCard = card("パック")
        packCard.addView(text("見るパックを選びます。登録と取り込みは、選んでいるパックに入ります。", 12f, secondary = true))
        dictPackChips = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        packCard.addView(android.widget.HorizontalScrollView(this).apply {
            isHorizontalScrollBarEnabled = false
            addView(dictPackChips)
        }, lp(top = 8))
        dictPackOps = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        dictPackOps.addView(flatButton("名前を変える") { renamePack() }, weighted())
        dictPackOps.addView(flatButton("パックを消す", danger = true) { deletePack() }, weighted(left = 8))
        packCard.addView(dictPackOps, lp(top = 8))

        // 2. 登録
        val addCard = card("単語を登録")
        dictAdd = addCard
        dictTarget = text("", 12f, secondary = true)
        addCard.addView(dictTarget)
        dictReading = EditText(this).apply { hint = "読み (ひらがな)"; setSingleLine() }
        val dictWord = EditText(this).apply { hint = "単語"; setSingleLine() }
        addCard.addView(dictReading)
        addCard.addView(dictWord)
        val posKeys = UserDict.POS_LABELS.keys.toList()
        var pos = "noun"
        var group = "godan"
        val groupRow = chipGroup(listOf("五段 (書く・ググる)", "一段 (食べる)"), 0) { group = if (it == 1) "ichidan" else "godan" }
        groupRow.visibility = View.GONE
        addCard.addView(text("品詞", 13f, secondary = true), lp(top = 8))
        addCard.addView(chipGroup(UserDict.POS_LABELS.values.toList(), 0) {
            pos = posKeys[it]
            groupRow.visibility = if (pos == "verb") View.VISIBLE else View.GONE
        })
        addCard.addView(groupRow, lp(top = 8))
        val dictError = text("", 13f, secondary = true)
        addCard.addView(filledButton("登録") {
            val err = UserDict.get(this).add(dictReading.text.toString(), dictWord.text.toString(), pos, group, dictPack ?: "")
            dictError.text = err ?: ""
            if (err == null) {
                dictReading.setText("")
                dictWord.setText("")
                refreshDict()
            }
        }, lp(top = 12))
        addCard.addView(dictError)

        // 3. 一覧: 行を押すと「移す・削除」を選ぶ (ボタンを行に並べない)
        val listCard = card("登録した単語")
        dictCount = text("", 12f, secondary = true)
        listCard.addView(dictCount)
        dictList = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        // 一覧は別の画面に (issue #97: 語が増えると設定の画面が長くなった)
        listCard.addView(flatButton("一覧を開く") { showDictList() }, lp(top = 8))

        // 4. ファイル (issue #87)。形は userdict.json・読み<TAB>単語<TAB>品詞・CSV (MS-IME・Google 日本語入力・PC 版の書き出しも)
        val fileCard = card("ファイル")
        fileCard.addView(text("MS-IME・Google 日本語入力・PC 版の書き出したファイルを読めます。書き出しは、いま見ているパックの分です。", 12f, secondary = true))
        val io = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        io.addView(flatButton("取り込む") {
            startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), REQ_DICT_IMPORT)
        }, weighted())
        io.addView(flatButton("書き出す") {
            if (UserDict.get(this).list(dictPack).isEmpty()) { dictFileResult.text = "書き出す語がありません"; return@flatButton }
            chooseExportFormat()
        }, weighted(left = 8))
        fileCard.addView(io, lp(top = 8))
        dictFileResult = text("", 13f, secondary = true)
        fileCard.addView(dictFileResult)
        dictIoResult = dictFileResult
        refreshDict()

        // 削除した候補 (2026-12-09、HarmonyOS 版と同じ): キーボードで候補を長押しして消したものを戻す
        into(Part.HIDDEN)
        section("削除した候補")
        col.addView(text("キーボードで候補を長押しして「候補から削除」したものです。戻すとまた出ます。ここで足すこともできます。読みを空けると、読みに関係なくその表記を含む候補を出しません。", 14f, secondary = true))
        val supRead = EditText(this).apply { hint = "読み (空けるとすべての読み)"; setSingleLine() }
        val supWord = EditText(this).apply { hint = "出さない表記"; setSingleLine() }
        val supErr = text("", 12f, secondary = true)
        col.addView(supRead, lp(top = 4))
        col.addView(supWord)
        col.addView(button("足す") {
            val err = Suppressed.addManual(this, supRead.text.toString(), supWord.text.toString())
            supErr.text = err ?: ""
            if (err == null) { supRead.setText(""); supWord.setText(""); refreshSuppressed() }
        }, lp(top = 4))
        col.addView(supErr)
        suppList = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        col.addView(suppList)
        refreshSuppressed()

        into(Part.LEARN)
        col.addView(text("選んだ候補を覚えて、次から前に出します。覚えた中身はこの端末の中だけに保存します。", 14f, secondary = true))
        col.addView(switch("AI学習 (確定した文から、この端末の中で変換を育てます)", settings.aiLearn) { settings.aiLearn = it }, lp(top = 4))
        col.addView(text("最初はオフです。次にキーボードを開いたときから変わります。", 12f, secondary = true))
        val inferSwitch = switch("読みを推し量って覚える", settings.inferReadings) { settings.inferReadings = it }
        fun syncInferEnabled() {
            val on = settings.learnUnknownWords
            inferSwitch.isEnabled = on
            inferSwitch.alpha = if (on) 1f else 0.4f
        }
        col.addView(switch("未知語を覚える", settings.learnUnknownWords) {
            settings.learnUnknownWords = it
            syncInferEnabled()
        }, lp(top = 8))
        col.addView(text("組み立てた未知語を覚えます (読みを推し量る動き・新語追加もまとめて止めます)", 12f, secondary = true))
        col.addView(inferSwitch, lp(top = 8))
        col.addView(text("消した読みや文の途中で消した続きから読みを推し量って覚えます", 12f, secondary = true))
        syncInferEnabled()
        col.addView(button("学習をリセット") {
            AlertDialog.Builder(this)
                .setTitle("学習をリセット")
                .setMessage("覚えた変換をすべて消します。元に戻せません。")
                .setPositiveButton("消す") { _, _ ->
                    Learning.get(this).apply { clear(); save() }
                    UnknownWordsStore.get(this).clear()
                    // AI学習の中身も、どのモデルの分も (ai_learn.bin・ai_learn_<モデルの印>.bin・表記ごとの点数 ai_words.bin。キーボードは次に開いたときに初めの値に戻る)
                    filesDir.listFiles()?.filter { (it.name.startsWith("ai_learn") && it.name.endsWith(".bin")) || it.name == "ai_words.bin" }?.forEach { it.delete() }
                    SentenceFlow.init(this); SentenceFlow.clear()
                }
                .setNegativeButton("やめる", null)
                .show()
        })
        into(Part.HISTORY)
        col.addView(button("クリップボードの履歴を消す") {
            AlertDialog.Builder(this)
                .setTitle("クリップボードの履歴を消す")
                .setMessage("保存したクリップボードの履歴 (固定したものも含む) をすべて消します。元に戻せません。")
                .setPositiveButton("消す") { _, _ -> ClipStore.get(this).clear(all = true) }
                .setNegativeButton("やめる", null)
                .show()
        })

        into(Part.SUPPORT)
        section("応援する")
        col.addView(text("shunti IME は無料です。気に入ったら、開発の応援をしてもらえるとうれしいです。", 14f, secondary = true))
        col.addView(button("Buy Me a Coffee") { open("https://buymeacoffee.com/shunti") })
        col.addView(button("GitHub Sponsors") { open("https://github.com/sponsors/shuntilettuce") })

        into(Part.ABOUT)
        val ver = packageManager.getPackageInfo(packageName, 0).versionName
        col.addView(text("バージョン $ver", 14f, secondary = true))
        // 更新の確認: アプリは通信しない (権限も無い) ので、Android 版の Release の一覧をブラウザで開いて、版を見比べてもらう (ユーザー 2026-11-05)
        col.addView(button("github release") { open("https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next/releases?q=android&expanded=true") })
        col.addView(button("ライセンス") { showDoc("ライセンス", "licenses.txt") })
        col.addView(button("プライバシーポリシー") { showDoc("プライバシーポリシー", "privacy.txt") })
        col.addView(button("ソースコード (GitHub)") { open("https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next") })
    }

    private fun open(url: String) {
        runCatching { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) }
    }

    /** 登録した単語の一覧 (新しいものが上。それぞれ削除できる) */
    private fun refreshSuppressed() {
        if (!::suppList.isInitialized) return
        Suppressed.load(this)
        suppList.removeAllViews()
        val rows = Suppressed.rows()
        if (rows.isEmpty()) { suppList.addView(text("ありません", 13f, secondary = true)); return }
        suppList.addView(button("すべて戻す") { Suppressed.restoreAll(this); refreshSuppressed() }, lp(top = 4))
        for ((r, w) in rows) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            row.addView(text(if (r.isEmpty()) "(すべての読み) → $w" else "$r → $w", 15f), LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            row.addView(button("戻す") {
                Suppressed.restore(this, r, w)
                refreshSuppressed()
            }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            suppList.addView(row)
        }
    }

    private var dictIoResult: TextView? = null

    @Deprecated("Activity の結果 (この画面は androidx を使っていない)")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        val uri = data?.data
        if (resultCode != RESULT_OK || uri == null) return
        val out = dictIoResult
        when (requestCode) {
            REQ_DICT_IMPORT -> {
                val bytes = runCatching { contentResolver.openInputStream(uri)?.use { it.readBytes() } }.getOrNull()
                if (bytes == null) { out?.text = "ファイルを読めませんでした"; return }
                val (n, bad) = UserDict.get(this).importText(decodeText(bytes), dictPack ?: "")
                if (n > 0 && dictPack == dictPackNew) dictPackNew = null
                out?.text = buildString {
                    append("$n 語を登録しました。")
                    if (bad.isNotEmpty()) {
                        append(" 登録できなかった行: ${bad.size}")
                        for (b in bad.take(5)) append("\n").append(b)
                        if (bad.size > 5) append("\n…")
                    }
                }
                refreshDict()
            }
            REQ_DICT_EXPORT -> {
                val dict = UserDict.get(this)
                val ok = runCatching {
                    contentResolver.openOutputStream(uri, "wt")?.use { it.write(dict.exportBytes(exportFormat, dictPack)) } != null
                }.getOrDefault(false)
                out?.text = if (ok) "${dict.list(dictPack).size} 語を書き出しました。" else "書き出せませんでした"
            }
        }
    }

    /** 文字コードを見て読む: UTF-16 (BOM あり。MS-IME の一覧の出力) か UTF-8 */
    private fun decodeText(b: ByteArray): String = when {
        b.size >= 2 && b[0] == 0xFF.toByte() && b[1] == 0xFE.toByte() -> String(b, 2, b.size - 2, Charsets.UTF_16LE)
        b.size >= 2 && b[0] == 0xFE.toByte() && b[1] == 0xFF.toByte() -> String(b, 2, b.size - 2, Charsets.UTF_16BE)
        else -> String(b, Charsets.UTF_8)
    }

    private fun packLabel(p: String?) = when (p) { null -> "すべて"; "" -> "未収録"; else -> p }

    private fun allPacks(): List<String> = (UserDict.get(this).packs() + listOfNotNull(dictPackNew)).distinct().sorted()

    private fun askPackName(title: String, initial: String, done: (String) -> Unit) {
        val edit = EditText(this).apply { hint = "パックの名前"; setText(initial) }
        AlertDialog.Builder(this).setTitle(title).setView(edit)
            .setPositiveButton("OK") { _, _ -> edit.text.toString().trim().takeIf { it.isNotEmpty() }?.let(done) }
            .setNegativeButton("キャンセル", null).show()
    }

    private fun renamePack() {
        val from = dictPack ?: return
        if (from.isEmpty()) return
        askPackName("パックの名前を変える", from) { to ->
            UserDict.get(this).renamePack(from, to)
            if (dictPackNew == from) dictPackNew = to
            dictPack = to
            refreshDict()
        }
    }

    private fun deletePack() {
        val name = dictPack ?: return
        if (name.isEmpty()) return
        val n = UserDict.get(this).list(name).size
        AlertDialog.Builder(this).setTitle("パック「$name」を消す")
            .setMessage("中の $n 語も消しますか？\n「語は残す」を選ぶと、語は未収録に戻します。")
            .setPositiveButton("語も消す") { _, _ -> dropPack(name, true) }
            .setNeutralButton("語は残す") { _, _ -> dropPack(name, false) }
            .setNegativeButton("キャンセル", null).show()
    }

    private fun dropPack(name: String, withWords: Boolean) {
        val dict = UserDict.get(this)
        if (withWords) for (e in dict.list(name)) UnknownWordsStore.get(this).forget(e.reading, e.word)
        dict.removePack(name, withWords)
        if (dictPackNew == name) dictPackNew = null
        dictPack = null
        refreshDict()
    }

    /** 語を別のパックへ移す */
    private fun moveEntry(e: UserDict.Entry) {
        val packs = allPacks().filter { it != e.pack }
        val items = (if (e.pack.isNotEmpty()) listOf("未収録") else emptyList()) + packs + "新しいパック…"
        AlertDialog.Builder(this).setTitle("「${e.word}」を移す").setItems(items.toTypedArray()) { _, i ->
            val pick = items[i]
            when {
                i == items.size - 1 -> askPackName("新しいパック", "") { name -> UserDict.get(this).moveToPack(e, name); refreshDict() }
                pick == "未収録" && e.pack.isNotEmpty() && i == 0 -> { UserDict.get(this).moveToPack(e, ""); refreshDict() }
                else -> { UserDict.get(this).moveToPack(e, pick); if (pick == dictPackNew) dictPackNew = null; refreshDict() }
            }
        }.show()
    }

    private var dictDialog: android.app.Dialog? = null
    private var dictDialogTitle: TextView? = null

    private fun showDictList() {
        val d = dictDialog ?: android.app.Dialog(this, if (isDark()) android.R.style.Theme_DeviceDefault_NoActionBar else android.R.style.Theme_DeviceDefault_Light_NoActionBar).also { dlg ->
            val root = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(px(20), px(16), px(20), px(16))
                // 画面の端まで描く端末で、題名と「閉じる」が状態バーに重なって押せなかった (2026-12-30、S24 で確認)
                setOnApplyWindowInsetsListener { v, insets ->
                    if (android.os.Build.VERSION.SDK_INT >= 30) {
                        val b = insets.getInsets(android.view.WindowInsets.Type.systemBars())
                        v.setPadding(px(20) + b.left, px(16) + b.top, px(20) + b.right, px(16) + b.bottom)
                    }
                    insets
                }
            }
            val head = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
            val title = text("登録した単語", 20f, bold = true)
            head.addView(title, weighted())
            head.addView(flatButton("閉じる") { dlg.dismiss() })
            root.addView(head)
            root.addView(android.widget.ScrollView(this).apply { addView(dictList) },
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f).apply { topMargin = px(8) })
            dlg.setContentView(root)
            dictDialogTitle = title
            dictDialog = dlg
        }
        dictDialogTitle?.text = "登録した単語  ${packLabel(dictPack)}"
        d.show()
    }

    private fun refreshDict() {
        dictList.removeAllViews()
        val dict = UserDict.get(this)
        if (dictPack == dictPackNew && dictPackNew != null && dict.list(dictPackNew).isNotEmpty()) dictPackNew = null
        if (dictPack != null && dictPack!!.isNotEmpty() && dictPack !in allPacks()) dictPack = null
        // パックの札
        dictPackChips.removeAllViews()
        val chips = listOf<String?>(null, "") + allPacks()
        for (p in chips) {
            val n = dict.list(p).size
            dictPackChips.addView(chip("${packLabel(p)}  $n", p == dictPack) { dictPack = p; refreshDict() }, chipLp())
        }
        dictPackChips.addView(chip("＋ 新しいパック", false) {
            askPackName("新しいパック", "") { name -> dictPackNew = name; dictPack = name; refreshDict() }
        }, chipLp())
        dictPackOps.visibility = if (dictPack.isNullOrEmpty()) View.GONE else View.VISIBLE
        dictTarget.text = "登録先: " + (if (dictPack.isNullOrEmpty()) "未収録" else "パック「$dictPack」")
        val shown = dict.list(dictPack)
        dictCount.text = "${packLabel(dictPack)}: ${shown.size} 語。押すと移す・削除を選べます。"
        for ((i, e) in shown.asReversed().withIndex()) {
            if (i > 0) dictList.addView(View(this).apply { setBackgroundColor(themeColor(android.R.attr.colorControlHighlight)) },
                LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, px(1)))
            val posLabel = UserDict.POS_LABELS[e.pos] ?: "名詞"
            val g = if (e.pos == "verb") (if (e.group == "ichidan") "・一段" else "・五段") else ""
            val sub = posLabel + g + (if (dictPack == null && e.pack.isNotEmpty()) "  ·  ${e.pack}" else "")
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(0, px(10), 0, px(10))
                isClickable = true
                background = selectableBg()
                setOnClickListener { entryMenu(e) }
            }
            row.addView(text("${e.reading}  →  ${e.word}", 16f).apply { setPadding(0, 0, 0, 0) })
            row.addView(text(sub, 12f, secondary = true).apply { setPadding(0, px(2), 0, 0) })
            dictList.addView(row)
        }
        pages.refresh()
        if (shown.isEmpty()) dictList.addView(text(if (dictPack == null) "まだ登録していません" else "このパックには語がありません", 13f, secondary = true))
    }

    private var exportFormat = UserDict.Format.MSIME

    /** 書き出しの形を選ぶ (PC 版と同じ 3 つ・同じ順) */
    private fun chooseExportFormat() {
        val items = arrayOf("MS-IME (.txt・UTF-16)", "CSV (.csv)", "Google 日本語入力・Mozc (.txt)")
        AlertDialog.Builder(this).setTitle("書き出す形").setItems(items) { _, i ->
            exportFormat = UserDict.Format.values()[i]
            val csv = exportFormat == UserDict.Format.CSV
            startActivityForResult(
                Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                    .setType(if (csv) "text/csv" else "text/plain")
                    .putExtra(Intent.EXTRA_TITLE, if (csv) "shunti-userdict.csv" else "shunti-userdict.txt"),
                REQ_DICT_EXPORT,
            )
        }.setNegativeButton("キャンセル", null).show()
    }

    private fun entryMenu(e: UserDict.Entry) {
        AlertDialog.Builder(this).setTitle("${e.reading} → ${e.word}")
            .setItems(arrayOf("別のパックへ移す", "削除")) { _, i ->
                if (i == 0) moveEntry(e) else {
                    UserDict.get(this).remove(e)
                    UnknownWordsStore.get(this).forget(e.reading, e.word)
                    refreshDict()
                }
            }.setNegativeButton("キャンセル", null).show()
    }

    /** キーボードを有効にして、選んでいるか */
    private fun ready() =
        (android.provider.Settings.Secure.getString(contentResolver, android.provider.Settings.Secure.DEFAULT_INPUT_METHOD) ?: "").startsWith("$packageName/")

    /** 手順の状態: 有効にしたか・選んでいるか (設定の画面から戻るたびに見直す) */
    private fun updateSteps() {
        if (!::step1.isInitialized) return
        val imm = getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager
        val enabled = imm.enabledInputMethodList.any { it.packageName == packageName }
        val cur = android.provider.Settings.Secure.getString(contentResolver, android.provider.Settings.Secure.DEFAULT_INPUT_METHOD) ?: ""
        val selected = cur.startsWith("$packageName/")
        step1.text = if (enabled) "✓ 1. キーボードの一覧で shunti IME を有効にした" else "1. キーボードの一覧で shunti IME を有効にする"
        step2.text = if (selected) "✓ 2. shunti IME に切り替えた" else "2. shunti IME に切り替える"
    }

    private fun showDoc(title: String, asset: String) {
        val body = runCatching { assets.open(asset).bufferedReader().readText() }.getOrDefault("")
        val tv = text(body, 13f).apply {
            setPadding(px(20), px(8), px(20), px(8))
            setTextIsSelectable(true)
            movementMethod = LinkMovementMethod.getInstance()
        }
        AlertDialog.Builder(this)
            .setTitle(title)
            .setView(ScrollView(this).apply { addView(tv) })
            .setPositiveButton("閉じる", null)
            .show()
    }

    // ---------------------------------------------------------------- 部品
    private fun lp(top: Int = 0) = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
        topMargin = px(top)
    }

    private fun section(title: String) {
        col.addView(text(title, 18f, bold = true), lp(top = 28))
    }

    private fun isDark() = (resources.configuration.uiMode and android.content.res.Configuration.UI_MODE_NIGHT_MASK) ==
        android.content.res.Configuration.UI_MODE_NIGHT_YES

    private fun themeColor(attr: Int): Int {
        val a = obtainStyledAttributes(intArrayOf(attr))
        val c = a.getColor(0, 0xFF888888.toInt())
        a.recycle()
        return c
    }

    private fun rounded(color: Int, radiusDp: Int, stroke: Int = 0) = android.graphics.drawable.GradientDrawable().apply {
        setColor(color)
        cornerRadius = px(radiusDp).toFloat()
        if (stroke != 0) setStroke(px(1), stroke)
    }

    private fun selectableBg(): android.graphics.drawable.Drawable? {
        val a = obtainStyledAttributes(intArrayOf(android.R.attr.selectableItemBackground))
        val d = a.getDrawable(0)
        a.recycle()
        return d
    }

    /** 角の丸いカード (HarmonyOS 版の設定と同じ形)。見出しつきで col に足し、中身を入れる箱を返す */
    private fun card(title: String): LinearLayout {
        val c = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(px(16), px(12), px(16), px(14))
            background = rounded(if (isDark()) 0xFF26282C.toInt() else 0xFFF1F3F5.toInt(), 16)
        }
        c.addView(text(title, 15f, bold = true))
        col.addView(c, lp(top = 12))
        return c
    }

    /** 横に並べるボタン (幅を等分) */
    private fun flatButton(label: String, danger: Boolean = false, onClick: () -> Unit) = Button(this).apply {
        text = label
        typeface = JpFont.get(context)
        isAllCaps = false
        val fg = if (danger) 0xFFD9534F.toInt() else themeColor(android.R.attr.colorAccent)
        setTextColor(fg)
        background = android.graphics.drawable.RippleDrawable(
            android.content.res.ColorStateList.valueOf(0x22888888), rounded(0, 24, stroke = fg), null)
        stateListAnimator = null
        setOnClickListener { onClick() }
    }

    /** 主のボタン: 強調色で塗る */
    private fun filledButton(label: String, onClick: () -> Unit) = TextView(this).apply {
        text = label
        typeface = Typeface.create(JpFont.get(context), Typeface.BOLD)
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
        gravity = Gravity.CENTER
        setPadding(0, px(12), 0, px(12))
        val accent = themeColor(android.R.attr.colorAccent)
        background = android.graphics.drawable.RippleDrawable(
            android.content.res.ColorStateList.valueOf(0x33000000), rounded(accent, 24), null)
        setTextColor(onColor(accent))
        isClickable = true
        setOnClickListener { onClick() }
    }

    private fun onColor(c: Int): Int {
        val lum = 0.299 * android.graphics.Color.red(c) + 0.587 * android.graphics.Color.green(c) + 0.114 * android.graphics.Color.blue(c)
        return if (lum > 150) 0xFF111111.toInt() else 0xFFFFFFFF.toInt()
    }

    /** 札を横に並べて 1 つ選ぶ (はみ出すときは横に送れる) */
    private fun chipGroup(labels: List<String>, selected: Int, onPick: (Int) -> Unit): View {
        val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        var cur = selected
        fun draw() {
            row.removeAllViews()
            labels.forEachIndexed { i, l -> row.addView(chip(l, i == cur) { cur = i; draw(); onPick(i) }, chipLp()) }
        }
        draw()
        return android.widget.HorizontalScrollView(this).apply { isHorizontalScrollBarEnabled = false; addView(row) }
    }

    private fun weighted(left: Int = 0) = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { leftMargin = px(left) }

    /** パックの札。選んでいるものは強調色で塗る */
    private fun chip(label: String, on: Boolean, onClick: () -> Unit) = TextView(this).apply {
        text = label
        typeface = JpFont.get(context)
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
        setPadding(px(14), px(8), px(14), px(8))
        val accent = themeColor(android.R.attr.colorAccent)
        if (on) {
            background = rounded(accent, 18)
            // 強調色が明るいとき (ダークテーマなど) は白い字が飛ぶので、明るさで字の色を選ぶ
            setTextColor(onColor(accent))
            typeface = Typeface.create(JpFont.get(context), Typeface.BOLD)
        } else {
            background = rounded(0, 18, stroke = themeColor(android.R.attr.textColorSecondary))
            setTextColor(themeColor(android.R.attr.textColorPrimary))
        }
        setOnClickListener { onClick() }
    }

    private fun chipLp() = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { rightMargin = px(8) }

    private fun text(s: String, sp: Float, bold: Boolean = false, secondary: Boolean = false) = TextView(this).apply {
        text = s
        setTextSize(TypedValue.COMPLEX_UNIT_SP, sp)
        typeface = if (bold) Typeface.create(JpFont.get(context), Typeface.BOLD) else JpFont.get(context)
        // 見出し・本文はテーマのはっきりした文字色、補足は薄い文字色
        val attr = obtainStyledAttributes(intArrayOf(if (secondary) android.R.attr.textColorSecondary else android.R.attr.textColorPrimary))
        attr.getColorStateList(0)?.let { setTextColor(it) }
        attr.recycle()
        setLineSpacing(0f, 1.5f)   // BIZ UDP ゴシックは行の高さが字とほぼ同じで、そのままだと 2 行以上の文が詰まって読みにくい
        setPadding(0, px(4), 0, px(4))
    }

    private fun button(label: String, onClick: () -> Unit) = Button(this).apply {
        text = label
        typeface = JpFont.get(context)
        isAllCaps = false
        setOnClickListener { onClick() }
        layoutParams = lp(top = 8)   // ボタンどうしが縦にくっつかないように (ユーザー 2026-11-05)。横に並べる所は addView で別に指定
    }

    @Suppress("DEPRECATION")
    private fun switch(label: String, on: Boolean, onChange: (Boolean) -> Unit) = Switch(this).apply {
        text = label
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
        isChecked = on
        setPadding(0, px(8), 0, px(8))
        setOnCheckedChangeListener { _, v -> onChange(v); pages.changed() }
    }

    /** 目盛りつきのつまみ。値は min..max を step 刻み */
    private fun slider(label: String, unit: String, min: Int, max: Int, step: Int, value: Int, onChange: (Int) -> Unit): View {
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        val t = text("", 14f, secondary = true)
        fun show(v: Int) { t.text = "$label  $v$unit" }
        show(value)
        box.addView(t)
        box.addView(SeekBar(this).apply {
            this.max = (max - min) / step
            progress = (value - min) / step
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(s: SeekBar, p: Int, fromUser: Boolean) {
                    val v = min + p * step
                    show(v)
                    if (fromUser) { onChange(v); pages.changed() }
                }
                override fun onStartTrackingTouch(s: SeekBar) {}
                override fun onStopTrackingTouch(s: SeekBar) {}
            })
        })
        return box
    }

    /**
     * 選ぶ部品。横 1 列に収まるときは横、収まらないときは縦に並べる。横のままだと幅の狭い画面で後ろの選択肢が押し縮められ、
     * 字が欠けたり縦に潰れたりした (ユーザー 2026-11-26「低画素なスマホで表示すると埋もれる文字がかなり多い」)
     */
    private fun radios(labels: List<String>, selected: Int, onPick: (Int) -> Unit) = RadioGroup(this).apply {
        val buttons = labels.mapIndexed { i, l ->
            RadioButton(this@MainActivity).apply {
                id = View.generateViewId()
                text = l
                isChecked = i == selected
                setPadding(0, 0, px(12), 0)
                setOnClickListener { onPick(i); pages.changed() }
            }
        }
        val free = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED)
        val need = buttons.sumOf { it.measure(free, free); it.measuredWidth }
        val room = pages.contentWidth - px(40)   // カードの中でも収まるように
        orientation = if (need <= room) RadioGroup.HORIZONTAL else RadioGroup.VERTICAL
        for (b in buttons) addView(b)
    }

    companion object {
        private const val REQ_MIC = 41
        private const val REQ_DICT_IMPORT = 42
        private const val REQ_DICT_EXPORT = 43
    }
}
