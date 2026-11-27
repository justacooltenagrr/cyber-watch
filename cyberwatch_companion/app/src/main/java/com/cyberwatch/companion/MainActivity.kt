package com.cyberwatch.companion

import android.content.ComponentName
import android.content.Intent
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import android.widget.Button
import android.widget.TextView

class MainActivity : AppCompatActivity() {

    private lateinit var statusText: TextView

    private val requestPermissions = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { results ->
        val allGranted = results.values.all { it }
        statusText.text = if (allGranted)
            "Permissions granted. Now grant notification access, then start the connection."
        else
            "Some permissions were denied -- notifications/calls won't fully work until granted."
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        statusText = findViewById(R.id.statusText)

        findViewById<Button>(R.id.grantPermissionsButton).setOnClickListener {
            requestPermissions.launch(requiredPermissions())
        }

        findViewById<Button>(R.id.notifAccessButton).setOnClickListener {
            // Notification access can't be requested as a normal runtime
            // permission -- it's a manual toggle in system Settings.
            startActivity(Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
        }

        findViewById<Button>(R.id.startServiceButton).setOnClickListener {
            val intent = Intent(this, BleLinkService::class.java)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                startForegroundService(intent)
            } else {
                startService(intent)
            }
            statusText.text = "Watch connection started -- see the persistent notification."
        }
    }

    private fun requiredPermissions(): Array<String> {
        val perms = mutableListOf(
            android.Manifest.permission.READ_PHONE_STATE,
            android.Manifest.permission.READ_CALL_LOG,
            android.Manifest.permission.READ_CONTACTS
        )
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            perms += android.Manifest.permission.BLUETOOTH_SCAN
            perms += android.Manifest.permission.BLUETOOTH_CONNECT
        } else {
            perms += android.Manifest.permission.ACCESS_FINE_LOCATION
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            perms += android.Manifest.permission.POST_NOTIFICATIONS
        }
        return perms.toTypedArray()
    }

    override fun onResume() {
        super.onResume()
        if (isNotificationAccessGranted()) {
            statusText.text = "Notification access granted. Ready -- tap step 3 to connect."
        }
    }

    /** True once the user has flipped on notification access for this app. */
    private fun isNotificationAccessGranted(): Boolean {
        val flat = Settings.Secure.getString(contentResolver, "enabled_notification_listeners")
        val cn = ComponentName(this, NotifForwarderService::class.java)
        return flat != null && flat.contains(cn.flattenToString())
    }
}
