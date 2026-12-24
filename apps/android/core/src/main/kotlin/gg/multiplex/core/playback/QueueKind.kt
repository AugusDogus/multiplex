package gg.multiplex.core.playback

/** What a queue holds. Music queues behind music and video behind video, never mixed. */
enum class QueueKind(private val types: Set<String>) {
    Music(setOf("track", "album")),
    Video(setOf("movie", "show", "season", "episode", "clip"));

    /** Whether an item of [type] can queue here, itself or as the tracks or episode it stands for. */
    fun accepts(type: String): Boolean = type in types

    companion object {
        fun of(track: MediaTrack): QueueKind = when (track) {
            MediaTrack.Audio -> Music
            MediaTrack.Video -> Video
        }
    }
}
