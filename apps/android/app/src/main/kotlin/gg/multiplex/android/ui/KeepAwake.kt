package gg.multiplex.android.ui

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.ui.platform.LocalView
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.playback.MediaTrack

/** Someone is watching while a video plays or fills its buffer. Music needs no screen, and a video that failed has stopped. */
internal fun keepsAwake(status: PlaybackStatus.Active): Boolean =
    status.nowPlaying.track == MediaTrack.Video && !status.paused && status.error == null

/** The screen stays on while a video plays, and may sleep once it is paused. */
@Composable
internal fun KeepAwake(status: PlaybackStatus.Active) {
    val view = LocalView.current
    val on = keepsAwake(status)
    DisposableEffect(view, on) {
        view.keepScreenOn = on
        onDispose { view.keepScreenOn = false }
    }
}
