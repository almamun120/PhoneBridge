package dev.phonebridge

import android.app.*
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.hardware.camera2.CameraManager
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import java.io.*
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import kotlin.concurrent.thread

const val PORT = 5000
private var reporterInstalled = false

/** Foreground service: listens on 127.0.0.1:5000 (reached from the PC via `adb forward`). First packet must be AUTH(token). */
class StreamService : Service() {
    private var server: ServerSocket? = null
    @Volatile private var client: Socket? = null
    @Volatile private var out: OutputStream? = null
    private val lock = Any()
    private val chain = FilterChain()
    private var video: VideoStreamer? = null
    private var mic: MicStreamer? = null
    private var spk: SpeakerPlayer? = null
    private var wake: PowerManager.WakeLock? = null

    override fun onBind(i: Intent?): IBinder? = null

    override fun onStartCommand(i: Intent?, f: Int, id: Int): Int {
        if (i?.action == "STOP") { stopSelf(); return START_NOT_STICKY }
        Settings.load(this)
        installCrashReporter()
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel("pb", "PhoneBridge", NotificationManager.IMPORTANCE_LOW))
        val stop = PendingIntent.getService(this, 0, Intent(this, StreamService::class.java).setAction("STOP"),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val n = Notification.Builder(this, "pb").setContentTitle("PhoneBridge running")
            .setContentText("Waiting for PC over USB").setSmallIcon(android.R.drawable.ic_menu_camera).setOngoing(true)
            .addAction(Notification.Action.Builder(Icon.createWithResource(this, android.R.drawable.ic_menu_close_clear_cancel), "Stop", stop).build())
            .build()
        if (Build.VERSION.SDK_INT >= 29)
            startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CAMERA or ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE)
        else startForeground(1, n)
        if (wake == null) {
            wake = getSystemService(PowerManager::class.java)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "phonebridge:svc").apply { acquire() }
        }
        if (server == null) thread { acceptLoop() }
        return START_STICKY
    }

    private fun send(type: Int, data: ByteArray, len: Int) {
        val o = out ?: return
        val h = ByteBuffer.allocate(13).order(ByteOrder.LITTLE_ENDIAN)
            .put(type.toByte()).putInt(len).putLong(System.nanoTime() / 1000).array()
        synchronized(lock) {
            try { o.write(h); o.write(data, 0, len); o.flush() }
            catch (e: IOException) { try { o.close() } catch (_: Exception) {} }
        }
    }

    private fun note(msg: String) { val b = msg.toByteArray(); send(T.CTRL, b, b.size) }

    /** A crash used to be invisible (the PC only saw "[disconnected]"). Now the stack trace is pushed to the PC log before the process dies. */
    private fun installCrashReporter() {
        if (reporterInstalled) return
        reporterInstalled = true
        val prev = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            try { note("CRASH in ${t.name}: $e | " + e.stackTrace.take(5).joinToString(" <- ")) } catch (_: Throwable) {}
            prev?.uncaughtException(t, e)
        }
    }

    private fun acceptLoop() {
        val s = try {
            ServerSocket().apply { reuseAddress = true; bind(java.net.InetSocketAddress(InetAddress.getByName("127.0.0.1"), PORT), 1) }
        } catch (e: IOException) { return }
        server = s
        while (true) {
            val c = try { s.accept() } catch (e: IOException) { break }
            try { session(c) } catch (e: Exception) { /* one bad session must not take the whole service down */ }
        }
    }

    private fun authenticate(c: Socket, inp: DataInputStream): Boolean {
        return try {
            c.soTimeout = 3000
            val type = inp.readUnsignedByte(); val len = Integer.reverseBytes(inp.readInt()); inp.readLong()
            if (len !in 0..256) return false
            val p = ByteArray(len); inp.readFully(p)
            c.soTimeout = 0
            type == T.AUTH && MessageDigest.isEqual(p, Settings.token.toByteArray())
        } catch (_: IOException) { false }
    }

    private fun session(c: Socket) {
        client = c
        c.tcpNoDelay = true
        out = c.getOutputStream()
        val inp = DataInputStream(BufferedInputStream(c.getInputStream()))
        if (!authenticate(c, inp)) {
            note("AUTH_FAIL"); out = null; client = null
            try { c.close() } catch (_: Exception) {}
            return
        }
        Status.connected = true
        val cm = getSystemService(CameraManager::class.java)
        video = VideoStreamer(cm, ::send)
        mic = MicStreamer(chain, ::send)
        try { if (Settings.video) video?.start(Settings.front) } catch (e: Exception) { note("ERR:camera:${e.message}") }
        try { if (Settings.mic) mic?.start() } catch (e: Exception) { note("ERR:mic:${e.message}") }
        try { if (Settings.spk) spk = SpeakerPlayer() } catch (e: Exception) { note("ERR:speaker:${e.message}") }
        try {
            while (true) {
                val type = inp.readUnsignedByte()
                val len = Integer.reverseBytes(inp.readInt())
                inp.readLong()
                if (len < 0 || len > 1 shl 20) break
                val p = ByteArray(len); inp.readFully(p)
                when (type) {
                    T.SPK -> spk?.write(p)
                    T.CTRL -> try { control(String(p)) } catch (e: Throwable) { note("ERR:${e.javaClass.simpleName} ${e.message}") }
                }
            }
        } catch (_: IOException) {
        } finally {
            Status.connected = false
            video?.release(); mic?.stop(); spk?.stop()
            video = null; mic = null; spk = null; out = null; client = null
            try { c.close() } catch (_: Exception) {}
        }
    }

    /** Commands: PROFILE:0..3 FPS:15|30 ZOOM:100..400(%) EV:-4..4 TORCH:1|0 CAMERA:SWITCH VIDEO:1|0 MIC:1|0 SPK:1|0 FILTER:<rnnoise|hpf|gate|agc|aec>:1|0 */
    private fun control(cmd: String) {
        val p = cmd.trim().split(":")
        val on = p.getOrNull(1) == "1"
        when (p[0]) {
            "TORCH" -> video?.setTorch(on)
            "CAMERA" -> { video?.switchCamera(); Settings.set(this, "front", video?.front ?: false) }
            "VIDEO" -> if (on) video?.start(Settings.front) else video?.stop()
            "MIC" -> if (on) mic?.start() else mic?.stop()
            "SPK" -> if (on && spk == null) spk = SpeakerPlayer() else if (!on) { spk?.stop(); spk = null }
            "PROFILE" -> p.getOrNull(1)?.toIntOrNull()?.let { Settings.setInt(this, "profile", it); video?.reconfigure() }
            "FPS" -> p.getOrNull(1)?.toIntOrNull()?.let { Settings.setInt(this, "fps", it); video?.reconfigure() }
            "ZOOM" -> p.getOrNull(1)?.toFloatOrNull()?.let { video?.setZoom(it / 100f) }
            "EV" -> p.getOrNull(1)?.toIntOrNull()?.let { video?.setEv(it) }
            "FILTER" -> if (p.size >= 3) Settings.set(this, p[1], p[2] == "1")
        }
    }

    override fun onDestroy() {
        try { client?.close() } catch (_: Exception) {}
        try { server?.close() } catch (_: Exception) {}
        server = null
        Status.connected = false
        chain.release()
        wake?.release()
        super.onDestroy()
    }
}
