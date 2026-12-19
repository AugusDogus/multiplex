package gg.multiplex.android.ui.primitives

import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Send
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.Reaction
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat
import gg.multiplex.tokens.MultiplexTokens
import kotlin.math.cos
import kotlin.math.sin

/** Typed reaction names on the wire, rendered as glyphs locally. */
enum class ReactionKind(val wire: String, val glyph: String) {
    Popcorn("popcorn", "\uD83C\uDF7F"),
    Laugh("laugh", "\uD83D\uDE02"),
    Heart("heart", "\u2764\uFE0F"),
    Wow("wow", "\uD83D\uDE2E"),
    Fire("fire", "\uD83D\uDD25"),
    ;

    companion object {
        fun glyph(wire: String): String = entries.firstOrNull { it.wire == wire }?.glyph ?: wire
    }
}

/** Watch Together room: seats with ready state, bounded chat, reactions with particle bursts. */
@Composable
fun MultiplexRoom(
    title: String,
    snapshot: RoomSnapshot,
    localUsername: String,
    onReady: (Boolean) -> Unit,
    onSend: (String) -> Unit,
    onReact: (ReactionKind) -> Unit,
    onLeave: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val palette = Multiplex.palette
    val spacing = Multiplex.spacing
    val avatar = Multiplex.viewport.vh(MultiplexTokens.Primitive.RoomAvatarVh)
    Box(modifier) {
        Column(Modifier.padding(spacing.gutter), verticalArrangement = Arrangement.spacedBy(spacing.half)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Column(Modifier.weight(1f)) {
                    Text(title, style = MaterialTheme.typography.titleLarge, color = palette.textPrimary)
                    val (label, color) = when (snapshot.link) {
                        LinkState.Open -> "In sync" to palette.syncActive
                        LinkState.Connecting -> "Connecting" to palette.warning
                        LinkState.Idle, LinkState.Closed -> "Offline" to palette.offline
                    }
                    Text(label, style = MaterialTheme.typography.labelMedium, color = color)
                }
                TextButton(onClick = onLeave) { Text("Leave") }
            }
            LazyRow(horizontalArrangement = Arrangement.spacedBy(spacing.half)) {
                items(snapshot.seats.values.take(MultiplexTokens.Primitive.RoomSeatsMax), key = Seat::username) { seat ->
                    SeatView(seat, avatar, isLocal = seat.username == localUsername)
                }
            }
            val ready = snapshot.seats[localUsername]?.isReady == true
            FilledTonalButton(onClick = { onReady(!ready) }) { Text(if (ready) "Not ready" else "I'm ready") }
            RoomChat(snapshot, onSend, onReact)
        }
        ReactionBursts(snapshot.social.reactions.takeLast(MultiplexTokens.Primitive.ReactionMaxConcurrent), Modifier.align(Alignment.BottomEnd))
    }
}

@Composable
internal fun ColumnScope.RoomChat(
    snapshot: RoomSnapshot,
    onSend: (String) -> Unit,
    onReact: (ReactionKind) -> Unit,
) {
    val spacing = Multiplex.spacing
    LazyRow(horizontalArrangement = Arrangement.spacedBy(spacing.quarter)) {
        items(ReactionKind.entries) { kind ->
            TextButton(onClick = { onReact(kind) }) { Text(kind.glyph, style = MaterialTheme.typography.titleLarge) }
        }
    }
    ChatLog(snapshot, Modifier.weight(1f, fill = false))
    ChatInput(onSend)
}

@Composable
private fun SeatView(seat: Seat, size: Dp, isLocal: Boolean) {
    val palette = Multiplex.palette
    val ring = when (seat.isReady) {
        true -> palette.syncActive
        false -> palette.warning
        null -> palette.offline
    }
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Box(
            Modifier.size(size).clip(CircleShape).background(if (isLocal) palette.host else palette.surface4)
                .border(MultiplexTokens.Focus.OutlineWidth, ring, CircleShape),
            contentAlignment = Alignment.Center,
        ) {
            Text(seat.username.take(1).uppercase(), style = MaterialTheme.typography.titleMedium, color = palette.onState)
        }
        Text(seat.username, style = MaterialTheme.typography.labelMedium, color = palette.textSecondary, maxLines = 1)
    }
}

@Composable
private fun ChatLog(snapshot: RoomSnapshot, modifier: Modifier) {
    val palette = Multiplex.palette
    val messages = snapshot.social.messages
    val state = rememberLazyListState()
    LaunchedEffect(messages.size) { if (messages.isNotEmpty()) state.animateScrollToItem(messages.lastIndex) }
    LazyColumn(modifier.fillMaxWidth(), state = state, verticalArrangement = Arrangement.spacedBy(Multiplex.spacing.quarter)) {
        items(messages, key = { it.id }) { message ->
            Column {
                Text(message.author, style = MaterialTheme.typography.labelMedium, color = palette.accent)
                Text(message.body, style = MaterialTheme.typography.bodyMedium, color = palette.textPrimary)
            }
        }
    }
}

@Composable
private fun ChatInput(onSend: (String) -> Unit) {
    var draft by remember { mutableStateOf("") }
    Row(verticalAlignment = Alignment.CenterVertically) {
        OutlinedTextField(draft, { draft = it }, Modifier.weight(1f), placeholder = { Text("Say something") }, singleLine = true)
        IconButton(
            onClick = {
                val body = draft.trim()
                if (body.isNotEmpty()) onSend(body)
                draft = ""
            },
        ) { Icon(Icons.AutoMirrored.Filled.Send, "Send message", tint = Multiplex.palette.accent) }
    }
}

/** Radial particle burst per reaction, bounded by `ReactionMaxConcurrent`; static under reduced motion. */
@Composable
private fun ReactionBursts(reactions: List<Reaction>, modifier: Modifier) {
    val reduced = Multiplex.env.reducedMotion
    val radius = Multiplex.viewport.vh(MultiplexTokens.Primitive.RoomAvatarVh) * 2
    Box(modifier.padding(Multiplex.spacing.gutter)) {
        reactions.forEach { reaction ->
            key(reaction.id) {
                val progress = remember { Animatable(if (reduced) 1f else 0f) }
                LaunchedEffect(Unit) {
                    if (!reduced) progress.animateTo(1f, tween(MultiplexTokens.Primitive.ReactionDurationMs))
                }
                val particles = MultiplexTokens.Primitive.ReactionParticles
                repeat(particles) { i ->
                    val angle = Math.PI * i / (particles - 1)
                    Text(
                        ReactionKind.glyph(reaction.emoji),
                        textAlign = TextAlign.Center,
                        modifier = Modifier.graphicsLayer {
                            val distance = radius.toPx() * progress.value
                            translationX = (-cos(angle) * distance).toFloat()
                            translationY = (-sin(angle) * distance).toFloat()
                            alpha = 1f - progress.value
                        },
                    )
                }
            }
        }
    }
}

