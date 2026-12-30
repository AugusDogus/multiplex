package gg.multiplex.android

import android.os.Build
import gg.multiplex.core.reach.Reaching

/**
 * Android 17 blocks addresses on the home network until the person allows them. Remote addresses
 * and the relay work either way, so the answer never holds the app up.
 */
object LocalNetwork {
    /** Whether to ask now: once signed in, when there are servers to look for, and once per launch. */
    fun shouldAsk(sdk: Int, granted: Boolean, asked: Boolean, phase: Phase): Boolean =
        sdk >= Build.VERSION_CODES.CINNAMON_BUN && !granted && !asked && isSignedIn(phase)

    /**
     * Whether Android refused without asking, as it does once the person said no twice. Only its settings
     * help then. [couldExplain] and [canExplain] are what it said about a reason to ask, before and after.
     */
    fun needsSettings(granted: Boolean, couldExplain: Boolean, canExplain: Boolean): Boolean = !granted && !couldExplain && !canExplain

    /** What the list of libraries says about a [server] that does not answer. */
    fun silence(server: String, blocked: Boolean): String =
        "$server does not answer. ${if (blocked) Reaching.HOME_BLOCKED else "It may be off, or on a network this device cannot get to."}"

    const val ALLOW = "Allow Access"

    private fun isSignedIn(phase: Phase): Boolean = when (phase) {
        Phase.Starting, is Phase.SignIn, is Phase.Failed -> false
        is Phase.Reaching, is Phase.Ready -> true
    }
}
