package com.cyberwatch.companion

import android.app.*
import android.bluetooth.*
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.telephony.PhoneStateListener
import android.telephony.TelephonyManager
import android.util.Log
import androidx.core.app.NotificationCompat
import java.util.UUID

/**
 * Owns the BLE connection to the CyberWatch and watches phone call state.
 * Runs as a foreground service so Android doesn't kill it in the
 * background -- BLE + call monitoring both need to keep running while
 * you're not looking at this app.
 *
 * NotifForwarderService (the NotificationListenerService) calls into
 * this service's companion instance to push notifications over BLE;
 * this class handles calls itself since it's already always running.
 */
class BleLinkService : Service() {

    companion object {
        private const val TAG = "BleLinkService"

        // Must match the UUIDs used in the ESP32-C3 sketch exactly.
        val SERVICE_UUID: UUID = UUID.fromString("4fafc201-1fb5-459e-8fcc-c5c9c331914b")
        val NOTIF_CHAR_UUID: UUID = UUID.fromString("beb5483e-36e1-4688-b7f5-ea07361b26a8")
        val CALL_CHAR_UUID: UUID = UUID.fromString("0a3b6c9e-9d7a-4b0a-8c1e-6a2f9b3d7e11")

        private const val DEVICE_NAME = "CyberWatch"
        private const val CHANNEL_ID = "cyberwatch_link"
        private const val NOTIF_ID = 1
        private const val RECONNECT_DELAY_MS = 4000L

        // Simple static handle so other components (NotifForwarderService)
        // can reach the running service instance without binding.
        @Volatile var instance: BleLinkService? = null
    }

    private lateinit var bluetoothManager: BluetoothManager
    private lateinit var telephonyManager: TelephonyManager
    private var bluetoothGatt: BluetoothGatt? = null
    private var notifChar: BluetoothGattCharacteristic? = null
    private var callChar: BluetoothGattCharacteristic? = null
    private var mtuNegotiated = 23 // ATT default; 3 bytes are protocol overhead

    private val mainHandler = Handler(Looper.getMainLooper())
    private var wantsConnection = true

    // ---- call-state tracking ----
    private var lastCallState = TelephonyManager.CALL_STATE_IDLE
    private val phoneStateListener = object : PhoneStateListener() {
        @Deprecated("Deprecated in API 31, kept for wide compatibility")
        override fun onCallStateChanged(state: Int, phoneNumber: String?) {
            val number = phoneNumber?.takeIf { it.isNotBlank() }
            val displayName = number?.let { lookupContactName(it) } ?: number ?: "Unknown"
            when (state) {
                TelephonyManager.CALL_STATE_RINGING -> writeCall("RING", displayName)
                TelephonyManager.CALL_STATE_OFFHOOK -> writeCall("ACTIVE", displayName)
                TelephonyManager.CALL_STATE_IDLE -> {
                    if (lastCallState != TelephonyManager.CALL_STATE_IDLE) writeCall("END", "")
                }
            }
            lastCallState = state
        }
    }

    /**
     * Resolves a raw phone number to a saved contact's display name via
     * ContactsContract.PhoneLookup. Falls back to null (caller passes the
     * raw number through instead) if there's no match, no permission, or
     * anything goes wrong -- this should never crash the call flow just
     * because contacts lookup failed.
     */
    private fun lookupContactName(phoneNumber: String): String? {
        if (androidx.core.content.ContextCompat.checkSelfPermission(
                this, android.Manifest.permission.READ_CONTACTS
            ) != android.content.pm.PackageManager.PERMISSION_GRANTED
        ) {
            return null
        }
        val uri = android.net.Uri.withAppendedPath(
            android.provider.ContactsContract.PhoneLookup.CONTENT_FILTER_URI,
            android.net.Uri.encode(phoneNumber)
        )
        return try {
            contentResolver.query(
                uri,
                arrayOf(android.provider.ContactsContract.PhoneLookup.DISPLAY_NAME),
                null, null, null
            )?.use { cursor ->
                if (cursor.moveToFirst()) cursor.getString(0) else null
            }
        } catch (e: SecurityException) {
            Log.w(TAG, "READ_CONTACTS not granted -- showing raw number instead", e)
            null
        }
    }

    override fun onCreate() {
        super.onCreate()
        instance = this
        bluetoothManager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        telephonyManager = getSystemService(Context.TELEPHONY_SERVICE) as TelephonyManager
        startForegroundWithNotification()
        startCallMonitoring()
        connect()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        return START_STICKY // ask Android to restart us if we get killed
    }

