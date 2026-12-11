package com.terra.arstudio

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.opengl.GLSurfaceView
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.ProgressBar
import android.widget.SeekBar
import android.widget.TextView
import android.widget.Toast
import com.google.ar.core.ArCoreApk
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.util.Locale
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import kotlin.concurrent.thread

/**
 * TERRA AR Studio Pro — framework-only UI (AAPT2 xavfsiz: tashqi resurs atributlari yo'q).
 * Barcha slayder sozlamalari shu yerda dasturiy o'rnatiladi.
 */
class MainActivity : Activity(), GLSurfaceView.Renderer {

    companion object {
        init { System.loadLibrary("terra_ar") }
        private const val MAX_MODEL_BYTES = 200L * 1024 * 1024
        private const val REQ_CAMERA = 1001
        private const val REQ_OPEN_DOC = 1002
    }

    private lateinit var glView: GLSurfaceView
    private lateinit var tvTelemetry: TextView
    private lateinit var progress: ProgressBar
    private lateinit var sbLength: SeekBar
    private lateinit var sbWidth: SeekBar
    private lateinit var sbHeight: SeekBar
    private lateinit var sbRotation: SeekBar
    private lateinit var sbElevation: SeekBar
    private lateinit var tvLenVal: TextView
    private lateinit var tvWidVal: TextView
    private lateinit var tvHeiVal: TextView
    private lateinit var tvRotVal: TextView
    private lateinit var tvEleVal: TextView

    private var cameraGranted = false
    private var arDecided = false
    private var arCheckTries = 0
    private var resumed = false
    private val handler = Handler(Looper.getMainLooper())
    private val telemetryRunnable = object : Runnable {
        override fun run() {
            tvTelemetry.text = nativeGetTelemetry()
            handler.postDelayed(this, 250)
        }
    }

    // ---- Native ko'prik ----
    private external fun nativeInit(ctx: Context)
    private external fun nativeSetArPreference(pref: Boolean)
    private external fun nativeOnResume()
    private external fun nativeOnPause()
    private external fun nativeOnSurfaceCreated()
    private external fun nativeOnSurfaceChanged(w: Int, h: Int)
    private external fun nativeOnDrawFrame(rotation: Int)
    private external fun nativeOnTap(x: Float, y: Float)
    private external fun nativeLoadModel(buf: ByteBuffer, name: String): String
    private external fun nativeSetParams(l: Float, w: Float, h: Float, rot: Float, elev: Float)
    private external fun nativeGetTelemetry(): String
    private external fun nativeResetAnchor()
    private external fun nativePlaceCenter()
    private external fun nativeDestroyGL()
    private external fun nativeDestroy()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(R.layout.activity_main)

        glView = findViewById(R.id.glSurface)
        tvTelemetry = findViewById(R.id.tvTelemetry)
        progress = findViewById(R.id.progress)
        sbLength = findViewById(R.id.sbLength)
        sbWidth = findViewById(R.id.sbWidth)
        sbHeight = findViewById(R.id.sbHeight)
        sbRotation = findViewById(R.id.sbRotation)
        sbElevation = findViewById(R.id.sbElevation)
        tvLenVal = findViewById(R.id.tvLenVal)
        tvWidVal = findViewById(R.id.tvWidVal)
        tvHeiVal = findViewById(R.id.tvHeiVal)
        tvRotVal = findViewById(R.id.tvRotVal)
        tvEleVal = findViewById(R.id.tvEleVal)

        nativeInit(applicationContext)
        configureSliders()

        glView.setEGLContextClientVersion(3)
        glView.setEGLConfigChooser(8, 8, 8, 8, 24, 8)
        glView.preserveEGLContextOnPause = true
        glView.setRenderer(this)
        glView.renderMode = GLSurfaceView.RENDERMODE_CONTINUOUSLY
        glView.setOnTouchListener { v, e ->
            if (e.action == MotionEvent.ACTION_DOWN) {
                v.performClick()
                val x = e.x; val y = e.y
                glView.queueEvent { nativeOnTap(x, y) }
            }
            true
        }

