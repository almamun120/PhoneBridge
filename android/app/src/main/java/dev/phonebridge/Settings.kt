package dev.phonebridge

import android.content.Context
import java.security.SecureRandom

/** Live-toggleable options, persisted. Read from audio thread, so plain @Volatile fields. */
object Settings {
    @Volatile var rnnoise = true
    @Volatile var hpf = true
    @Volatile var gate = false
    @Volatile var agc = false
    @Volatile var aec = false      // phone-side acoustic echo canceller (applies when the mic (re)starts)
    @Volatile var mic = true
    @Volatile var spk = true
    @Volatile var video = true
    @Volatile var front = false
    @Volatile var profile = 2      // 0=640x360, 1=960x540, 2=1280x720, 3=1920x1080
    @Volatile var fps = 30
    @Volatile var token = ""       // pairing code the PC must present

    fun newToken(): String {
        val a = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"; val r = SecureRandom()
        return (1..8).map { a[r.nextInt(a.length)] }.joinToString("")
    }

    fun load(c: Context) {
        val p = c.getSharedPreferences("s", Context.MODE_PRIVATE)
        rnnoise = p.getBoolean("rnnoise", true); hpf = p.getBoolean("hpf", true)
        gate = p.getBoolean("gate", false); agc = p.getBoolean("agc", false); aec = p.getBoolean("aec", false)
        mic = p.getBoolean("mic", true); spk = p.getBoolean("spk", true)
        video = p.getBoolean("video", true); front = p.getBoolean("front", false)
        profile = p.getInt("profile", 2); fps = p.getInt("fps", 30)
        token = p.getString("token", null) ?: newToken().also { p.edit().putString("token", it).apply() }
    }

    fun regenToken(c: Context) {
        token = newToken(); c.getSharedPreferences("s", Context.MODE_PRIVATE).edit().putString("token", token).apply()
    }

    fun get(key: String) = when (key) {
        "rnnoise" -> rnnoise; "hpf" -> hpf; "gate" -> gate; "agc" -> agc; "aec" -> aec
        "mic" -> mic; "spk" -> spk; "video" -> video; "front" -> front; else -> false
    }

    fun setInt(c: Context, key: String, v: Int) {
        when (key) { "profile" -> profile = v.coerceIn(0, 3); "fps" -> fps = if (v <= 15) 15 else 30; else -> return }
        c.getSharedPreferences("s", Context.MODE_PRIVATE).edit().putInt(key, v).apply()
    }

    fun set(c: Context, key: String, v: Boolean) {
        when (key) {
            "rnnoise" -> rnnoise = v; "hpf" -> hpf = v; "gate" -> gate = v; "agc" -> agc = v; "aec" -> aec = v
            "mic" -> mic = v; "spk" -> spk = v; "video" -> video = v; "front" -> front = v
            else -> return
        }
        c.getSharedPreferences("s", Context.MODE_PRIVATE).edit().putBoolean(key, v).apply()
    }
}

object Status { @Volatile var connected = false }
