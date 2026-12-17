
package com.rztoxic.freefirecheat

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
import android.graphics.PixelFormat
import android.graphics.drawable.GradientDrawable
import android.os.Build
import android.os.Bundle
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView

class MainActivity : Activity() {
    private lateinit var windowManager: WindowManager
    private lateinit var floatingBall: FrameLayout
    private lateinit var panelView: LinearLayout
    private lateinit var params: WindowManager.LayoutParams

    companion object {
        init {
            System.loadLibrary("rztoxic_engine")
        }
    }

    // Funções Externas (C++)
    external fun nativeToggleAimbot(active: Boolean)
    external fun nativeToggleRecoil(active: Boolean)
    external fun nativeScanOffsets()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val fixedKey = "fazoLfidaputa7"
        val editText = EditText(this).apply {
            hint = "Enter Key"
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.BLACK)
            setPadding(40, 20, 40, 20)
        }

        AlertDialog.Builder(this)
            .setTitle("Rz Toxic Access")
            .setView(editText)
            .setPositiveButton("Entrar", null)
            .setOnDismissListener {
                if (editText.text.toString() == fixedKey) {
                    startOverlay()
                } else {
                    AlertDialog.Builder(this)
                        .setTitle("Chave Incorreta")
                        .setMessage("Tente novamente.")
                        .show()
                }
            }
            .show()
    }

    private fun startOverlay() {
        windowManager = getSystemService(Context.WINDOW_SERVICE) as WindowManager
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) 
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY 
        else WindowManager.LayoutParams.TYPE_PHONE

        params = WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            type,
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE,
            PixelFormat.TRANSLUCENT
        )

        createFloatingBall()
        createPanel()
    }

    private fun createFloatingBall() {
        floatingBall = FrameLayout(this)
        val size = 120
        floatingBall.layoutParams = FrameLayout.LayoutParams(size, size, Gravity.CENTER)

        val tv = TextView(this)
        tv.text = "Rz\nToxic"
        tv.setTextColor(Color.WHITE)
        tv.gravity = Gravity.CENTER
        tv.background = GradientDrawable().apply {
            setColor(Color.parseColor("#333333"))
            cornerRadius = size.toFloat()
            setStroke(4, Color.WHITE)
        }
        floatingBall.addView(tv)
        floatingBall.setOnClickListener { togglePanel() }
        makeDraggable(floatingBall)
        windowManager.addView(floatingBall, params)
    }

    private fun createPanel() {
        panelView = LinearLayout(this)
        panelView.orientation = LinearLayout.VERTICAL
        panelView.setBackgroundColor(Color.parseColor("#222222"))
        panelView.setPadding(20, 20, 20, 20)
        panelView.visibility = View.GONE

        val title = TextView(this).apply {
            text = "Rz Toxic Cheats"
            setTextColor(Color.RED)
            textSize = 18f
            gravity = Gravity.CENTER
            setPadding(0, 0, 0, 20)
        }
        panelView.addView(title)

        val btnScan = Button(this).apply {
            text = "Scan Offsets"
            setBackgroundColor(Color.parseColor("#1976D2"))
            setTextColor(Color.WHITE)
            setOnClickListener {
                nativeScanOffsets()
            }
        }
        panelView.addView(btnScan)

        val btnAimbot
