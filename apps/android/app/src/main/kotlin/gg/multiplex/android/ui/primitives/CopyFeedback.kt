package gg.multiplex.android.ui.primitives

/**
 * Inline confirmation on a copy button: [Copied] for [HOLD_MS] after each copy, then back to
 * [Idle]. Every copy bumps [Copied.serial], so a repeated tap restarts the hold and a stale
 * timer from an earlier copy cannot clear the newer confirmation.
 */
sealed interface CopyFeedback {
    data object Idle : CopyFeedback
    data class Copied(val serial: Int) : CopyFeedback

    /** The state after another successful copy. */
    fun copied(): CopyFeedback = Copied(((this as? Copied)?.serial ?: 0) + 1)

    /** The state once the hold for copy [serial] ends; a newer copy keeps its confirmation. */
    fun expired(serial: Int): CopyFeedback = if (this is Copied && this.serial == serial) Idle else this

    companion object {
        /** How long the button reads "Copied" before it offers to copy again. */
        const val HOLD_MS = 2_000L
    }
}
