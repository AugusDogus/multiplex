package gg.multiplex.android

import android.content.Context
import gg.multiplex.core.net.Endpoints
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/** Choices this device remembers. None of them are secrets, and none are sent to Plex. */
class AppPreferences(context: Context, endpoints: Endpoints) {
    private val prefs = context.getSharedPreferences("preferences", Context.MODE_PRIVATE)
    private val libraryKey = "lastLibrary:${CredentialStore.tokenKey(endpoints)}"

    private val _autoPlay = MutableStateFlow(prefs.getBoolean(KEY_AUTO_PLAY, true))

    /** Whether the next episode starts by itself. On until turned off. */
    val autoPlay: StateFlow<Boolean> = _autoPlay.asStateFlow()

    fun setAutoPlay(enabled: Boolean) {
        prefs.edit().putBoolean(KEY_AUTO_PLAY, enabled).apply()
        _autoPlay.value = enabled
    }

    /** The library open last, as [LibraryRef.saved]. */
    var lastLibrary: LibraryRef?
        get() = prefs.getString(libraryKey, null)?.let(LibraryRef::parse)
        set(value) {
            prefs.edit().putString(libraryKey, value?.saved).apply()
        }

    private companion object {
        const val KEY_AUTO_PLAY = "autoPlay"
    }
}
