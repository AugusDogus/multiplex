package gg.multiplex.android

import android.Manifest
import android.content.pm.PackageManager
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.reach.Reaching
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
    fun `the manifest declares it, or Android refuses without asking`() {
        val context = RuntimeEnvironment.getApplication()
        val declared = context.packageManager.getPackageInfo(context.packageName, PackageManager.GET_PERMISSIONS).requestedPermissions.orEmpty()
        assertEquals(1, declared.count { it == Manifest.permission.ACCESS_LOCAL_NETWORK })
    }
}