    override fun onDestroy() {
        wantsConnection = false
        try {
            @Suppress("DEPRECATION")
            telephonyManager.listen(phoneStateListener, PhoneStateListener.LISTEN_NONE)
        } catch (_: SecurityException) { }
        bluetoothGatt?.close()
        instance = null
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    // =====================================================================
    //  Foreground notification (required by Android to keep a background
    //  service with a Bluetooth connection alive)
    // =====================================================================
    private fun startForegroundWithNotification() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID, "CyberWatch link", NotificationManager.IMPORTANCE_LOW
            )
            getSystemService(NotificationManager::class.java).createNotificationChannel(channel)
        }
        val notif = NotificationCompat.Builder(this, CHANNEL_ID)
            .setContentTitle("CyberWatch Companion")
            .setContentText("Watching for notifications & calls")
            .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
            .setOngoing(true)
            .build()

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(NOTIF_ID, notif, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } else {
            startForeground(NOTIF_ID, notif)
        }
    }

    // =====================================================================
    //  Call monitoring
    // =====================================================================
    private fun startCallMonitoring() {
        try {
            @Suppress("DEPRECATION")
            telephonyManager.listen(phoneStateListener, PhoneStateListener.LISTEN_CALL_STATE)
        } catch (e: SecurityException) {
            Log.w(TAG, "READ_PHONE_STATE not granted yet -- call alerts won't work until it is", e)
        }
    }

    // =====================================================================
    //  BLE scan + connect
    // =====================================================================
    private fun connect() {
        val adapter = bluetoothManager.adapter
        if (adapter == null || !adapter.isEnabled) {
            mainHandler.postDelayed({ if (wantsConnection) connect() }, RECONNECT_DELAY_MS)
            return
        }
        val scanner = adapter.bluetoothLeScanner ?: return
        val filter = ScanFilter.Builder().setServiceUuid(android.os.ParcelUuid(SERVICE_UUID)).build()
        val settings = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build()

        try {
            scanner.startScan(listOf(filter), settings, scanCallback)
        } catch (e: SecurityException) {
            Log.w(TAG, "BLUETOOTH_SCAN not granted yet", e)
        }
    }

    private val scanCallback = object : ScanCallback() {
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            val device = result.device
            if (device.name != DEVICE_NAME && result.scanRecord?.deviceName != DEVICE_NAME) {
                // still fine to connect -- we already filtered by service UUID above,
                // the name check here is just a safety net if you rename the watch.
            }
            try {
                bluetoothManager.adapter.bluetoothLeScanner.stopScan(this)
            } catch (_: SecurityException) { }
            try {
                bluetoothGatt = device.connectGatt(this@BleLinkService, false, gattCallback)
            } catch (e: SecurityException) {
                Log.w(TAG, "BLUETOOTH_CONNECT not granted yet", e)
            }
        }
    }

    private val gattCallback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                Log.i(TAG, "Connected to watch, requesting MTU")
                try { gatt.requestMtu(185) } catch (_: SecurityException) { }
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED) {
                Log.i(TAG, "Disconnected from watch, will retry")
                notifChar = null
                callChar = null
                gatt.close()
                bluetoothGatt = null
                if (wantsConnection) mainHandler.postDelayed({ connect() }, RECONNECT_DELAY_MS)
            }
        }

        override fun onMtuChanged(gatt: BluetoothGatt, mtu: Int, status: Int) {
            mtuNegotiated = mtu
            try { gatt.discoverServices() } catch (_: SecurityException) { }
        }

        override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
            val service = gatt.getService(SERVICE_UUID) ?: return
            notifChar = service.getCharacteristic(NOTIF_CHAR_UUID)
            callChar = service.getCharacteristic(CALL_CHAR_UUID)
            Log.i(TAG, "Watch service ready (MTU=$mtuNegotiated)")
        }
    }

    // =====================================================================
    //  Writers -- called from NotifForwarderService and from the call
    //  listener above. "|" is stripped from dynamic text since that's the
    //  field separator the watch firmware parses on.
    // =====================================================================
    private fun String.sanitized(maxLen: Int) = this.replace("|", "/").take(maxLen)

    fun writeNotification(appName: String, title: String, body: String) {
        val maxFieldLen = (mtuNegotiated - 3) / 3 // rough split of available payload across 3 fields
        val payload = "${appName.sanitized(maxFieldLen)}|${title.sanitized(maxFieldLen)}|${body.sanitized(maxFieldLen)}"
        writeToChar(notifChar, payload)
    }

    private fun writeCall(stateWord: String, name: String) {
        val payload = if (name.isBlank()) stateWord else "$stateWord|${name.sanitized(40)}"
        writeToChar(callChar, payload)
    }

    private fun writeToChar(characteristic: BluetoothGattCharacteristic?, payload: String) {
        val gatt = bluetoothGatt ?: return
        val ch = characteristic ?: return
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                gatt.writeCharacteristic(ch, payload.toByteArray(Charsets.UTF_8), BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT)
            } else {
                @Suppress("DEPRECATION")
                ch.value = payload.toByteArray(Charsets.UTF_8)
                @Suppress("DEPRECATION")
                gatt.writeCharacteristic(ch)
            }
        } catch (e: SecurityException) {
            Log.w(TAG, "BLUETOOTH_CONNECT not granted -- couldn't write", e)
        }
    }
}