        findViewById<Button>(R.id.btnLoad).setOnClickListener {
            val i = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "*/*"
            }
            @Suppress("DEPRECATION")
            startActivityForResult(i, REQ_OPEN_DOC)
        }
        findViewById<Button>(R.id.btnPlace).setOnClickListener { nativePlaceCenter() }
        findViewById<Button>(R.id.btnReset).setOnClickListener {
            nativeResetAnchor()
            Toast.makeText(this, R.string.anchor_reset, Toast.LENGTH_SHORT).show()
        }
        pushParams()
    }

    /** Slayderlar FAQAT dasturiy sozlanadi — XML'da maxsus atribut yo'q (AAPT2 xavfsiz). */
    private fun configureSliders() {
        // progress = (value - min) / step
        sbLength.max = 295; sbLength.progress = 55      // 0.5..30.0, step 0.1, default 6.0
        sbWidth.max = 295; sbWidth.progress = 75        // default 8.0
        sbHeight.max = 195; sbHeight.progress = 50      // 0.5..20.0, default 5.5
        sbRotation.max = 360; sbRotation.progress = 0   // 0..360, step 1
        sbElevation.max = 150; sbElevation.progress = 0 // 0..15, step 0.1
        val l = object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) = pushParams()
            override fun onStartTrackingTouch(sb: SeekBar?) {}
            override fun onStopTrackingTouch(sb: SeekBar?) {}
        }
        sbLength.setOnSeekBarChangeListener(l)
        sbWidth.setOnSeekBarChangeListener(l)
        sbHeight.setOnSeekBarChangeListener(l)
        sbRotation.setOnSeekBarChangeListener(l)
        sbElevation.setOnSeekBarChangeListener(l)
    }

    private fun lengthVal() = 0.5f + sbLength.progress * 0.1f
    private fun widthVal() = 0.5f + sbWidth.progress * 0.1f
    private fun heightVal() = 0.5f + sbHeight.progress * 0.1f
    private fun rotationVal() = sbRotation.progress.toFloat()
    private fun elevationVal() = sbElevation.progress * 0.1f

    private fun pushParams() {
        tvLenVal.text = String.format(Locale.US, "%.1f m", lengthVal())
        tvWidVal.text = String.format(Locale.US, "%.1f m", widthVal())
        tvHeiVal.text = String.format(Locale.US, "%.1f m", heightVal())
        tvRotVal.text = String.format(Locale.US, "%.0f°", rotationVal())
        tvEleVal.text = String.format(Locale.US, "%.1f m", elevationVal())
        nativeSetParams(lengthVal(), widthVal(), heightVal(), rotationVal(), elevationVal())
    }

    /** ARCore mavjudligini tekshirish — Play Store'ga MAJBURIY yuborilmaydi. */
    private fun decideArMode() {
        if (arDecided) return
        val avail = try {
            ArCoreApk.getInstance().checkAvailability(this)
        } catch (e: Exception) {
            ArCoreApk.Availability.UNSUPPORTED_DEVICE_NOT_CAPABLE
        }
        when {
            avail.isSupported && avail == ArCoreApk.Availability.SUPPORTED_INSTALLED -> {
                arDecided = true
                nativeSetArPreference(true)
                startAr()
            }
            avail == ArCoreApk.Availability.UNKNOWN_CHECKING && arCheckTries < 10 -> {
                arCheckTries++
                handler.postDelayed({ decideArMode() }, 200)
            }
            else -> {
                arDecided = true
                nativeSetArPreference(false) // Native V-SLAM fallback
                startAr()
            }
        }
    }

    private fun startAr() {
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            cameraGranted = true
            if (!resumed) {
                glView.onResume()
                nativeOnResume()
                resumed = true
            }
        } else {
            requestPermissions(arrayOf(Manifest.permission.CAMERA), REQ_CAMERA)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_CAMERA) {
            if (grantResults.isNotEmpty() && grantResults[0] == PackageManager.PERMISSION_GRANTED) {
                startAr()
            } else {
                Toast.makeText(this, R.string.camera_needed, Toast.LENGTH_LONG).show()
                tvTelemetry.text = getString(R.string.camera_needed)
            }
        }
    }

    override fun onResume() {
        super.onResume()
        decideArMode()
        handler.post(telemetryRunnable)
    }

    override fun onPause() {
        handler.removeCallbacks(telemetryRunnable)
        if (resumed) {
            glView.onPause()
            nativeOnPause()
            resumed = false
        }
        super.onPause()
    }

    override fun onDestroy() {
        glView.queueEvent { nativeDestroyGL() }
        nativeDestroy()
        super.onDestroy()
    }

    // ---- GLSurfaceView.Renderer ----
    override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) = nativeOnSurfaceCreated()
    override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) = nativeOnSurfaceChanged(width, height)
    override fun onDrawFrame(gl: GL10?) {
        @Suppress("DEPRECATION")
        val rotation = windowManager.defaultDisplay.rotation
        nativeOnDrawFrame(rotation)
    }

    // ---- SAF: fayl oqimi -> DirectByteBuffer -> C++ (yadro 5 da fonda parse) ----
    @Deprecated("Framework API")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == REQ_OPEN_DOC && resultCode == RESULT_OK) {
            data?.data?.let { loadModel(it) }
        }
    }

    private fun loadModel(uri: Uri) {
        progress.visibility = View.VISIBLE
        thread(name = "TerraFileIO") {
            val result = try {
                val name = displayName(uri)
                val bytes = contentResolver.openInputStream(uri)?.use { ins ->
                    val out = ByteArrayOutputStream()
                    val chunk = ByteArray(1 shl 16)
                    var total = 0L
                    while (true) {
                        val n = ins.read(chunk)
                        if (n <= 0) break
                        total += n
                        if (total > MAX_MODEL_BYTES) throw IllegalStateException("Fayl 200MB limitdan katta")
                        out.write(chunk, 0, n)
                    }
                    out.toByteArray()
                } ?: throw IllegalStateException("Fayl oqimi ochilmadi")
                val buf = ByteBuffer.allocateDirect(bytes.size)
                buf.put(bytes)
                buf.rewind()
                nativeLoadModel(buf, name)
            } catch (e: Exception) {
                "Xato: ${e.message ?: e.javaClass.simpleName}"
            }
            runOnUiThread {
                progress.visibility = View.GONE
                Toast.makeText(this, result, Toast.LENGTH_LONG).show()
            }
        }
    }

    private fun displayName(uri: Uri): String {
        try {
            contentResolver.query(uri, null, null, null, null)?.use { c ->
                val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (idx >= 0 && c.moveToFirst()) return c.getString(idx) ?: "model.glb"
            }
        } catch (_: Exception) { }
        return uri.lastPathSegment?.substringAfterLast('/') ?: "model.glb"
    }
}
