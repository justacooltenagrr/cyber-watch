package com.cyberwatch.companion

import android.app.Notification
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.util.Log

/**
 * Listens for notifications posted by other apps and forwards the
 * relevant bits (app name, title, text) to the watch via BleLinkService.
 *
 * This requires the user to manually grant "Notification access" in
 * Settings > Apps > Special app access > Notification access -- there is
 * no runtime permission dialog for this, MainActivity just deep-links
 * there.
 */
class NotifForwarderService : NotificationListenerService() {

    companion object {
        private const val TAG = "NotifForwarder"
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        // Skip our own app's notification (the foreground-service one) and
        // silent/ongoing notifications (progress bars, media controls, etc.)
        // which would otherwise spam the watch.
        if (sbn.packageName == packageName) return
        if (sbn.isOngoing) return

        val extras = sbn.notification.extras
        val title = extras.getCharSequence(Notification.EXTRA_TITLE)?.toString() ?: ""
        val text = extras.getCharSequence(Notification.EXTRA_TEXT)?.toString() ?: ""
        if (title.isBlank() && text.isBlank()) return

        val appName = try {
            val pm = applicationContext.packageManager
            val appInfo = pm.getApplicationInfo(sbn.packageName, 0)
            pm.getApplicationLabel(appInfo).toString()
        } catch (e: Exception) {
            sbn.packageName
        }

        Log.d(TAG, "Forwarding: $appName / $title / $text")
        BleLinkService.instance?.writeNotification(appName, title, text)
    }

    override fun onListenerConnected() {
        super.onListenerConnected()
        Log.i(TAG, "Notification listener connected")
    }
}
