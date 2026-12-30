package gg.multiplex.android

import android.Manifest
import android.content.pm.PackageManager
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.Unreached
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

@RunWith(RobolectricTestRunner::class)
class LocalNetworkTest {
    private val reaching = Phase.Reaching(Reaching("Den", "Sam"), offlineProfile = null)

    private fun asks(phase: Phase, sdk: Int = 37, granted: Boolean = false, asked: Boolean = false) = LocalNetwork.shouldAsk(sdk, granted, asked, phase)

    @Test
    fun `the home network is asked for once signed in, never on the sign-in screen`() {
        assertTrue("it may be why the server does not answer", asks(reaching))
        listOf(Phase.Starting, Phase.SignIn(SignInStep.Idle), Phase.SignIn(SignInStep.Requesting), Phase.Failed(PlexError.NoServerFound("No media server answered."))).forEach {
            assertFalse("$it", asks(it))
        }
    }

    @Test
    fun `it is asked for only where Android blocks it, and once per launch`() {
        assertFalse("Android 16 does not block it", asks(reaching, sdk = 36))
        assertFalse("already allowed", asks(reaching, granted = true))
        assertFalse("already asked", asks(reaching, asked = true))
    }

    @Test
    fun `only settings help once Android refuses without asking`() {
        assertTrue(LocalNetwork.needsSettings(granted = false, couldExplain = false, canExplain = false))
        assertFalse("the first no just now", LocalNetwork.needsSettings(granted = false, couldExplain = false, canExplain = true))
        assertFalse("the second no just now", LocalNetwork.needsSettings(granted = false, couldExplain = true, canExplain = false))
        assertFalse(LocalNetwork.needsSettings(granted = true, couldExplain = false, canExplain = false))
    }

    @Test
    fun `a server that does not answer may be at home, where Android does not let the app in`() {
        val state = Reaching("Den", "Sam", Unreached(ReachWhy.Server))
        assertEquals("It does not answer. It may be on your home network, which Android does not let Multiplex reach yet. You are still signed in as Sam.", state.reason(homeBlocked = true))
        assertEquals(state.reason, state.reason(homeBlocked = false))
        val refused = state.copy(failure = Unreached(ReachWhy.Refused))
        assertEquals("it did answer", refused.reason, refused.reason(homeBlocked = true))
        assertEquals("Den does not answer. It may be on your home network, which Android does not let Multiplex reach yet.", LocalNetwork.silence("Den", blocked = true))
    }

    @Test
    fun `the manifest declares it, or Android refuses without asking`() {
        val context = RuntimeEnvironment.getApplication()
        val declared = context.packageManager.getPackageInfo(context.packageName, PackageManager.GET_PERMISSIONS).requestedPermissions.orEmpty()
        assertEquals(1, declared.count { it == Manifest.permission.ACCESS_LOCAL_NETWORK })
    }
}
