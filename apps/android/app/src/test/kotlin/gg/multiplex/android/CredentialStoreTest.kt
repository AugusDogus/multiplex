package gg.multiplex.android

import android.content.Context
import gg.multiplex.core.net.Endpoints
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.annotation.Config

@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = android.app.Application::class)
class CredentialStoreTest {
    private val app get() = RuntimeEnvironment.getApplication()
    private val prefs get() = app.getSharedPreferences("multiplex", Context.MODE_PRIVATE)
    private val plainKey = CredentialStore.tokenKey(Endpoints.Live)

    private fun store(endpoints: Endpoints = Endpoints.Live) = CredentialStore(app, endpoints)

    /** Whether [token] can be read anywhere in the file as it is. */
    private fun isExposed(token: String) = prefs.all.values.any { token in it.toString() }

    @Before
    fun installKeyStore() = FakeAndroidKeyStore.install()

    @After
    fun removeKeyStore() = FakeAndroidKeyStore.remove()

    @Test
    fun aTokenIsReadBackButNeverWrittenAsItIs() {
        store().saveIdentity("secret-token", "me")

        assertEquals("secret-token", store().token)
        assertEquals("me", store().profileUuid)
        assertFalse(isExposed("secret-token"))
    }

    @Test
    fun aSignInFromAnOlderVersionIsKeptAndItsPlainCopyErased() {
        prefs.edit().putString(plainKey, "old-token").putString("profile:$plainKey", "me").putString("serverName:$plainKey", "Den").commit()

        assertEquals("old-token", store().token)
        assertFalse(isExposed("old-token"))

        val next = store()
        assertEquals("old-token", next.token)
        assertEquals("me", next.profileUuid)
        assertEquals("Den", next.serverName)
    }

    @Test
    fun aLostKeyAsksForANewSignInWhichIsKept() {
        store().saveIdentity("secret-token")
        FakeAndroidKeyStore.keys.clear()

        val lost = store()
        assertNull(lost.token)
        assertTrue(lost.isUnreadable)

        lost.saveIdentity("new-token")
        assertFalse(lost.isUnreadable)
        assertEquals("new-token", store().token)
    }

    @Test
    fun aDamagedCopyAsksForANewSignIn() {
        store().saveIdentity("secret-token")
        for (damaged in listOf("", "not base64!", "AAAA", "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")) {
            prefs.edit().putString("sealed:$plainKey", damaged).commit()
            assertNull(damaged, store().token)
        }
    }

    @Test
    fun aDeviceWithoutAKeyStoreStaysSignedInUntilTheAppCloses() {
        FakeAndroidKeyStore.remove()
        val open = store()
        open.saveIdentity("secret-token")

        assertEquals("secret-token", open.token)
        assertFalse(isExposed("secret-token"))
        assertNull(store().token)
        assertFalse("nothing was lost, it was never saved", store().isUnreadable)
    }

    @Test
    fun signingOutErasesTheToken() {
        store().saveIdentity("secret-token")
        store().saveIdentity(null)

        assertNull(store().token)
        assertFalse(store().isUnreadable)
    }

    @Test
    fun aTokenOfTheEmulatorIsNoneOfPlex() {
        val emulator = Endpoints.Emulator("http://10.0.2.2:32401")
        store(emulator).saveIdentity("local-token")
        val sealed = prefs.getString("sealed:${CredentialStore.tokenKey(emulator)}", null)
        prefs.edit().putString("sealed:$plainKey", sealed).commit()

        assertEquals("local-token", store(emulator).token)
        assertNull(store().token)
    }
}
