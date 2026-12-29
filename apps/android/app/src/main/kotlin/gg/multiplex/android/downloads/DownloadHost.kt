package gg.multiplex.android.downloads

import android.app.Service
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.os.Build
import android.os.IBinder
import gg.multiplex.android.AppGraph
import gg.multiplex.android.MultiplexApplication
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

private val Context.graph: AppGraph get() = (applicationContext as MultiplexApplication).graph

/**
 * Keeps the app alive while [DownloadManager] has work, and has the system start it again when it was
 * ended. The manager itself runs anywhere in the app; this only gives it the time.
 *
 * From Android 14 on that is a user-initiated data transfer job, which has no time limit, waits for the
 * network and survives a restart of the device. Before, a service in the foreground does it from the
 * press of the button on, and an ordinary job brings the work back later.
 */
class DownloadHost(private val context: Context, private val downloads: DownloadManager, scope: CoroutineScope) {
    private val jobs = context.getSystemService(JobScheduler::class.java)
    private val notices = DownloadNotices(context)

    init {
        scope.launch { notices.announce(downloads) }
    }

    /** Starts what can run. Called while the app is on screen, because only then may it ask for the time. */
    fun begin() {
        downloads.work()
        // One that waits for its next turn is asked for anew, so it starts at once.
        if (!DownloadJob.isRunning) schedule()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) return
        try {
            context.startForegroundService(Intent(context, DownloadService::class.java))
        } catch (_: IllegalStateException) {
            // The app has just left the screen, and may not start one from there. The job carries on.
        }
    }

    /** Nothing is left to do, or nobody is signed in. */
    fun end() = jobs.cancel(JOB)

    private fun schedule() {
        fun job() = JobInfo.Builder(JOB, ComponentName(context, DownloadJob::class.java))
            .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
            .setPersisted(true)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            val unknown = JobInfo.NETWORK_BYTES_UNKNOWN.toLong()
            val asked = job().setUserInitiated(true).setEstimatedNetworkBytes(downloads.missingBytes() ?: unknown, unknown).build()
            if (jobs.schedule(asked) == JobScheduler.RESULT_SUCCESS) return
        }
        jobs.schedule(job().build())
    }

    internal companion object {
        const val JOB = 1
    }
}

/** Follows the downloads for as long as the system gives this job. */
class DownloadJob : JobService() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var work: Job? = null

    override fun onStartJob(params: JobParameters): Boolean {
        val downloads = graph.downloads
        val notices = DownloadNotices(this)
        val isAsked = Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE && params.isUserInitiatedJob
        if (isAsked && Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            setNotification(params, DownloadNotices.PROGRESS, notices.progress(null), JOB_END_NOTIFICATION_POLICY_REMOVE)
        }
        isRunning = true
        downloads.work()
        work = scope.launch {
            downloads.restore().join()
            val showing = launch { notices.showProgress(downloads) }
            val outlook = downloads.outlook.first { it != Outlook.Working }
            showing.cancel()
            notices.hideProgress()
            // Waiting for a server costs the device its sleep, so the system says when to try again.
            isRunning = false
            jobFinished(params, outlook == Outlook.Stuck)
        }
        return true
    }

    /** The network is gone, or the system needs the device. It starts the job again by itself. */
    override fun onStopJob(params: JobParameters): Boolean {
        work?.cancel()
        isRunning = false
        DownloadNotices(this).hideProgress()
        return graph.downloads.tickets.value.any { it.failure == null }
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    internal companion object {
        /** Whether the system is giving the app time for downloads right now. */
        @Volatile
        var isRunning = false
            private set
    }
}

/** Carries the downloads before Android 14. */
class DownloadService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private var work: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val downloads = graph.downloads
        val notices = DownloadNotices(this)
        startForeground(DownloadNotices.PROGRESS, notices.progress(null))
        if (work?.isActive == true) return START_NOT_STICKY
        downloads.work()
        work = scope.launch {
            downloads.restore().join()
            val showing = launch { notices.showProgress(downloads) }
            downloads.outlook.first { it != Outlook.Working }
            showing.cancel()
            stopSelf()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }
}
