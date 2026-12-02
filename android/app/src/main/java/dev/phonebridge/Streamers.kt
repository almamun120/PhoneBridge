package dev.phonebridge

import android.annotation.SuppressLint
import android.hardware.camera2.*
import android.media.*
import android.os.Handler
import android.os.HandlerThread
import android.graphics.Rect
import android.media.audiofx.AcousticEchoCanceler
import android.util.Range
import android.view.Surface
import kotlin.math.abs
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.concurrent.thread

typealias Sender = (type: Int, data: ByteArray, len: Int) -> Unit

object T { const val VIDEO = 1; const val MIC = 2; const val SPK = 3; const val CTRL = 4; const val AUTH = 5 }

@SuppressLint("MissingPermission")
class VideoStreamer(private val cm: CameraManager, private val send: Sender) {
    private val ht = HandlerThread("cam").apply { start() }
    private val h = Handler(ht.looper)
    @Volatile private var dev: CameraDevice? = null
    @Volatile private var sess: CameraCaptureSession? = null
    private var codec: MediaCodec? = null
    private var surf: Surface? = null
    private var req: CaptureRequest.Builder? = null
    private var drain: Thread? = null
    @Volatile private var run = false
    @Volatile private var gen = 0            // bumped by every start()/stop(); async callbacks of an older generation must do nothing
    @Volatile private var curProfile = -1
    @Volatile private var curFps = -1
    @Volatile private var torch = false
    var front = false; private set
    private var fpsRange: Range<Int>? = null
    private var chars: CameraCharacteristics? = null
    @Volatile private var zoom = 1f
    @Volatile private var ev = 0
    val active get() = run

    private fun pickSize(ch: CameraCharacteristics, profile: Int): Pair<Int, Int> {
        val want = when (profile) { 0 -> 640; 1 -> 960; 3 -> 1920; else -> 1280 }
        val sizes = ch.get(CameraCharacteristics.SCALER_STREAM_CONFIGURATION_MAP)?.getOutputSizes(MediaCodec::class.java)
            ?: return want to want * 9 / 16
        val wide = sizes.filter { it.width * 9 == it.height * 16 }
        val best = (if (wide.isNotEmpty()) wide else sizes.toList()).minByOrNull { abs(it.width - want) }!!
        return best.width to best.height
    }

    private fun camId(front: Boolean): String {
        val want = if (front) CameraCharacteristics.LENS_FACING_FRONT else CameraCharacteristics.LENS_FACING_BACK
        return cm.cameraIdList.first { cm.getCameraCharacteristics(it).get(CameraCharacteristics.LENS_FACING) == want }
    }

    private fun err(what: String, e: Throwable?) {
        val m = "ERR:$what:${e?.javaClass?.simpleName ?: ""} ${e?.message ?: ""}".toByteArray()
        try { send(T.CTRL, m, m.size) } catch (_: Exception) {}
    }

