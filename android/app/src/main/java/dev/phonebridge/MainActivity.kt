package dev.phonebridge

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.PowerManager
import android.provider.Settings as AS
import android.view.View
import android.widget.*

class MainActivity : Activity() {
    private val ui = Handler(Looper.getMainLooper())
    private lateinit var status: TextView
    private lateinit var code: TextView
    private val tick = object : Runnable {
        override fun run() {
            status.text = if (Status.connected) "● Connected to PC" else "○ Waiting for PC"
            ui.postDelayed(this, 1000)
        }
    }

    override fun onCreate(b: Bundle?) {
        super.onCreate(b)
        Settings.load(this)
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(48, 96, 48, 48) }
        fun sw(label: String, key: String) = root.addView(Switch(this).apply {
            text = label; isChecked = Settings.get(key); textSize = 17f
            setOnCheckedChangeListener { _, c -> Settings.set(this@MainActivity, key, c) }
        })
        fun spin(label: String, items: List<String>, sel: Int, onSel: (Int) -> Unit) {
            root.addView(TextView(this).apply { text = "\n$label" })
            root.addView(Spinner(this).apply {
                adapter = ArrayAdapter(this@MainActivity, android.R.layout.simple_spinner_dropdown_item, items)
                setSelection(sel)
                onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                    override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) { onSel(pos) }
                    override fun onNothingSelected(p: AdapterView<*>?) {}
                }
            })
        }
        root.addView(TextView(this).apply { text = "PhoneBridge"; textSize = 24f })
        status = TextView(this).apply { textSize = 16f }; root.addView(status)
        code = TextView(this).apply { textSize = 20f; setTextIsSelectable(true); text = "Pairing code: ${Settings.token}" }
        root.addView(code)
        root.addView(Button(this).apply {
            text = "New pairing code"
            setOnClickListener { Settings.regenToken(this@MainActivity); code.text = "Pairing code: ${Settings.token}" }
        })
        root.addView(TextView(this).apply { text = "\nEnter this code in the PC app (Pairing code field)." })
        sw("Camera stream", "video"); sw("Front camera", "front")
        spin("Resolution (applies on next start)", listOf("360p (640x360) - lightest", "540p (960x540)", "720p (1280x720)", "1080p (1920x1080) - strong PC only"), Settings.profile) { Settings.setInt(this, "profile", it) }
        spin("Frame rate", listOf("15 fps", "30 fps"), if (Settings.fps <= 15) 0 else 1) { Settings.setInt(this, "fps", if (it == 0) 15 else 30) }
        root.addView(TextView(this).apply { text = "\n" })
        sw("Microphone", "mic"); sw("Speaker (PC audio)", "spk")
        root.addView(TextView(this).apply { text = "\nAudio filters"; textSize = 18f })
        sw("RNNoise noise suppression", "rnnoise"); sw("High-pass (100 Hz)", "hpf")
        sw("Noise gate", "gate"); sw("Auto gain (AGC)", "agc"); sw("Echo cancel (applies when mic restarts)", "aec")
        root.addView(Button(this).apply { text = "Start service"; setOnClickListener { start() } })
        root.addView(Button(this).apply {
            text = "Stop service"
            setOnClickListener { stopService(Intent(this@MainActivity, StreamService::class.java)) }
        })
        root.addView(Button(this).apply { text = "Allow unrestricted battery"; setOnClickListener { battery() } })
        setContentView(ScrollView(this).apply { addView(root) })
    }

    override fun onResume() { super.onResume(); ui.post(tick) }
    override fun onPause() { ui.removeCallbacks(tick); super.onPause() }

    private fun start() {
        val need = arrayOf(Manifest.permission.CAMERA, Manifest.permission.RECORD_AUDIO, Manifest.permission.POST_NOTIFICATIONS)
            .filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (need.isNotEmpty()) { requestPermissions(need.toTypedArray(), 1); return }
        startForegroundService(Intent(this, StreamService::class.java))
        Toast.makeText(this, "Service started", Toast.LENGTH_SHORT).show()
    }

    override fun onRequestPermissionsResult(c: Int, p: Array<out String>, r: IntArray) {
        if (r.isNotEmpty() && r.all { it == PackageManager.PERMISSION_GRANTED }) start()
    }

    private fun battery() {
        if (!getSystemService(PowerManager::class.java).isIgnoringBatteryOptimizations(packageName))
            startActivity(Intent(AS.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:$packageName")))
    }
}
