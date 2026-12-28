package gg.multiplex.android

import android.app.Activity
import android.content.Context
import android.content.Intent
import androidx.browser.customtabs.CustomTabsClient
import androidx.browser.customtabs.CustomTabsIntent
import androidx.core.net.toUri

internal const val NO_BROWSER = "Plex's sign-in page needs a web browser, and this device has none turned on. Nothing changed. Install or turn on a browser, then try again."

/** How much of the screen Plex's page takes. */
private const val SHEET_FRACTION = 0.92f

/** Plex's sign-in page over the app: a Custom Tab, or the browser itself where there are none. */
sealed interface SignInPage {
    data class Open(val page: String) : SignInPage {
        /**
         * A sheet that leaves the app in sight behind it, for which it has to be started for a
         * result. Android cuts a covered app off the network within seconds, and the app is what
         * finds out that the sign-in is done. A browser without such sheets covers the app, which
         * then asks Plex once its owner is back.
         */
        fun intent(activity: Activity): Intent {
            val height = (activity.window.decorView.height * SHEET_FRACTION).toInt()
            return CustomTabsIntent.Builder().setInitialActivityHeightPx(height).build().intent
                .setData(page.toUri())
                .setPackage(browser(activity))
        }
    }

    data object Close : SignInPage

    companion object {
        /** The browser whose Custom Tabs show the page, if there is one. */
        fun browser(context: Context): String? = CustomTabsClient.getPackageName(context, null)

        /** Brings the app back in front, which also closes the tab on top of it. */
        fun close(activity: Activity) =
            activity.startActivity(Intent(activity, activity.javaClass).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP or Intent.FLAG_ACTIVITY_CLEAR_TOP))
    }
}
