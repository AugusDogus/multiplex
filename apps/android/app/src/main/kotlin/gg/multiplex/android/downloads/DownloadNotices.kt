package gg.multiplex.android.downloads

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.graphics.drawable.Icon
import gg.multiplex.android.MainActivity
import gg.multiplex.android.MultiplexApplication
import gg.multiplex.android.R
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadTicket
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.launch

/** What the viewer sees of the downloads outside the app: how far one is, and that it is done or failed. */
class DownloadNotices(private val context: Context) {
    private val manager = context.getSystemService(NotificationManager::class.java)

    init {
        manager.createNotificationChannel(NotificationChannel(PROGRESS_CHANNEL, "Downloads in progress", NotificationManager.IMPORTANCE_LOW))
        manager.createNotificationChannel(NotificationChannel(RESULT_CHANNEL, "Finished downloads", NotificationManager.IMPORTANCE_DEFAULT))
    }

    private fun builder(channel: String) = Notification.Builder(context, channel)
        .setSmallIcon(R.drawable.ic_mark)
        .setContentIntent(
            PendingIntent.getActivity(context, 0, MainActivity.openDownloads(context), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT),
        )

    /** The download at the head of the queue; null before anything is known. */
    fun progress(current: Current?): Notification {
        val notice = builder(PROGRESS_CHANNEL).setOngoing(true).setOnlyAlertOnce(true)
        if (current == null) return notice.setContentTitle("Downloading").setProgress(0, 0, true).build()
        val fraction = current.fraction
        val more = current.others.takeIf { it > 0 }?.let { "$it more waiting" }
        return notice
            .setContentTitle(current.title)
            .setContentText(listOfNotNull(downloadStatus(current.state), more).joinToString(" · "))
            .setProgress(PERCENT, ((fraction ?: 0f) * PERCENT).toInt(), fraction == null)
            .addAction(Notification.Action.Builder(null as Icon?, "Cancel", CancelDownload.intent(context, current.ticket.key)).build())
            .build()
    }

    class Current(val ticket: DownloadTicket, val state: DownloadState, val others: Int) {
        val title: String get() = ticket.record.item.let { listOfNotNull(it.grandparentTitle, it.title).joinToString(" · ") }
        val fraction: Float? get() = state.progress
    }

    /** Keeps the notice up to date until cancelled, once a second at most: the system drops faster ones. */
    suspend fun showProgress(downloads: DownloadManager) {
        combine(downloads.tickets, downloads.states) { tickets, states ->
            val open = tickets.filter { it.failure == null }
            val current = open.firstOrNull { states[it.key].let { state -> state is DownloadState.Running || state is DownloadState.Preparing } } ?: open.firstOrNull()
            current?.let { ticket -> states[ticket.key]?.let { Current(ticket, it, open.size - 1) } }
        }.conflate().collect {
            if (it != null) manager.notify(PROGRESS, progress(it))
            delay(UPDATE_MS)
        }
    }

    fun hideProgress() = manager.cancel(PROGRESS)

    /** Says once what became of each download that was under way in this session. */
    suspend fun announce(downloads: DownloadManager) {
        var before = emptyMap<DownloadKey, DownloadState>()
        downloads.states.collect { states ->
            for ((key, state) in states) {
                val was = before[key]
                if (was == null || was::class == state::class) continue
                when (state) {
                    is DownloadState.Done -> show(key, state.item.title, "Downloaded to this device", channel(key, downloads.tickets.value))
                    is DownloadState.Failed -> show(key, "Download failed", state.error.message, channel(key, downloads.tickets.value))
                    is DownloadState.Waiting, is DownloadState.Preparing, is DownloadState.Running -> manager.cancel(key.toString(), RESULT)
                }
            }
            before = states
        }
    }

    private fun show(key: DownloadKey, title: String, text: String, channel: String) = manager.notify(
        key.toString(), RESULT,
        builder(channel).setContentTitle(title).setContentText(text).setStyle(Notification.BigTextStyle().bigText(text)).setAutoCancel(true).build(),
    )

    companion object {
        const val PROGRESS = 1
        private const val RESULT = 2
        private const val PROGRESS_CHANNEL = "downloads"
        private const val RESULT_CHANNEL = "download-results"

        /** Only the last of several makes a sound: a season would otherwise make one for every episode. */
        internal fun channel(key: DownloadKey, tickets: List<DownloadTicket>): String =
            if (tickets.any { it.failure == null && it.key != key && it.key.profileUuid == key.profileUuid }) PROGRESS_CHANNEL else RESULT_CHANNEL
        private const val PERCENT = 100
        private const val UPDATE_MS = 1_000L
    }
}

/** Where a copy on this device stands, in the words every screen and the notice use. */
fun downloadStatus(state: DownloadState): String {
    fun percent(fraction: Float?) = fraction?.let { "${(it * 100).toInt()}%" }
    return when (state) {
        is DownloadState.Waiting -> {
            val why = when (state.why) {
                DownloadState.Waiting.Why.Turn -> "Waiting to download"
                DownloadState.Waiting.Why.Network -> "Waiting for a network"
                DownloadState.Waiting.Why.Server -> "Waiting for your Plex server"
            }
            listOfNotNull(why, percent(state.fraction)?.takeIf { state.receivedBytes > 0 }).joinToString(", ")
        }
        is DownloadState.Preparing -> "Preparing, ${percent(state.fraction)}"
        is DownloadState.Running -> listOfNotNull("Downloading", percent(state.fraction)).joinToString(", ")
        is DownloadState.Done -> "Downloaded to this device"
        is DownloadState.Failed -> state.error.message
    }
}

/** The notice's Cancel button. */
class CancelDownload : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val key = DownloadKey(
            intent.getStringExtra(PROFILE) ?: return,
            intent.getStringExtra(SERVER) ?: return,
            intent.getStringExtra(ITEM) ?: return,
        )
        val graph = (context.applicationContext as MultiplexApplication).graph
        val pending = goAsync()
        graph.appScope.launch {
            graph.downloads.delete(key)
            pending.finish()
        }
    }

    companion object {
        private const val PROFILE = "profile"
        private const val SERVER = "server"
        private const val ITEM = "item"

        fun intent(context: Context, key: DownloadKey): PendingIntent {
            val intent = Intent(context, CancelDownload::class.java).putExtra(PROFILE, key.profileUuid).putExtra(SERVER, key.serverMachineId).putExtra(ITEM, key.ratingKey)
            return PendingIntent.getBroadcast(context, key.hashCode(), intent, PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        }
    }
}