    @Synchronized fun start(front: Boolean) {
        stop()
        val g = gen                       // stop() bumped it: callbacks of any earlier start() are now stale
        this.front = front
        val id = camId(front)
        val ch = cm.getCameraCharacteristics(id)
        val rot = ch.get(CameraCharacteristics.SENSOR_ORIENTATION) ?: 0
        chars = ch
        val (w, vh) = pickSize(ch, Settings.profile)
        val fps = Settings.fps
        curProfile = Settings.profile; curFps = fps
        val ranges = ch.get(CameraCharacteristics.CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES)
        fpsRange = ranges?.filter { it.upper == fps }?.minByOrNull { it.lower }
            ?: ranges?.filter { it.upper <= fps }?.maxByOrNull { it.upper }
        val fmt = MediaFormat.createVideoFormat("video/avc", w, vh).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, w * vh * fps / 7)
            setInteger(MediaFormat.KEY_FRAME_RATE, fps)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1)
            setInteger("prepend-sps-pps-to-idr-frames", 1)   // every key frame is decodable on its own
        }
        val c = MediaCodec.createEncoderByType("video/avc")
        val s: Surface = try {
            c.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            val sf = c.createInputSurface()
            c.start()
            sf
        } catch (e: Exception) { try { c.release() } catch (_: Exception) {}; throw e }
        codec = c; surf = s; run = true
        drain = thread { drainLoop(c, g) }
        val info = "INFO:$w:$vh:$rot:${if (front) 1 else 0}".toByteArray()
        send(T.CTRL, info, info.size)
        cm.openCamera(id, object : CameraDevice.StateCallback() {
            override fun onOpened(d: CameraDevice) {
                if (g != gen || !run) { try { d.close() } catch (_: Exception) {}; return }   // superseded while opening
                dev = d
                try {
                    d.createCaptureSession(listOf(s), object : CameraCaptureSession.StateCallback() {
                        override fun onConfigured(cs: CameraCaptureSession) {
                            if (g != gen || !run) { try { cs.close() } catch (_: Exception) {}; return }
                            sess = cs
                            try {
                                req = d.createCaptureRequest(CameraDevice.TEMPLATE_RECORD).apply { addTarget(s) }
                                applyRequest()
                            } catch (e: Exception) { err("camera-request", e) }
                        }
                        override fun onConfigureFailed(cs: CameraCaptureSession) { if (g == gen) err("camera-config", null) }
                    }, h)
                } catch (e: Exception) { err("camera-session", e) }   // never let a camera callback kill the app
            }
            override fun onDisconnected(d: CameraDevice) { try { d.close() } catch (_: Exception) {}; if (g == gen) err("camera", RuntimeException("disconnected")) }
            override fun onError(d: CameraDevice, e: Int) { try { d.close() } catch (_: Exception) {}; if (g == gen) err("camera", RuntimeException("camera error code $e")) }
        }, h)
    }

    private val restartR = Runnable { if (run) try { start(front) } catch (e: Exception) { err("camera-restart", e) } }
    /** Resolution/fps changed: restart once, a moment later, and only if it really differs (the PC re-sends PROFILE/FPS on every connect). */
    fun reconfigure() {
        if (!run || (Settings.profile == curProfile && Settings.fps == curFps)) return
        h.removeCallbacks(restartR); h.postDelayed(restartR, 300)
    }

    private fun applyRequest() {
        val r = req ?: return
        fpsRange?.let { r.set(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, it) }
        chars?.let { c ->
            if (c.get(CameraCharacteristics.CONTROL_AF_AVAILABLE_MODES)?.contains(CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO) == true)
                r.set(CaptureRequest.CONTROL_AF_MODE, CaptureRequest.CONTROL_AF_MODE_CONTINUOUS_VIDEO)
            c.get(CameraCharacteristics.CONTROL_AE_COMPENSATION_RANGE)?.let { r.set(CaptureRequest.CONTROL_AE_EXPOSURE_COMPENSATION, ev.coerceIn(it.lower, it.upper)) }
            val a = c.get(CameraCharacteristics.SENSOR_INFO_ACTIVE_ARRAY_SIZE)
            if (a != null) {
                val z = zoom.coerceIn(1f, c.get(CameraCharacteristics.SCALER_AVAILABLE_MAX_DIGITAL_ZOOM) ?: 1f)
                val cw = (a.width() / z).toInt(); val chh = (a.height() / z).toInt()
                val x = a.left + (a.width() - cw) / 2; val y = a.top + (a.height() - chh) / 2
                r.set(CaptureRequest.SCALER_CROP_REGION, Rect(x, y, x + cw, y + chh))
            }
        }
        r.set(CaptureRequest.FLASH_MODE, if (torch) CaptureRequest.FLASH_MODE_TORCH else CaptureRequest.FLASH_MODE_OFF)
        try { sess?.setRepeatingRequest(r.build(), null, h) } catch (_: Exception) {}
    }

    fun setTorch(on: Boolean) {
        torch = on
        if (sess != null) applyRequest()
        else try { cm.setTorchMode(camId(false), on) } catch (_: Exception) {}
    }

    fun setZoom(z: Float) { zoom = z; if (sess != null) applyRequest() }
    fun setEv(v: Int) { ev = v; if (sess != null) applyRequest() }

    fun switchCamera() { if (run) { h.removeCallbacks(restartR); start(!front) } else front = !front }

    private fun drainLoop(c: MediaCodec, g: Int) {
        val bi = MediaCodec.BufferInfo()
        try {
            while (run && g == gen) {
                val i = c.dequeueOutputBuffer(bi, 10_000)
                if (i >= 0) {
                    val b = c.getOutputBuffer(i)
                    if (b != null && bi.size > 0) {
                        val a = ByteArray(bi.size)
                        b.position(bi.offset); b.get(a)
                        send(T.VIDEO, a, a.size)
                    }
                    c.releaseOutputBuffer(i, false)
                }
            }
        } catch (_: Exception) { /* codec was stopped underneath us: normal on restart */ }
    }

    @Synchronized fun stop() {
        run = false; gen++
        h.removeCallbacks(restartR)
        try { sess?.close() } catch (_: Exception) {}
        try { dev?.close() } catch (_: Exception) {}
        sess = null; dev = null; req = null
        drain?.join(500); drain = null
        try { codec?.stop(); codec?.release() } catch (_: Exception) {}
        try { surf?.release() } catch (_: Exception) {}
        codec = null; surf = null
    }

    fun release() { stop(); h.removeCallbacksAndMessages(null); ht.quitSafely() }
}

