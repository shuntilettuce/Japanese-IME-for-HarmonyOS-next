package com.shunti.japaneseime

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SettingsPagesTest {
    /** どの部品の置き場所も、ちょうど 1 つのページにある (入れ忘れると、その設定が画面から消える) */
    @Test
    fun everyPartIsOnOnePage() {
        assertEquals(Part.values().toList(), Page.values().flatMap { it.parts.toList() }.sorted())
    }

    @Test
    fun panes() {
        assertFalse(SettingsPages.twoPane(411))
        assertTrue(SettingsPages.twoPane(691))
        assertEquals(276, SettingsPages.listWidth(691))
        assertEquals(340, SettingsPages.listWidth(1280))
    }
}
