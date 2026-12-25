package gg.multiplex.android

import android.os.Build

/**
 * Android 17 blocks addresses on the home network until the person allows them. Remote addresses
 * and the relay work either way, so the answer never holds the app up.
 */
object LocalNetwork {
    /** Whether to ask now: once signed in, when there are servers to look for, and once per launch. */
    fun shouldAsk(sdk: Int, granted: Boolean, asked: Boolean, phase: Phase): Boolean =
        sdk >= Build.VERSION_CODES.CINNAMON_BUN && !granted && !asked && isSignedIn(phase)

    private fun isSignedIn(phase: Phase): Boolean = when (phase) {
        Phase.Starting, is Phase.SignIn -> false
        is Phase.Connecting, is Phase.Ready -> true
        is Phase.Failed -> phase.retry == Retry.Connect
    }
}
