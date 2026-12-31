package com.shunti.japaneseime

import android.content.ClipData
import android.content.ClipDescription
import android.content.ClipboardManager
import android.content.Intent
import android.content.res.Configuration
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Rect
import android.inputmethodservice.InputMethodService
import android.os.Handler
import android.os.Looper
import android.util.TypedValue
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputContentInfo
import android.view.inputmethod.InputMethodManager
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView
import java.util.concurrent.Executors

/**
 * shunti IME (Android 版)。入力の決まりは HarmonyOS 版の移植 (InputHandler)、変換は AI 変換 (shuntelligence) だけ。
 * 画面: 上に候補の帯 (入力中は変換の候補、確定の後は絵文字とクリップボード。右端に ⚙)、
 * 下にキーボード (フリック / QWERTY / 記号・絵文字の一覧 / メニュー のどれか)。
 * 置き方は 3 通り: 普通 (幅と左右の位置を設定で変えられる)・片手 (左か右に寄せる)・フローティング (画面の上の好きな所)。
 */
class KkcIme : InputMethodService(), InputHandler.Host, MenuView.Host, VoicePanel.Host {
    companion object {
        const val AI_LEARN_FILE = "ai_learn.bin"   // AI学習で育てた中身 (filesDir の中。学習のリセットで消す)
        private const val EXTRA_SENSITIVE = "android.content.extra.IS_SENSITIVE"   // ClipDescription.EXTRA_IS_SENSITIVE (API 33)
        private const val MIC_MARK = "\u0001mic\u0001"   // 声の入力のマイクのチップ (絵文字は使わず、ic_mic を描く)
        // 設定の画面がもう開いていても、頼んだページへ移る (NEW_TASK だけだと、前に出るだけで伝わらない)
        private const val OPEN_FLAGS = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP
        private const val CLIP_PREFIX = "\u0001clip\u0001"   // 候補の帯の中で、貼り付けのチップを見分ける印 (表示はしない)
    }

    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())
    private var engine: Engine? = null
    override var ai: AiConverter? = null
        private set

    private lateinit var tables: Tables
    private lateinit var learning: Learning
    private lateinit var recent: RecentSymbols
    private lateinit var input: InputHandler
    private lateinit var settings: Settings
    private lateinit var haptics: Haptics
    private var viewSig = ""   // 画面の作りに効く設定。変わったら作り直す

    private var bar: LinearLayout? = null
    private val fill by lazy { if (android.os.Build.VERSION.SDK_INT >= 30) InlineFill(this) { render() } else null }   // 端末の自動入力の候補
    private var fillStrip: View? = null
    private var micSlot: TextView? = null   // 右端のマイク (設定「マイクを候補バーの右端に置く」。⚙ の左に固定。issue #93)
    // 提案の行 (候補の帯の上。提案があるときだけ出す)
    private var suggBox: FrameLayout? = null
    private var suggRow: LinearLayout? = null
    private var suggKey = ""
    private val suggShow = Runnable { showSuggestions() }
    private var scroll: FrameLayout? = null   // 1 行なら横に、2 行以上なら縦に動かす (issue #96)
    private var flick: KeyboardView? = null
    private var qwerty: QwertyKeyboardView? = null
    private var godan: GodanKeyboardView? = null
    private var palette: PaletteView? = null
    private var lastSub: InputHandler.SubMode? = null
    private var menu: MenuView? = null
    private var voicePanel: VoicePanel? = null
    private var candList: CandList? = null   // 候補の一覧 (右端の印で開く)
    private var gearSlot: View? = null
    private var arrowSlot: View? = null   // 候補の一覧を開く印。打っている間は ⚙ の代わりに出す
    private var root: FrameLayout? = null
    private var block: LinearLayout? = null   // 候補の帯 + キーボード (片手・フローティングで動かす塊)
    private var theme: Map<String, Int> = emptyMap()
    private var navInset = 0   // 画面下のナビゲーションバーの高さ (最後に分かった値)

    // クリップボード: 履歴は ClipStore (文・画像・動画を保存。2026-11-05)。fresh = まだ貼っていない新しいコピー
    private lateinit var clipStore: ClipStore
    private val clipWorker = Executors.newSingleThreadExecutor()   // 画像・動画の写しを取る (変換の worker を待たせない)
    private var freshClip: ClipStore.Clip? = null
    // 声の入力 (2026-12-09): 何も入力していない時に候補バーの左端にマイク。結果は候補バーに並べ、押すと確定
    private var voice: VoiceEngine? = null
    private var voiceCands: List<String> = emptyList()
    // 声の入力の画面をキーボードの場所に出しているか (録音・変換中・結果)。取り消しか確定で false に戻る
    private var voiceShowing = false
    private var voiceLearn: VoiceLearn? = null
    private val thumbs = android.util.LruCache<Long, android.graphics.Bitmap>(40)
    private var clipboard: ClipboardManager? = null
    private val clipListener = ClipboardManager.OnPrimaryClipChangedListener { readClip() }

    override val ic: InputConnection? get() = currentInputConnection
    override val editorInfo: EditorInfo? get() = currentInputEditorInfo

    override fun onCreate() {
        super.onCreate()
        tables = Tables.load(assets)
        learning = Learning.get(this)
        SentenceFlow.init(this)
        settings = Settings(this)
        UnknownWordsStore.get(this)
        UnknownWordLearner.learn = settings.learnUnknownWords
        UnknownWordLearner.infer = settings.inferReadings
        haptics = Haptics(this)
        recent = RecentSymbols(getSharedPreferences("shunti", MODE_PRIVATE), tables.DEFAULT_RECENT_SYMBOLS)
        voiceLearn = VoiceLearn(this)
        voice = VoiceEngine(this).also { v ->
            v.onChange = { syncVoicePanel(); render() }
            v.onLevels = { lv -> voicePanel?.setLevels(lv, v.recordedSec) }
            v.onResult = { c ->
                voiceCands = c
                if (c.isEmpty()) {
                    android.widget.Toast.makeText(this, "聞き取れませんでした", android.widget.Toast.LENGTH_SHORT).show()
                    voiceShowing = false
                } else voicePanel?.showResult(c, v.tree)
                render()
            }
        }
        input = InputHandler(this, tables, learning, settings, UserDict.get(this))
        clipStore = ClipStore.get(this)
        clipboard = (getSystemService(CLIPBOARD_SERVICE) as? ClipboardManager)?.also { it.addPrimaryClipChangedListener(clipListener) }
        openEngine()
    }

    private var engineModel = ""   // 開いているモデルの資産の名前

    // 辞書とモデルは裏で開く (開くまでは、かなとカタカナだけを出す)。設定で変換モデルを替えたときも開き直す
    private fun openEngine() {
        val file = settings.modelFile
        if (file == engineModel) return
        engineModel = file
        worker.execute {
            val e = Engine.open(assets, tables.SLURS, model = file)
            main.post {
                if (worker.isShutdown) {   // 開いている間に IME が終わった
                    e?.close()
                    return@post
                }
                val old = engine
                engine = e
                e?.setSuggest(settings.separateSuggest)
                e?.allowSlurs = settings.allowSlurs
                ai = if (e != null) AiConverter(e, worker, main).also { a -> a.keysFor = { k -> input.keysFor(k) }; a.learnedTop = { r, l, lid -> learning.top(r, l, lid) } } else null
                // 品詞の記録の無い (前の版の) 学習の表記は、読みと表記だけで網をたどって品詞を決める (PC 版と同じ。2026-11-09)
                learning.lidResolver = ai?.let { a -> { r: String, s: String -> a.resolveLid(r, s) } }
                ai?.setAiLearn(aiLearnPath())
                if (settings.glideEnabled) ai?.glidePrepare(0)   // グライド入力の辞書の木を前もって (なぞった時に待たせない)
                userSynced = -1   // 新しいエンジンにユーザー辞書を入れ直す
                sentForms = null
                syncUserWords()
                if (input.composingText.isNotEmpty()) input.updateCandidates()
                // 前のエンジンは、作業用のスレッドに残っている変換が済んでから閉じる (スレッドは 1 本なので順番どおり)
                if (old != null) worker.execute { old.close() }
            }
        }
    }

    override fun onDestroy() {
        clipboard?.removePrimaryClipChangedListener(clipListener)
        UnknownWordsStore.get(this).saveNow()
        learning.save()
        recent.save()
        ai = null   // この後に届く変換の結果で、閉じたエンジンを使わないように
        worker.execute { engine?.close() }
        worker.shutdown()
        clipWorker.shutdown()
        super.onDestroy()
    }

    /** 横向きでも全画面の入力欄 (抽出画面) にしない */
    override fun onEvaluateFullscreenMode() = false

    // ---------------------------------------------------------------- 画面の組み立て
    private fun sig() = listOf(
        settings.isDark(this), settings.heightPercent, settings.flickHints, settings.toggleInput, settings.candRows, settings.widthPercent, settings.offsetPercent, settings.bottomExtraDp,
        settings.oneHanded, settings.floating, resources.configuration.orientation,
        SplitKeys.on(this, settings), resources.configuration.screenWidthDp,   // 折りたたみスマホの開け閉め
        // アプリの画面で変えたら、次にキーボードを出したときに作り直す (配列・マイクの位置が前のままだった。2026-12-30)
        settings.kanaLayout, settings.alphaLayout, settings.voiceEnabled, settings.micRight,
        settings.keyTextPercent,
    ).joinToString("/")

    override fun onCreateInputView(): View {
        KeyText.percent = settings.keyTextPercent
        val dp = resources.displayMetrics.density
        val screenW = resources.displayMetrics.widthPixels
        viewSig = sig()
        theme = if (settings.isDark(this)) tables.DARK_THEME else tables.LIGHT_THEME
        val floating = settings.floating
        val side = if (floating) "off" else settings.oneHanded
        val landscape = resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE
        val scale = settings.heightPercent / 100f * (if (floating) 0.85f else 1f)
        // 1 行の高さ (設定の 100% のとき)。以前の 120% を標準にした (前の標準は低すぎた)
        val rowH = (if (landscape) 53 else 67) * dp * scale
        val kbH = rowH * 4 + 8 * dp

        val kb = KeyboardView(this, input, tables, ::tick, ::special).also {
            it.theme = theme
            it.hints = settings.flickHints
            it.toggle = settings.toggleInput
            it.rowH = rowH
        }
        val qw = QwertyKeyboardView(this, input, tables, ::tick, ::special).also { it.theme = theme; it.totalH = kbH; it.glide = settings.glideEnabled }
        val gd = GodanKeyboardView(this, input, tables, ::tick).also { it.theme = theme; it.totalH = kbH; it.mirror = settings.godanMirror }
        val pal = PaletteView(this, input, tables, recent, ::tick).also { it.theme = theme; it.totalH = kbH }
        val mv = MenuView(this, this, ::tick).also { it.theme = theme; it.totalH = kbH }
        val vp = VoicePanel(this, ::tick).also { it.host = this; it.theme = theme; it.totalH = kbH; it.visibility = View.GONE; it.learn = voiceLearn }
        val part = SplitKeys.part(this, settings, screenW * settings.widthPercent / 100)   // 左右に分けるときの片側の幅
        kb.split = part
        qw.split = part
        qw.symbols = with(KeySymbols) { settings.keySymbols }
        gd.split = part
        val frame = FrameLayout(this).apply {
            addView(kb)
            addView(qw)
            addView(gd)
            addView(pal)
            addView(mv)
            addView(vp)
        }
        // 候補の帯 (横に動かせる) と、右端の ⚙
        val rows = settings.candRows.coerceIn(1, 3)
        val line = CandRow.lineColor(theme.getValue("textSecondary"))
        val b: LinearLayout = if (rows > 1) WrapRow(this, line) else CandRow(this, line)
        val sc: FrameLayout = if (rows > 1) android.widget.ScrollView(this).apply {
            isVerticalScrollBarEnabled = false
            addView(b, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        } else HorizontalScrollView(this).apply {
            isHorizontalScrollBarEnabled = false
            addView(b)
        }
        val arrow = CandList.arrow(this, theme, "候補の一覧を開く") { tick(); candList?.open(); render() }
        val gear = TextView(this).apply {
            text = "⚙"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
            setTextColor(theme.getValue("textSecondary"))
            gravity = Gravity.CENTER
            setOnClickListener {
                tick()
                input.commitTopCandidate()
                input.subMode = if (input.subMode == InputHandler.SubMode.MENU) InputHandler.SubMode.KANA else InputHandler.SubMode.MENU
                if (input.subMode == InputHandler.SubMode.MENU) menu?.reset()
                render()
            }
            // 長押しでフローティングの切り替え
            setOnLongClickListener {
                tick()
                toggleFloating()
                true
            }
        }
        val mic = TextView(this).apply {
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
            setTextColor(theme.getValue("accent"))
            gravity = Gravity.CENTER
            setPadding((8 * dp).toInt(), 0, (8 * dp).toInt(), 0)
            visibility = View.GONE
            setOnClickListener { tick(); onMic() }
        }
        micSlot = mic
        // 端末の自動入力の候補 (認証コード・パスワードなど)。出ている間は、候補の帯と入れ替える
        fillStrip = fill?.strip(TextView(this).apply {
            pasteIcon(this, "")
            gravity = Gravity.CENTER
            setPadding((12 * dp).toInt(), 0, (12 * dp).toInt(), 0)
            setOnClickListener { tick(); pasteFromClipboard() }
        })
        val strip = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            addView(sc, LinearLayout.LayoutParams(0, (44 * rows * dp).toInt(), 1f))
            fillStrip?.let { addView(it, LinearLayout.LayoutParams(0, (44 * rows * dp).toInt(), 1f)) }
            addView(mic, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (44 * dp).toInt()))
            addView(gear, LinearLayout.LayoutParams((44 * dp).toInt(), (44 * dp).toInt()))
            addView(arrow, LinearLayout.LayoutParams((44 * dp).toInt(), (44 * dp).toInt()))
        }
        // 提案の行: 「提案」+ 札を横に (はみ出したら横に動かせる)。打ち間違いの直しは左寄せ、ほかは右寄せ
        val sRow = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL; gravity = Gravity.CENTER_VERTICAL }
        val sScroll = HorizontalScrollView(this).apply {
            isHorizontalScrollBarEnabled = false
            isFillViewport = true
            addView(sRow, FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.MATCH_PARENT))
        }
        val sBox = FrameLayout(this).apply {
            visibility = suggHidden()
            addView(sScroll, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        }
        val list = CandList(this, theme, listOf(strip, frame), { window }) { tick(); closeCandList() }
        candList?.close()   // 作り直す前の一覧
        candList = list
        gearSlot = gear
        arrowSlot = arrow
        // 帯に収まりきらないときだけ印を出す。並べ終わってから決まる
        b.addOnLayoutChangeListener { _, _, _, _, _, _, _, _, _ -> syncArrow(b.width > sc.width || b.height > sc.height) }
        val blk = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(theme.getValue("panelBg"))
            if (floating) addView(DragHandle(), LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, (20 * dp).toInt()))
            addView(sBox, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, (34 * dp).toInt()))
            addView(strip)
            addView(frame)
            addView(list, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0))
        }
        val r = FrameLayout(this)
        if (floating) {
            // 窓は画面いっぱいの高さにして中は透明。触れられるのはキーボードの所だけ (onComputeInsets)
            val w = screenW * Settings.FLOAT_PERCENT / 100
            r.minimumHeight = resources.displayMetrics.heightPixels
            blk.elevation = 8 * dp
            r.addView(blk, FrameLayout.LayoutParams(w, ViewGroup.LayoutParams.WRAP_CONTENT))
            r.post { placeFloating() }
        } else {
            val w = if (side != "off") screenW * Settings.ONE_HAND_PERCENT / 100 else screenW * settings.widthPercent / 100
            val left = when (side) {
                "left" -> 0
                "right" -> screenW - w
                else -> (screenW - w) * settings.offsetPercent / 100
            }
            r.setBackgroundColor(theme.getValue("panelBg"))
            r.addView(blk, FrameLayout.LayoutParams(w, ViewGroup.LayoutParams.WRAP_CONTENT).apply { leftMargin = left })
            if (side != "off") {
                // 空いた側: 反対側へ寄せる・片手をやめる
                val pane = LinearLayout(this).apply {
                    orientation = LinearLayout.VERTICAL
                    gravity = Gravity.CENTER
                    addView(sideButton("⇆") { toggleOneHanded(if (side == "left") "right" else "left") })
                    addView(sideButton("⤢") { toggleOneHanded(side) })
                }
                r.addView(pane, FrameLayout.LayoutParams(screenW - w, ViewGroup.LayoutParams.MATCH_PARENT).apply {
                    leftMargin = if (side == "left") w else 0
                })
            }
            // 画面下のナビゲーションバー (キーボードを隠す・切り替えるボタン) にキーが重ならないよう、窓がバーに重なる分だけ下を空ける。
            // 窓に届く insets は「バーが窓に重なっている量」なので、窓がもとからバーの上に置かれる端末 (Android 14 以前の多く) では 0 になり、
            // 何も空けない。決め打ちの最低値は置かない (Xperia 1 II でバーの上に 2 重の空白ができた)。
            // ボタンの当たる範囲 (tappableElement) がバーの高さより大きく知らされる端末もあるので、大きい方を使う。
            // 設定の「キーボードの下の余白」はその上に足す。作り直した画面には知らせが来ないことがあるので、最後に分かった値を先に当てておく
            val extra = (settings.bottomExtraDp * dp).toInt()
            fun pad(nav: Int) = nav + extra
            r.setPadding(0, 0, 0, pad(navInset))
            r.setOnApplyWindowInsetsListener { v, insets ->
                val bottom = if (android.os.Build.VERSION.SDK_INT >= 30) maxOf(
                    insets.getInsets(android.view.WindowInsets.Type.navigationBars()).bottom,
                    insets.getInsets(android.view.WindowInsets.Type.tappableElement()).bottom)
                else @Suppress("DEPRECATION") insets.systemWindowInsetBottom
                navInset = bottom
                v.setPadding(0, 0, 0, pad(bottom))
                insets
            }
            r.post { r.requestApplyInsets() }
        }
        bar = b
        scroll = sc
        suggBox = sBox
        suggRow = sRow
        suggKey = ""
        flick = kb
        qwerty = qw
        godan = gd
        palette = pal
        menu = mv
        voicePanel = vp
        if (voiceShowing && voiceCands.isNotEmpty()) vp.showResult(voiceCands, voice?.tree) else syncVoicePanel()
        block = blk
        root = r
        styleNavBar()
        render()
        return r
    }

    /**
     * ナビゲーションバーの下地をキーボードと続いて見えるようにする。
     * targetSdk 35 以降の Android 15 以降は画面の端まで描く決まり (edge-to-edge) で、3 ボタンのときだけ
     * システムがバーの裏に半透明の暗い幕を掛ける (ジェスチャーのときは掛けない)。キーボードは下の余白を自分の色で塗っているので、
     * 幕を外せば続いて見える。Android 14 以前はバーの色そのものをキーボードの色にする。
     * ボタンの色も背景の明るさに合わせる (明るいテーマで白いボタンだと見えない)
     */
    @Suppress("DEPRECATION")
    private fun styleNavBar() {
        val w = window?.window ?: return
        val sdk = android.os.Build.VERSION.SDK_INT
        if (sdk >= 29) w.isNavigationBarContrastEnforced = false
        if (sdk < 35) w.navigationBarColor = theme.getValue("panelBg")
        val light = !settings.isDark(this)
        if (sdk >= 30) {
            val flag = android.view.WindowInsetsController.APPEARANCE_LIGHT_NAVIGATION_BARS
            w.insetsController?.setSystemBarsAppearance(if (light) flag else 0, flag)
        } else {
            val v = w.decorView
            v.systemUiVisibility = if (light) v.systemUiVisibility or View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR
            else v.systemUiVisibility and View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR.inv()
        }
    }

    private fun sideButton(label: String, onClick: () -> Unit) = TextView(this).apply {
        val dp = resources.displayMetrics.density
        text = label
        setTextSize(TypedValue.COMPLEX_UNIT_SP, 22f)
        setTextColor(theme.getValue("textSecondary"))
        gravity = Gravity.CENTER
        setPadding(0, (14 * dp).toInt(), 0, (14 * dp).toInt())
        setOnClickListener {
            tick()
            onClick()
        }
    }

    // ---------------------------------------------------------------- フローティング
    /** 保存した位置 (画面に対する割合) に置く。画面からはみ出さないように */
    private fun placeFloating() {
        val r = root ?: return
        val b = block ?: return
        if (r.width == 0 || b.width == 0) {   // まだ大きさが決まっていない: 決まってから置く
            r.post { placeFloating() }
            return
        }
        val lp = b.layoutParams as FrameLayout.LayoutParams
        lp.leftMargin = (settings.floatX * r.width).toInt().coerceIn(0, maxOf(0, r.width - b.width))
        lp.topMargin = (settings.floatY * r.height).toInt().coerceIn(0, maxOf(0, r.height - b.height))
        b.layoutParams = lp
    }

    /**
     * フローティングの上端のつまみ: ドラッグで動かし、離したら位置を覚える。
     * 画面の下の端より先まで押し込んで離すと、フローティングをやめて下に戻す (押し込んでいる間は薄く出す)
     */
    private inner class DragHandle : View(this@KkcIme) {
        private val p = Paint(Paint.ANTI_ALIAS_FLAG)
        private var sx = 0f
        private var sy = 0f
        private var ml = 0
        private var mt = 0
        private var dock = false

        override fun onDraw(canvas: Canvas) {
            val dp = resources.displayMetrics.density
            p.color = theme.getValue("textSecondary")
            canvas.drawRoundRect(width / 2f - 20 * dp, height / 2f - 2 * dp, width / 2f + 20 * dp, height / 2f + 2 * dp, 2 * dp, 2 * dp, p)
        }

        @android.annotation.SuppressLint("ClickableViewAccessibility")
        override fun onTouchEvent(e: MotionEvent): Boolean {
            val r = root ?: return true
            val b = block ?: return true
            val lp = b.layoutParams as FrameLayout.LayoutParams
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    sx = e.rawX; sy = e.rawY; ml = lp.leftMargin; mt = lp.topMargin
                    dock = false
                }
                MotionEvent.ACTION_MOVE -> {
                    val maxTop = maxOf(0, r.height - b.height)
                    val want = (mt + (e.rawY - sy)).toInt()
                    lp.leftMargin = (ml + (e.rawX - sx)).toInt().coerceIn(0, maxOf(0, r.width - b.width))
                    lp.topMargin = want.coerceIn(0, maxTop)
                    b.layoutParams = lp
                    dock = want > maxTop + 48 * resources.displayMetrics.density
                    b.alpha = if (dock) 0.55f else 1f
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    if (dock && e.actionMasked == MotionEvent.ACTION_UP) {
                        toggleFloating()   // 下に戻す
                        return true
                    }
                    b.alpha = 1f
                    if (r.width > 0 && r.height > 0) {
                        settings.floatX = lp.leftMargin.toFloat() / r.width
                        settings.floatY = lp.topMargin.toFloat() / r.height
                    }
                }
            }
            return true
        }
    }

    /**
     * フローティングのとき: 入力欄のアプリは画面いっぱいのまま (キーボードの分を縮めない)、
     * 触れて反応するのはキーボードの所だけにする。ほかは下のアプリに触れる
     */
    override fun onComputeInsets(outInsets: Insets) {
        super.onComputeInsets(outInsets)
        val r = root ?: return
        val b = block ?: return
        if (!settings.floating || r.height == 0) return
        val loc = IntArray(2)
        b.getLocationInWindow(loc)
        val rootLoc = IntArray(2)
        r.getLocationInWindow(rootLoc)
        val bottom = rootLoc[1] + r.height
        outInsets.contentTopInsets = bottom
        outInsets.visibleTopInsets = bottom
        outInsets.touchableInsets = Insets.TOUCHABLE_INSETS_REGION
        outInsets.touchableRegion.set(Rect(loc[0], loc[1], loc[0] + b.width, loc[1] + b.height))
    }

    // ---------------------------------------------------------------- 入力欄の出入り
    /** キーボードを開くたびに、設定画面で変えた見た目を反映し、新しいコピーがないか見る */
    override fun onStartInputView(info: EditorInfo?, restarting: Boolean) {
        super.onStartInputView(info, restarting)
        if (root != null && sig() != viewSig) setInputView(onCreateInputView())
        styleNavBar()   // 開くたびに当て直す (窓を作り直すと戻ることがある)
        readClip()
        openEngine()   // 設定で変換モデルを替えた (同じなら何もしない)
        engine?.setSuggest(settings.separateSuggest)
        engine?.allowSlurs = settings.allowSlurs
        ai?.setAiLearn(aiLearnPath())   // 設定で変えた・学習のリセットで消された
        qwerty?.symbols = with(KeySymbols) { settings.keySymbols }
        qwerty?.glide = settings.glideEnabled   // グライド入力 (設定で変えた)
        if (settings.glideEnabled) ai?.glidePrepare(0)
        Suppressed.load(this)   // 設定の画面で戻した候補を読み直す
        UnknownWordLearner.learn = settings.learnUnknownWords
        UnknownWordLearner.infer = settings.inferReadings
        if (settings.learnUnknownWords) UnknownWordLearner.registerLearnedWords()
        if (!settings.learnUnknownWords) UnknownWordLearner.abandonRun()
        if ((!settings.learnUnknownWords || !settings.inferReadings) && (input.pendingInferred != null || input.pendingEditActive)) input.cancelPendingInferred()
        if (settings.voiceEnabled && hasMic()) voice?.prepare()   // 声の部品を前もって開く (初回は音素の辞書を作る)
        syncUserWords()
    }

    /** AI学習の保存先 (オフなら null) */
    private fun aiLearnPath(): String? = if (settings.aiLearn) java.io.File(filesDir, AI_LEARN_FILE).path else null

    private var userSynced = -1

    private var learnSynced = -1
    private var sentForms: String? = null   // 最後に網に入れた語 (新しいエンジンでは null に戻す)

    /** ユーザー辞書か、学習で 2 回以上選んだ語が変わっていたら、変換の網に入れ直す (変換と同じ裏のスレッドで) */
    private fun syncUserWords() {
        val e = engine ?: return
        val dict = UserDict.get(this)
        val v = dict.version
        if (v == userSynced && learning.version == learnSynced) return
        userSynced = v
        learnSynced = learning.version
        val forms = dict.engineForms() + learning.strongForms()
        // 学習のたびに版は変わるが、網に入れる語はたいてい同じ。同じなら入れ直さない (変換の控えも捨てずに済む)
        val key = forms.joinToString("\u0001") { "${it.reading}\u0002${it.surface}\u0002${it.tmplReading}\u0002${it.tmplSurface}\u0002${it.lid}" }
        if (key == sentForms) return
        sentForms = key
        worker.execute {
            e.setUserWords(forms)
            main.post { ai?.clearCache() }
        }
    }

    override fun onStartInput(attribute: EditorInfo?, restarting: Boolean) {
        super.onStartInput(attribute, restarting)
        input.onInputStart(attribute, restarting)
    }

    /** キーボードだけを隠したとき (ナビゲーションバーの ∨ など)。標準の処理より先に、入力中の文字を確定して状態を空にする */
    override fun onFinishInputView(finishingInput: Boolean) {
        if (!finishingInput) input.onViewHidden()
        voice?.cancel()
        voiceCands = emptyList()
        voiceShowing = false
        super.onFinishInputView(finishingInput)
    }

    /** 入力欄の未確定の範囲が変わった (アプリの送信ボタンで欄が空になったときなど) */
    override fun onUpdateSelection(oldSelStart: Int, oldSelEnd: Int, newSelStart: Int, newSelEnd: Int, candidatesStart: Int, candidatesEnd: Int) {
        super.onUpdateSelection(oldSelStart, oldSelEnd, newSelStart, newSelEnd, candidatesStart, candidatesEnd)
        input.onHostCursor(newSelStart, newSelEnd, candidatesStart, candidatesEnd)
        input.onFieldComposing(candidatesStart, candidatesEnd)
        input.onHostSelection(newSelStart, newSelEnd)
    }

    /** 端末の自動入力が、候補を出す大きさと見た目を聞いてきた。null なら、端末が自分の小窓で出す */
    override fun onCreateInlineSuggestionsRequest(uiExtras: android.os.Bundle): android.view.inputmethod.InlineSuggestionsRequest? =
        if (settings.inlineFill) fill?.request(if (settings.isDark(this)) tables.DARK_THEME else tables.LIGHT_THEME, resources.displayMetrics.widthPixels) else null

    override fun onInlineSuggestionsResponse(response: android.view.inputmethod.InlineSuggestionsResponse): Boolean {
        fill?.onResponse(response) ?: return false
        return true
    }

    override fun onFinishInput() {
        super.onFinishInput()
        fill?.clear()
        input.onInputStop()
        recent.save()
    }

    /** キーの長押しの操作 (KeyboardView / QwertyKeyboardView から) */
    private fun special(action: String) {
        when (action) {
            "onehand-left" -> toggleOneHanded("left")
            "onehand-right" -> toggleOneHanded("right")
        }
    }

    /** キーに触れた瞬間の振動 (設定でオフにできる) */
    private fun tick() {
        if (settings.haptic) haptics.tick(settings.hapticStrength)
    }

    // ---------------------------------------------------------------- クリップボード
    private var lastClip: String? = null
    private var lastClipStamp = 0L

    /**
     * 新しくコピーされた文を履歴に足し、候補の帯に貼り付けのチップを出す (読めるのは選ばれているキーボードのときだけ)。
     * 同じ文をもう一度コピーしたときも出す (コピーした時刻で見分ける。前は文が同じだと出なかった)
     */
    private fun readClip() {
        val clip = runCatching { clipboard?.primaryClip }.getOrNull() ?: return
        if (clip.itemCount == 0) return
        val desc = clip.description
        val stamp = desc?.timestamp ?: 0L
        val item = clip.getItemAt(0)
        val uri = item.uri
        // 自分が貼り付けのために入れ直した写し: 履歴には足さない
        if (uri != null && uri.authority == "$packageName.clips") {
            lastClipStamp = stamp
            return
        }
        // パスワードなど、コピーした側が機密の印を付けたもの (Android 13 から): 履歴に入れず、中身も帯に出さない
        if (desc?.extras?.getBoolean(EXTRA_SENSITIVE) == true) {
            if (stamp != lastClipStamp) { lastClipStamp = stamp; freshClip = null; render() }
            return
        }
        // 画像・動画・ファイル: 写しを取ってから履歴と帯に出す (読む権限はクリップボードを読んだ今だけなので、すぐに)
        val mime = desc?.takeIf { it.mimeTypeCount > 0 }?.getMimeType(0)
        if (uri != null && uri.scheme == "content" && mime != null && !mime.startsWith("text/")) {
            if (stamp == lastClipStamp && stamp != 0L) return
            lastClipStamp = stamp
            clipWorker.execute {
                val c = runCatching { clipStore.addMedia(contentResolver, uri, mime) }.getOrNull()
                main.post {
                    if (c != null) freshClip = c
                    render()
                }
            }
            return
        }
        val t = runCatching { item.coerceToText(this)?.toString() }.getOrNull()
        if (t.isNullOrEmpty() || (t == lastClip && stamp == lastClipStamp)) return
        lastClip = t
        lastClipStamp = stamp
        freshClip = clipStore.addText(t)
        render()
    }

    /** 履歴の見本 (小さい絵)。画像・動画だけ */
    override fun clipThumb(c: ClipStore.Clip): android.graphics.Bitmap? {
        if (c.kind == 0) return null
        thumbs.get(c.id)?.let { return it }
        val f = clipStore.thumbOf(c) ?: return null
        return android.graphics.BitmapFactory.decodeFile(f.absolutePath)?.also { thumbs.put(c.id, it) }
    }

    /** 長押しで出す大きな見本 (画像は大きめに読み直す。動画は 1 コマ) */
    override fun clipPreview(c: ClipStore.Clip): android.graphics.Bitmap? =
        if (c.kind == 1) clipStore.fileOf(c)?.let { ClipStore.decodeSampled(it, 1080) } ?: clipThumb(c) else clipThumb(c)

    override fun pasteClip(c: ClipStore.Clip) {
        if (c.kind == 0) paste(c.text) else pasteMedia(c)
    }

    override fun toggleClipPin(c: ClipStore.Clip) {
        clipStore.togglePin(c.id)
        menu?.invalidate()
    }

    override fun removeClip(c: ClipStore.Clip) {
        clipStore.remove(c.id)
        if (freshClip?.id == c.id) freshClip = null
        menu?.invalidate()
    }

    override fun clearClips() {
        clipStore.clear(all = false)
        if (freshClip?.pinned != true) freshClip = null
        menu?.invalidate()
    }

    /**
     * 画像・動画を貼る: 入力欄が受け取れる種類なら、写しをそのまま渡す (commitContent。チャットの画像など)。
     * 受け取れない欄では、写しをクリップボードに入れ直して、アプリに貼り付けを頼む (アプリが受け取れれば入る)
     */
    private fun pasteMedia(c: ClipStore.Clip) {
        val f = clipStore.fileOf(c) ?: return
        input.commitShown()
        val uri = android.net.Uri.parse("content://$packageName.clips/${f.name}")
        val label = c.name.ifEmpty { if (c.kind == 1) "画像" else if (c.kind == 2) "動画" else "ファイル" }
        val desc = ClipDescription(label, arrayOf(c.mime))
        val accepts = currentInputEditorInfo?.contentMimeTypes.orEmpty().any { ClipDescription.compareMimeTypes(c.mime, it) }
        val ok = accepts && currentInputConnection?.commitContent(InputContentInfo(uri, desc), InputConnection.INPUT_CONTENT_GRANT_READ_URI_PERMISSION, null) == true
        if (!ok) {
            runCatching { clipboard?.setPrimaryClip(ClipData(desc, ClipData.Item(uri))) }
            val pasted = currentInputConnection?.performContextMenuAction(android.R.id.paste) == true
            if (!pasted) android.widget.Toast.makeText(this, "クリップボードに入れました。入力欄の長押しから貼り付けてください", android.widget.Toast.LENGTH_SHORT).show()
        }
        freshClip = null
        closeMenu()
    }

    // ---------------------------------------------------------------- MenuView.Host
    override val oneHanded get() = if (settings.floating) "off" else settings.oneHanded
    override val floating get() = settings.floating
    override val themeLabel get() = listOf("端末", "ライト", "ダーク")[settings.theme.coerceIn(0, 2)]
    override val clipHistory: List<ClipStore.Clip> get() = clipStore.list()

    private fun rebuild() {
        input.subMode = InputHandler.SubMode.KANA
        setInputView(onCreateInputView())
    }

    override fun toggleOneHanded(side: String) {
        settings.oneHanded = if (settings.oneHanded == side && !settings.floating) "off" else side
        settings.floating = false
        rebuild()
    }

    override fun toggleFloating() {
        settings.floating = !settings.floating
        rebuild()
    }

    override val canSplit get() = resources.configuration.screenWidthDp >= SplitKeys.MIN_DP
    override val split get() = SplitKeys.on(this, settings)
    override fun toggleSplit() = with(SplitKeys) {
        settings.splitMode = if (split) 2 else 1
        settings.oneHanded = "off"
        settings.floating = false
        rebuild()
    }

    override fun cycleTheme() {
        settings.theme = (settings.theme + 1) % 3
        setInputView(onCreateInputView())   // メニューを開いたまま色だけ変える
    }

    override fun openApp(section: String?) {
        closeMenu()
        startActivity(Intent(this, MainActivity::class.java).apply {
            addFlags(OPEN_FLAGS)
            if (section != null) putExtra("section", section)
        })
    }

    override fun showImePicker() {
        (getSystemService(INPUT_METHOD_SERVICE) as InputMethodManager).showInputMethodPicker()
    }

    private fun paste(text: String) {
        input.commitShown()   // 入力中の残りがあれば、見えている形で先に確定する (貼り付けが読みを置き換えないように)
        input.insertText(text, raw = true)
        freshClip = null
        closeMenu()
    }

    /**
     * 候補の帯の「貼り付け」(新しいコピーを読めなかったときに出す): 入力欄のアプリに貼り付けを頼む (長押しメニューの
     * 「貼り付け」と同じ)。アプリ自身がクリップボードを読むので、キーボードがクリップボードを読めないとき
     * (端末の設定や機種によって止められることがある) でも貼り付けられる。頼めない入力欄では、読めればキーボードから入れる
     */
    private fun hasMic() = checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED

    /** マイクを押した: 権限が無ければ設定の画面で求める。あれば録音の開始・停止 */
    private fun onMic() {
        if (!hasMic()) {
            startActivity(Intent(this, MainActivity::class.java).putExtra("section", "mic").addFlags(OPEN_FLAGS))
            return
        }
        if (voice?.state == VoiceEngine.State.RECORDING) { voice?.toggle(); return }
        voiceCands = emptyList()
        voiceShowing = true
        voice?.prepare { voiceLearn?.reload(settings.voiceLearn) }   // 設定と記録を読み直して、聞き間違いの癖をエンジンに当てる (部品を開いた後)
        voice?.toggle()
        syncVoicePanel()
        render()
    }

    /** 声の画面を録音・変換の状態に合わせる (結果は onResult が出す) */
    private fun syncVoicePanel() {
        val p = voicePanel ?: return
        when (voice?.state) {
            VoiceEngine.State.RECORDING -> p.showRecording()
            VoiceEngine.State.BUSY -> p.showBusy("変換中…")
            VoiceEngine.State.LOADING -> p.showBusy("準備中… (初回は数十秒かかります)")
            else -> {}
        }
    }

    override fun voiceStop() {
        if (voice?.state == VoiceEngine.State.RECORDING) voice?.toggle()
    }

    override fun voiceCancel() {
        voice?.cancel()
        voiceCands = emptyList()
        voiceShowing = false
        render()
    }

    override fun voiceCommit(text: String) {
        currentInputConnection?.commitText(text, 1)
        voiceCands = emptyList()
        voiceShowing = false
        render()
    }

    private fun pasteFromClipboard() {
        input.commitShown()   // 入力中の残りは先に確定する (paste と同じ)
        // アプリが貼り付けた字は、取消キーで戻せるように後から記録する (記録していなくて戻せなかった。ユーザー 2026-11-03)
        input.expectAppPaste()
        val ok = currentInputConnection?.performContextMenuAction(android.R.id.paste) == true
        if (!ok) {
            val t = runCatching { clipboard?.primaryClip?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.coerceToText(this)?.toString() }
                .getOrNull()
            if (!t.isNullOrEmpty()) input.insertText(t, raw = true)
        }
        freshClip = null
        render()
    }

    override fun closeMenu() {
        input.subMode = InputHandler.SubMode.KANA
        render()
    }

    /** 貼り付けのチップ: 「貼り付け」の字の代わりに印を出し、その後ろにコピーした文 (場所を取らないように) */
    private fun pasteIcon(v: TextView, preview: String) {
        v.setCompoundDrawablesRelativeWithIntrinsicBounds(
            getDrawable(R.drawable.ic_paste)?.mutate()?.apply { setTint(theme.getValue("accent")) }, null, null, null)
        if (preview.isNotEmpty()) v.compoundDrawablePadding = (6 * resources.displayMetrics.density).toInt()
        v.contentDescription = "貼り付け $preview".trim()   // 読み上げ用
    }

    // ---------------------------------------------------------------- InputHandler.Host
    override fun post(r: () -> Unit) {
        main.post(r)
    }

    override fun postDelayed(ms: Long, r: () -> Unit) {
        main.postDelayed(r, ms)
    }

    override fun learningChanged() = syncUserWords()

    override fun saveUnknownWords() {
        UnknownWordsStore.get(this).scheduleSave()
    }

    override fun saveUnknownWordsNow() {
        UnknownWordsStore.get(this).saveNow()
    }

    override fun toast(message: String) {
        android.widget.Toast.makeText(this, message, android.widget.Toast.LENGTH_SHORT).show()
    }

    /**
     * 提案が無いときの提案の行。提案を分けて出す設定では場所を空けたまま (INVISIBLE) にする:
     * 出し入れでキーボードの高さが変わると、打っている最中にキーが上下してフリックが暴発した (ユーザー 2026-10-09)
     */
    private fun suggHidden(): Int = if (settings.separateSuggest) View.INVISIBLE else View.GONE

    private fun showSuggestions() {
        val box = suggBox ?: return
        val row = suggRow ?: return
        val sg = input.suggestions
        if (sg.isEmpty() || input.inputState != InputHandler.InputState.COMPOSING) { box.visibility = suggHidden(); return }
        val dp = resources.displayMetrics.density
        val accent = theme.getValue("accent")
        row.removeAllViews()
        row.addView(TextView(this).apply {
            text = "提案"
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            setTextColor(accent)
            setPadding((8 * dp).toInt(), 0, (6 * dp).toInt(), 0)
        })
        val top = input.candidates.firstOrNull() ?: ""
        for ((i, s) in sg.withIndex()) {
            val shown = when {
                s.first == 1 -> "$top→${s.second}"
                s.first == 6 && s.second.startsWith(top) -> s.second.substring(top.length)
                else -> s.second
            }
            row.addView(TextView(this).apply {
                text = shown
                typeface = JpFont.get(context)
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
                setTextColor(accent)
                setPadding((10 * dp).toInt(), (2 * dp).toInt(), (10 * dp).toInt(), (2 * dp).toInt())
                background = android.graphics.drawable.GradientDrawable().apply {
                    cornerRadius = 12 * dp
                    setStroke((1 * dp).toInt().coerceAtLeast(1), accent)
                }
                setOnClickListener {
                    tick()
                    input.commitSuggestion(i)
                    render()
                }
            }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { marginEnd = (6 * dp).toInt() })
        }
        // 打ち間違いの直しは入力中の文字に近い左、日付・絵文字などは右に寄せる
        row.gravity = Gravity.CENTER_VERTICAL or (if (sg.first().first == 1) Gravity.START else Gravity.END)
        (row.layoutParams as? FrameLayout.LayoutParams)?.let { it.width = ViewGroup.LayoutParams.MATCH_PARENT; row.layoutParams = it }
        box.visibility = View.VISIBLE
        // 右から引き出すように出る
        box.translationX = box.width.takeIf { it > 0 }?.toFloat() ?: (200 * dp)
        box.alpha = 0f
        box.animate().translationX(0f).alpha(1f).setDuration(220).start()
    }

    private fun pendingButton(label: String, primary: Boolean, onClick: () -> Unit): TextView {
        val dp = resources.displayMetrics.density
        return TextView(this).apply {
            text = label
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(theme.getValue(if (primary) "onAccent" else "textPrimary"))
            gravity = Gravity.CENTER
            setPadding((12 * dp).toInt(), 0, (12 * dp).toInt(), 0)
            background = android.graphics.drawable.GradientDrawable().apply {
                cornerRadius = 16 * dp
                setColor(theme.getValue(if (primary) "accent" else "candidateBg"))
                if (!primary) setStroke((1 * dp).toInt().coerceAtLeast(1), theme.getValue("textSecondary"))
            }
            setOnClickListener {
                tick()
                onClick()
            }
        }
    }

    private fun renderPendingConfirm(b: LinearLayout, p: UnknownWordLearner.PendingProposal) {
        val dp = resources.displayMetrics.density
        b.removeAllViews()
        b.addView(TextView(this).apply {
            text = "新語追加"
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setTextColor(theme.getValue("accent"))
            gravity = Gravity.CENTER_VERTICAL
            setPadding((8 * dp).toInt(), 0, (4 * dp).toInt(), 0)
        }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (44 * dp).toInt()))
        b.addView(TextView(this).apply {
            text = inferredNotice(p.surface, p.reading)
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setTextColor(theme.getValue("textPrimary"))
            maxLines = 2
            setSingleLine(false)
            ellipsize = null
            setMaxWidth((resources.displayMetrics.widthPixels * 0.8f).toInt())
            gravity = Gravity.CENTER_VERTICAL
            setPadding((8 * dp).toInt(), 0, (8 * dp).toInt(), 0)
        }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (44 * dp).toInt()))
        fun addButton(label: String, primary: Boolean, onClick: () -> Unit) {
            val lp = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (32 * dp).toInt()).apply {
                gravity = Gravity.CENTER_VERTICAL
                marginEnd = (6 * dp).toInt()
            }
            b.addView(pendingButton(label, primary, onClick), lp)
        }
        addButton("キャンセル", false) { input.cancelPendingInferred() }
        addButton("追加", true) { input.confirmPendingInferred() }
        addButton("編集", false) { input.beginPendingInferredEdit() }
        suggBox?.visibility = View.GONE
        scroll?.scrollTo(0, 0)
    }

    private fun pendingField(label: String, value: String, target: String): TextView {
        val dp = resources.displayMetrics.density
        val selected = input.pendingEditTarget == target
        return TextView(this).apply {
            text = if (value.isEmpty()) label else value
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 15f)
            setTextColor(theme.getValue(if (selected) "accent" else "textPrimary"))
            maxLines = 1
            gravity = Gravity.CENTER_VERTICAL
            setPadding((10 * dp).toInt(), 0, (10 * dp).toInt(), 0)
            background = android.graphics.drawable.GradientDrawable().apply {
                cornerRadius = 10 * dp
                setColor(theme.getValue("candidateBg"))
                val stroke = ((if (selected) 2 else 1) * dp).toInt().coerceAtLeast(1)
                setStroke(stroke, theme.getValue(if (selected) "accent" else "textSecondary"))
            }
            setOnClickListener {
                tick()
                input.selectPendingEditTarget(target)
            }
        }
    }

    private fun renderPendingEdit(b: LinearLayout) {
        val dp = resources.displayMetrics.density
        b.removeAllViews()
        b.addView(TextView(this).apply {
            text = "新語追加"
            typeface = JpFont.get(context)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 13f)
            setTextColor(theme.getValue("accent"))
            gravity = Gravity.CENTER_VERTICAL
            setPadding((8 * dp).toInt(), 0, (4 * dp).toInt(), 0)
        }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (44 * dp).toInt()))
        fun addField(label: String, value: String, target: String, widthDp: Int) {
            val lp = LinearLayout.LayoutParams((widthDp * dp).toInt(), (34 * dp).toInt()).apply {
                gravity = Gravity.CENTER_VERTICAL
                marginEnd = (6 * dp).toInt()
            }
            b.addView(pendingField(label, value, target), lp)
        }
        addField("読み", input.pendingEditReading, "reading", 96)
        addField("単語", input.pendingEditSurface, "surface", 120)
        fun addButton(label: String, primary: Boolean, onClick: () -> Unit) {
            val lp = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (32 * dp).toInt()).apply {
                gravity = Gravity.CENTER_VERTICAL
                marginEnd = (6 * dp).toInt()
            }
            b.addView(pendingButton(label, primary, onClick), lp)
        }
        addButton("キャンセル", false) { input.cancelPendingInferred() }
        addButton("追加", true) { input.confirmPendingInferredEdit() }
        suggBox?.visibility = View.GONE
        scroll?.scrollTo(0, 0)
    }

    /** ⚙ の場所に出す物: 打っている間は一覧を開く印 (全部の候補が見えていれば何も出さない)、ほかは ⚙ */
    private fun syncArrow(more: Boolean) {
        val typing = input.inputState != InputHandler.InputState.IDLE
        gearSlot?.visibility = if (typing) View.GONE else View.VISIBLE
        arrowSlot?.visibility = if (!typing) View.GONE else if (more) View.VISIBLE else View.INVISIBLE
    }

    private fun closeCandList() {
        if (candList?.isOpen != true) return
        candList?.close()
        render()
    }

    // 開いたまま隠れると、「戻る」を受け取る登録が残ってしまう
    override fun onWindowHidden() {
        candList?.close()
        super.onWindowHidden()
    }

    // 戻る: キーボードではなく一覧だけ閉じる。閉じるのは離したとき (押したときに閉じると、離したときの分でキーボードまで閉じる)
    override fun onKeyDown(keyCode: Int, event: android.view.KeyEvent?): Boolean =
        (keyCode == android.view.KeyEvent.KEYCODE_BACK && candList?.isOpen == true) || super.onKeyDown(keyCode, event)

    override fun onKeyUp(keyCode: Int, event: android.view.KeyEvent?): Boolean {
        if (keyCode != android.view.KeyEvent.KEYCODE_BACK || candList?.isOpen != true) return super.onKeyUp(keyCode, event)
        closeCandList()
        return true
    }

    override fun render() {
        if (input.inputState == InputHandler.InputState.IDLE) {
            candList?.close()
            syncArrow(false)
        }
        val list = candList?.takeIf { it.isOpen }   // 開いている間は、帯の代わりに一覧に並べる
        val b = list?.row ?: bar ?: return
        val sub = input.subMode
        // 記号の一覧を開いた時だけ「最近使った記号」の並びを決め直す (HarmonyOS 版 SymbolView.aboutToAppear と同じ)
        if (sub == InputHandler.SubMode.SYMBOL && lastSub != InputHandler.SubMode.SYMBOL) recent.snapshot()
        lastSub = sub
        val layout = if (input.inputMode == InputHandler.InputMode.HIRAGANA) settings.kanaLayout else settings.alphaLayout
        val shown: View? = when (sub) {
            InputHandler.SubMode.MENU -> menu
            InputHandler.SubMode.SYMBOL, InputHandler.SubMode.EMOJI -> palette
            InputHandler.SubMode.KANA -> when (layout) {
                "QWERTY" -> qwerty
                "GODAN" -> godan
                else -> flick
            }
            else -> flick
        }
        val shownV: View? = if (voiceShowing) voicePanel else shown
        voicePanel?.visibility = if (voiceShowing) View.VISIBLE else View.GONE
        godan?.mirror = settings.godanMirror   // 設定の変更を毎回読む (キーボードを作り直さなくても効くように)
        for (v in listOf(flick, qwerty, godan, palette, menu)) {
            v?.visibility = if (v === shownV) View.VISIBLE else if (v === flick) View.INVISIBLE else View.GONE
            if (v === shownV) v?.invalidate()
        }

        // 自動入力の候補は、何も打っていないときだけ出す (打ち始めたら変換の候補)
        val filling = fill?.any == true && input.inputState == InputHandler.InputState.IDLE && !input.pendingEditActive && !voiceShowing
        fillStrip?.visibility = if (filling) View.VISIBLE else View.GONE
        scroll?.visibility = if (filling) View.GONE else View.VISIBLE

        val pending = input.pendingInferred
        if (pending != null && !input.pendingEditActive && input.inputState == InputHandler.InputState.IDLE) {
            renderPendingConfirm(b, pending)
            return
        }
        if (input.pendingEditActive && input.inputState == InputHandler.InputState.IDLE) {
            renderPendingEdit(b)
            return
        }

        // 候補の帯: 入力中は変換の候補。そうでなければ貼り付け (新しいコピー) と、確定の後の絵文字
        val dp = resources.displayMetrics.density
        val inBunsetsu = input.inputState == InputHandler.InputState.BUNSETSU
        val sel = if (input.inputState == InputHandler.InputState.SELECTING || inBunsetsu) input.selectedCandidateIndex else -1

        val chips = ArrayList<Pair<String, () -> Unit>>()
        var micAt = -1
        val suggAt = HashSet<Int>()   // 提案のチップ (強調色に ✦)
        if (input.inputState != InputHandler.InputState.IDLE) {
            for ((i, s) in input.candidates.withIndex()) chips.add((if (s == input.typoTop) "“$s”" else s) to { input.commitCandidate(i) })
            // 提案は別の行をやめて候補の帯に強調色で。候補と交互に 1 つずつ (2 位の後ろから): ひと固めにすると惜しい 2 位以降が
            // 遠くなった (HarmonyOS 版と同じ。ユーザー 2026-10-14)
            if (input.inputState == InputHandler.InputState.COMPOSING && chips.isNotEmpty()) {
                val frontCount = input.suggestionExtraFrom.coerceIn(0, input.suggestions.size)
                for (j in 0 until frontCount) {
                    val at = 2 + 2 * j
                    if (at > chips.size) break
                    val g = input.suggestions[j]
                    // 地味に (2026-10-14): 打ち間違いの直しは “ ” で囲んだ普通の字、ほかは強調色の字だけ (枠なし)
                    val shown = if (g.first == 1) "“${g.second}”" else g.second
                    chips.add(at, shown to { input.commitSuggestion(j) })
                    suggAt.add(at)
                }
                val extraFrom = frontCount
                val extraAfter = input.suggestionExtraAfter
                if (extraFrom < input.suggestions.size && extraAfter > 0) {
                    val k = extraAfter.coerceAtMost(input.candidates.size)
                    var cnt = 0
                    var pos = chips.size
                    for (i in chips.indices) {
                        if (i !in suggAt) {
                            cnt++
                            if (cnt == k) { pos = i + 1; break }
                        }
                    }
                    val extraCount = input.suggestions.size - extraFrom
                    for (offset in 0 until extraCount) {
                        val j = extraFrom + offset
                        val g = input.suggestions[j]
                        val shown = if (g.first == 1) "“${g.second}”" else g.second
                        chips.add(pos + offset, shown to { input.commitSuggestion(j) })
                    }
                    val shifted = HashSet<Int>()
                    for (x in suggAt) shifted.add(if (x >= pos) x + extraCount else x)
                    for (offset in 0 until extraCount) shifted.add(pos + offset)
                    suggAt.clear()
                    suggAt.addAll(shifted)
                }
            }
        } else {
            // 声の入力: 左端にマイク (録音中は止めるボタン)。結果の文はその後ろに並べる。設定で右端にも (issue #93)
            if (settings.voiceEnabled && !settings.micRight) {
                val label = when (voice?.state) {
                    VoiceEngine.State.RECORDING -> "止める"
                    VoiceEngine.State.BUSY -> "変換中…"
                    VoiceEngine.State.LOADING -> "準備中…"
                    else -> MIC_MARK
                }
                chips.add(label to { onMic() })
                micAt = chips.size - 1
            }
            freshClip?.let { c ->
                val preview = when (c.kind) {
                    0 -> c.text.replace('\n', ' ').let { if (it.length > 14) it.take(14) + "…" else it }
                    1 -> "画像"
                    2 -> "動画"
                    else -> c.name.ifEmpty { "ファイル" }.let { if (it.length > 14) it.take(14) + "…" else it }
                }
                chips.add(CLIP_PREFIX + preview to { pasteClip(c) })
            }
            for ((i, s) in input.predictions.withIndex()) chips.add(s to { input.commitPrediction(i) })
            // 新しいコピーのチップが無いときも、帯の端にいつも「貼り付け」を置く (中身を読めない端末でも、ここから貼り付けられる)
            if (freshClip == null) chips.add(CLIP_PREFIX to { pasteFromClipboard() })
        }
        // 右端のマイク: 帯の中ではなく ⚙ の左に固定して置く (帯に入れると候補の後ろに付いて右端にならない)
        micSlot?.let { m ->
            val on = input.inputState == InputHandler.InputState.IDLE && settings.voiceEnabled && settings.micRight
            m.visibility = if (on) View.VISIBLE else View.GONE
            if (on) {
                val label = when (voice?.state) {
                    VoiceEngine.State.RECORDING -> "止める"
                    VoiceEngine.State.BUSY -> "変換中…"
                    VoiceEngine.State.LOADING -> "準備中…"
                    else -> ""
                }
                m.text = label
                m.setCompoundDrawablesRelativeWithIntrinsicBounds(
                    if (label.isEmpty()) getDrawable(R.drawable.ic_mic)?.mutate()?.apply { setTint(theme.getValue("accent")) } else null, null, null, null)
            }
        }
        b.removeAllViews()
        val predTo = chips.size - (if (freshClip == null) 1 else 0)   // 何も打っていないときの予測の終わり (後ろに「貼り付け」が付くことがある)
        // 候補のチップ (提案を除く) が何番目の候補か。長押しの「候補から削除」用 (HarmonyOS 版と同じ)
        val candAt = HashMap<Int, Int>()
        if (input.inputState != InputHandler.InputState.IDLE) {
            var k = 0
            for (i in chips.indices) if (i !in suggAt) candAt[i] = k++
        }
        for ((i, c) in chips.withIndex()) {
            val candIndex = candAt[i]
            val surface = if (candIndex != null) input.candidates.getOrNull(candIndex) else null
            val tv = TextView(this).apply {
                text = if (c.first == MIC_MARK) "" else c.first.removePrefix(CLIP_PREFIX)
                if (c.first.startsWith(CLIP_PREFIX)) pasteIcon(this, c.first.removePrefix(CLIP_PREFIX))
                if (c.first == MIC_MARK) setCompoundDrawablesRelativeWithIntrinsicBounds(
                    getDrawable(R.drawable.ic_mic)?.mutate()?.apply { setTint(theme.getValue("accent")) }, null, null, null)
                typeface = JpFont.get(context)
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 18f)
                setTextColor(theme.getValue(if (i == sel) "onAccent" else if (i == micAt) "accent" else "textPrimary"))
                val isQuasi = surface != null && input.quasiCandidates.contains(surface)
                if (isQuasi) {
                    val bg = android.graphics.drawable.GradientDrawable().apply {
                        cornerRadius = 18 * dp
                        setColor(theme.getValue(if (i == sel) "accent" else "candidateBg"))
                        setStroke((1 * dp).toInt().coerceAtLeast(1), theme.getValue("textSecondary"), 2 * dp, 2 * dp)
                    }
                    background = bg
                } else if (i == sel) {
                    setBackgroundColor(theme.getValue("accent"))
                } else if (i in suggAt) {
                    // 提案は青枠を残す (消すと余計に浮いた。ユーザー 2026-10-14)
                    background = android.graphics.drawable.InsetDrawable(android.graphics.drawable.GradientDrawable().apply {
                        cornerRadius = 18 * dp
                        setStroke((1 * dp).toInt().coerceAtLeast(1), theme.getValue("accent"))
                    }, 0, (6 * dp).toInt(), 0, (6 * dp).toInt())
                }
                if (surface != null && input.inferredCandidates.contains(surface)) {
                    val dotPx = (5 * dp).toInt().coerceAtLeast(1)
                    val dot = android.graphics.drawable.GradientDrawable().apply {
                        shape = android.graphics.drawable.GradientDrawable.OVAL
                        setColor(theme.getValue(if (i == sel) "onAccent" else "accent"))
                        setBounds(0, 0, dotPx, dotPx)
                    }
                    setCompoundDrawablesRelative(dot, null, null, null)
                    compoundDrawablePadding = (4 * dp).toInt()
                }
                setPadding((12 * dp).toInt(), 0, (12 * dp).toInt(), 0)
                gravity = if (list != null) Gravity.CENTER else Gravity.CENTER_VERTICAL
                maxLines = 1
                ellipsize = android.text.TextUtils.TruncateAt.END   // 幅より長い候補 (折り返しの帯と一覧)
                if (input.inputState != InputHandler.InputState.IDLE || i in predTo - input.predictions.size until predTo) tag = CandRow.WORD
                setOnClickListener {
                    tick()
                    candList?.close()
                    c.second()
                }
                candIndex?.let { ci ->
                    val cand = input.candidates.getOrNull(ci) ?: return@let
                    setOnLongClickListener { v ->
                        tick()
                        android.widget.PopupMenu(this@KkcIme, v).apply {
                            menu.add("「$cand」を候補から削除")
                            setOnMenuItemClickListener {
                                val removed = input.suppressCandidate(ci, cand, this@KkcIme)
                                if (removed.isNotEmpty()) android.widget.Toast.makeText(this@KkcIme,
                                    "「$removed」を候補から削除しました (設定の「削除した候補」から戻せます)", android.widget.Toast.LENGTH_SHORT).show()
                                render()
                                true
                            }
                        }.show()
                        true
                    }
                }
            }
            b.addView(tv, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, (44 * dp).toInt()))
        }
        suggBox?.visibility = View.GONE   // 提案の行は使わない (候補の帯に入れた)
        // 選んでいる候補が見えるように
        if (sel >= 0) b.post {
            b.getChildAt(sel)?.let {
                when (val sv = list?.scroll ?: scroll) {
                    is android.widget.ScrollView -> sv.smoothScrollTo(0, it.top)
                    is HorizontalScrollView -> sv.smoothScrollTo(maxOf(0, it.left - (40 * dp).toInt()), 0)
                    else -> {}
                }
            }
        }
        else if (list == null) scroll?.scrollTo(0, 0)
    }
}
