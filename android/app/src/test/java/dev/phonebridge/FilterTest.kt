package dev.phonebridge

import org.junit.Assert.*
import org.junit.Before
import org.junit.Test
import kotlin.math.abs

class FilterTest {
    @Before fun reset() { Settings.rnnoise = false; Settings.hpf = false; Settings.gate = false; Settings.agc = false }
    private fun frame(f: (Int) -> Int) = ShortArray(480) { f(it).toShort() }

    @Test fun passthroughWhenAllFiltersOff() {
        val s = frame { it * 10 }; val c = s.copyOf()
        FilterChain().process(s); assertArrayEquals(c, s)
    }

    @Test fun highPassRemovesDcOffset() {
        Settings.hpf = true
        val chain = FilterChain(); var s = frame { 5000 }
        repeat(200) { s = frame { 5000 }; chain.process(s) }
        assertTrue(abs(s.last().toInt()) < 50)
    }

    @Test fun gateSilencesQuietNoise() {
        Settings.gate = true
        val chain = FilterChain(); var s = frame { 0 }
        repeat(60) { s = frame { if (it % 2 == 0) 20 else -20 }; chain.process(s) }
        assertTrue(s.all { abs(it.toInt()) < 2 })
    }

    @Test fun agcBoostsQuietSignal() {
        Settings.agc = true
        val chain = FilterChain(); var s = frame { 0 }
        repeat(400) { s = frame { if (it % 2 == 0) 500 else -500 }; chain.process(s) }
        assertTrue(s.maxOf { abs(it.toInt()) } > 2500)
    }
}
