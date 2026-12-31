package com.shunti.japaneseime

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Test

class CandLayoutTest {
    @Test fun wrapsWhenFull() {
        assertEquals(listOf(0..1, 2..3), CandLayout.rows(intArrayOf(40, 60, 50, 50), 100))
        assertEquals(emptyList<IntRange>(), CandLayout.rows(intArrayOf(), 100))
    }

    @Test fun longCandidateTakesOneRow() {
        assertEquals(listOf(0..0, 1..1, 2..2), CandLayout.rows(intArrayOf(30, 120, 30), 100))
    }

    @Test fun stretchesAllButLastRow() {
        val widths = intArrayOf(30, 30, 30, 60, 20)
        val rows = CandLayout.rows(widths, 100)
        val out = CandLayout.stretch(widths, rows, 100)
        assertEquals(listOf(0..2, 3..4), rows)
        assertArrayEquals(intArrayOf(34, 33, 33, 60, 20), out)
        assertEquals(100, rows[0].sumOf { out[it] })
    }

    @Test fun tooLongCandidateIsNotShrunk() {
        assertArrayEquals(intArrayOf(120, 30), CandLayout.stretch(intArrayOf(120, 30), listOf(0..0, 1..1), 100))
    }
}