class MicStreamer(private val chain: FilterChain, private val send: Sender) {
    @Volatile private var run = false
    private var t: Thread? = null

    @SuppressLint("MissingPermission")
    fun start() {
        if (run) return
        run = true
        t = thread {
            var ar: AudioRecord? = null; var aec: AcousticEchoCanceler? = null
            try {
                val rate = 48000
                val min = AudioRecord.getMinBufferSize(rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT)
                val src = if (Settings.aec) MediaRecorder.AudioSource.VOICE_COMMUNICATION else MediaRecorder.AudioSource.MIC
                val rec = AudioRecord(src, rate, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, maxOf(min, rate / 5 * 2))
                ar = rec
                if (rec.state != AudioRecord.STATE_INITIALIZED) throw IllegalStateException("AudioRecord not initialised (mic busy / permission?)")
                aec = if (Settings.aec && AcousticEchoCanceler.isAvailable())
                    AcousticEchoCanceler.create(rec.audioSessionId)?.also { it.enabled = true } else null
                rec.startRecording()
                val s = ShortArray(480); val bytes = ByteArray(960)
                while (run) {
                    var n = 0
                    while (n < 480 && run) { val r = rec.read(s, n, 480 - n); if (r < 0) { run = false; break }; n += r }
                    if (n < 480) break
                    chain.process(s)
                    ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN).asShortBuffer().put(s)
                    send(T.MIC, bytes, 960)
                }
            } catch (e: Throwable) {
                run = false
                val m = "ERR:mic:${e.javaClass.simpleName} ${e.message}".toByteArray()
                try { send(T.CTRL, m, m.size) } catch (_: Exception) {}
            } finally {
                try { ar?.stop() } catch (_: Exception) {}
                try { ar?.release() } catch (_: Exception) {}
                try { aec?.release() } catch (_: Exception) {}
            }
        }
    }

    fun stop() { run = false; t?.join(500); t = null }
}

/** Plays PC audio. Own thread + bounded queue: a slow AudioTrack never blocks the socket reader, and latency stays under ~150 ms. */
class SpeakerPlayer {
    private val track: AudioTrack
    private val q = java.util.concurrent.LinkedBlockingQueue<ByteArray>()
    private val queued = java.util.concurrent.atomic.AtomicInteger(0)
    @Volatile private var run = true
    private val t: Thread

    init {
        val min = AudioTrack.getMinBufferSize(48000, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT)
        track = AudioTrack.Builder()
            .setAudioAttributes(AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            .setAudioFormat(AudioFormat.Builder().setSampleRate(48000)
                .setChannelMask(AudioFormat.CHANNEL_OUT_MONO).setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
            .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
            .setBufferSizeInBytes(min * 2).build()
        track.play()
        t = thread {
            while (run) {
                val b = q.poll(50, java.util.concurrent.TimeUnit.MILLISECONDS) ?: continue
                queued.addAndGet(-b.size)
                track.write(b, 0, b.size)
            }
        }
    }

    fun write(b: ByteArray) {
        while (queued.get() > 14400) { val d = q.poll() ?: break; queued.addAndGet(-d.size) }   // drop oldest: keep latency bounded
        queued.addAndGet(b.size); q.offer(b)
    }

    fun stop() {
        run = false; t.join(300)
        try { track.stop() } catch (_: Exception) {}
        track.release()
    }
}
