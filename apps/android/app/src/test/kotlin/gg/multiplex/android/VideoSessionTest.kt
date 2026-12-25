package gg.multiplex.android

import android.os.Bundle
import android.util.Rational
import androidx.lifecycle.Lifecycle
import androidx.media3.session.MediaSession
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackProblem
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.keepsAwake
import gg.multiplex.core.playback.MediaTrack
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf

/** What a playing video asks of the phone around it: the screen, the notification and picture-in-picture. */
@RunWith(RobolectricTestRunner::class)
class VideoSessionTest {
    private val video = PlaybackStatus.Active(
        NowPlaying("1", "Heat", null, null, MediaTrack.Video, live = false),
        positionMs = 60_000,
        durationMs = 6_000_000,
        paused = false,
        buffering = false,
        rate = 1f,
        hasNext = false,
        sampledAtMs = 0,
    )
    private val song = video.copy(nowPlaying = video.nowPlaying.copy(track = MediaTrack.Audio))

    @Test
    fun `the screen stays on for a video until it is paused or fails`() {
        assertTrue(keepsAwake(video))
        assertTrue("still being watched", keepsAwake(video.copy(buffering = true)))
        assertFalse(keepsAwake(video.copy(paused = true)))
        assertFalse(keepsAwake(video.copy(error = PlaybackProblem.LostConnection)))
        assertFalse(keepsAwake(song))
    }

    @Test
    fun `closing picture-in-picture stops a video and expanding it does not`() {
        assertTrue(PictureInPicture.closedOnVideo(Lifecycle.State.CREATED, video))
        assertFalse(PictureInPicture.closedOnVideo(Lifecycle.State.STARTED, video))
        assertFalse(PictureInPicture.closedOnVideo(Lifecycle.State.RESUMED, video))
        assertFalse("music plays on", PictureInPicture.closedOnVideo(Lifecycle.State.CREATED, song))
        assertFalse(PictureInPicture.closedOnVideo(Lifecycle.State.CREATED, PlaybackStatus.Idle))
    }

    @Test
    fun `the picture-in-picture window takes the video's shape within Android's limits`() {
        assertNull(PictureInPicture.aspect(null))
        assertEquals(Rational(4, 3).toFloat(), PictureInPicture.aspect(4f / 3)?.toFloat() ?: 0f, 0.001f)
        assertEquals(Rational(239, 100), PictureInPicture.aspect(2.76f))
        assertEquals(Rational(100, 239), PictureInPicture.aspect(0.3f))
    }

    @Test
    fun `the media notification opens the app`() {
        val service = Robolectric.buildService(PlaybackService::class.java).create()
        val controller = MediaSession.ControllerInfo.createTestOnlyControllerInfo("test", 0, 0, 0, 0, true, Bundle.EMPTY, true)
        val opens = shadowOf(service.get().onGetSession(controller)?.sessionActivity)
        assertTrue(opens.isActivity)
        assertTrue(opens.isImmutable)
        assertEquals(MainActivity::class.java.name, opens.savedIntent.component?.className)
        service.destroy()
    }
}
