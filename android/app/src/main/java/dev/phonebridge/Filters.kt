package dev.phonebridge

import kotlin.math.sqrt

object RnNoise {
    init { System.loadLibrary("rnnoise_jni") }
    @JvmStatic external fun create(): Long
    @JvmStatic external fun destroy(h: Long)
    @JvmStatic external fun process(h: Long, s: ShortArray)
}

/** 480-sample (10 ms @48k mono) frames. Order: high-pass -> RNNoise -> gate -> AGC. Each stage has an on/off switch. */
class FilterChain {
    private var rn = 0L
    private var px = 0f
    private var py = 0f
    private var gateG = 1f
    private var gain = 1f

    fun process(s: ShortArray) {
        if (Settings.hpf) {
            for (i in s.indices) {
                val x = s[i].toFloat()
                val y = 0.987f * (py + x - px)
                px = x; py = y
                s[i] = y.coerceIn(-32768f, 32767f).toInt().toShort()
            }
        }
        if (Settings.rnnoise) {
            if (rn == 0L) rn = RnNoise.create()
            RnNoise.process(rn, s)
        }
        var sum = 0.0
        for (v in s) sum += v.toDouble() * v
        val rms = sqrt(sum / s.size).toFloat()
        if (Settings.gate) gateG += ((if (rms < 150f) 0f else 1f) - gateG) * 0.2f else gateG = 1f
        if (Settings.agc) {
            if (rms > 50f) gain += ((3000f / rms).coerceIn(0.5f, 8f) - gain) * 0.02f
        } else gain = 1f
        val g = gateG * gain
        if (g != 1f) for (i in s.indices) s[i] = (s[i] * g).coerceIn(-32768f, 32767f).toInt().toShort()
    }

    fun release() { if (rn != 0L) { RnNoise.destroy(rn); rn = 0L } }
}
