package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class KeyTextTest {
    private fun fit(w: Float, h: Float, refW: Float, refH: Float, percent: Int) =
        KeyText.scale(minOf(1f, w / refW, h / refH).coerceAtLeast(0.55f), w, h, refW, refH, percent)

    @Test
    fun hundredIsUnchanged() {
        assertEquals(1f, fit(31f, 61f, 31f, 61f, 100), 0.001f)
        assertEquals(47f / 61, fit(47f, 47f, 31f, 61f, 100), 0.001f)
    }

    /** 開いた折りたたみスマホの分割した QWERTY (47 × 47dp のキー) */
    @Test
    fun qwertyOnWideScreen() {
        assertEquals(47f / 61 * 1.3f, fit(47f, 47f, 31f, 61f, 130), 0.001f)
        assertTrue(fit(47f, 47f, 31f, 61f, 150) > 1.1f)
    }

    /** 大きくしても、真ん中の字とまわりの小さい字が重ならない。もとの大きさより小さくもならない */
    @Test
    fun staysInsideKeys() {
        for (p in 80..150 step 5) {
            assertTrue(fit(66f, 61f, 66f, 61f, p) <= 1.351f)
            assertTrue(fit(66f, 48f, 66f, 48f, p) <= 1.171f)
            assertTrue(2 * 13 * fit(31f, 61f, 31f, 61f, p) <= 36 * 1.1f - 5)   // 「記号」のキー (幅 360dp の画面)
            if (p > 100) for (w in 20..70 step 10) for (h in 25..65 step 10)
                assertTrue(fit(w.toFloat(), h.toFloat(), 31f, 61f, p) >= fit(w.toFloat(), h.toFloat(), 31f, 61f, 100) - 0.001f)
        }
    }

    /** 画面の細かさ (dp あたりの px) が違っても同じ */
    @Test
    fun density() = assertEquals(fit(47f, 47f, 31f, 61f, 150), fit(47f * 3.25f, 47f * 3.25f, 31f * 3.25f, 61f * 3.25f, 150), 0.001f)
}
