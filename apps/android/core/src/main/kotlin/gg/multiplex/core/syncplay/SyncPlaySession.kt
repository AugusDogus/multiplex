package gg.multiplex.core.syncplay

import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.SyncPlayFailure
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import java.net.URLEncoder
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference

/** One open WebSocket. Implementations must be safe to call from any thread. */
interface SyncPlaySocket {
    fun send(text: String): Boolean
    fun close(code: Int, reason: String)
}

interface SyncPlaySocketListener {
    fun onOpen()
    fun onMessage(text: String)
    fun onClosed(code: Int, reason: String)
    fun onFailure(message: String)
}

/** Opens SyncPlay sockets; swapped for an in-memory fake in tests. */
fun interface SyncPlayTransport {
    fun open(url: String, listener: SyncPlaySocketListener): SyncPlaySocket
}

class OkHttpSyncPlayTransport(client: OkHttpClient) : SyncPlayTransport {
    private val socketClient: OkHttpClient = client.newBuilder()
        .followRedirects(false)
        .followSslRedirects(false)
        .build()

    override fun open(url: String, listener: SyncPlaySocketListener): SyncPlaySocket {
        val socket = socketClient.newWebSocket(
            Request.Builder().url(url).build(),
            object : WebSocketListener() {
                override fun onOpen(webSocket: WebSocket, response: Response) = listener.onOpen()
                override fun onMessage(webSocket: WebSocket, text: String) = listener.onMessage(text)
                override fun onClosed(webSocket: WebSocket, code: Int, reason: String) = listener.onClosed(code, reason)
                override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) =
                    listener.onFailure(t.message ?: t.javaClass.simpleName)
            },
        )
        return object : SyncPlaySocket {
            override fun send(text: String) = socket.send(text)
            override fun close(code: Int, reason: String) {
                socket.close(code, reason)
            }
        }
    }
}

data class Seat(val username: String, val isReady: Boolean?)

enum class LinkState { Idle, Connecting, Open, Closed }

/** Everything the Watch Together room UI renders, as one atomically-updated snapshot. */
data class RoomSnapshot(
    val machine: SyncplayMachine,
    val seats: Map<String, Seat>,
    val social: SocialLog,
    val link: LinkState,
)

sealed interface SyncPlayEvent {
    data class Welcome(val username: String) : SyncPlayEvent
    data class Playback(val step: SyncplayStep, val setBy: String?) : SyncPlayEvent
    data class Chat(val message: ChatMessage) : SyncPlayEvent
    data class ReactionBurst(val reaction: Reaction) : SyncPlayEvent
    data class ProtocolError(val message: String) : SyncPlayEvent
    data class Closed(val code: Int, val reason: String) : SyncPlayEvent
}

data class SyncPlayOptions(
    /** SyncPlay WebSocket endpoint, for example `Endpoints.syncplay`. */
    val url: String,
    /** Emulator only: live SyncPlay must never see the Plex token. */
    val token: String?,
    val room: String,
    val username: String,
    val chatMax: Int,
    val reactionMax: Int,
    val drift: DriftConfig = DriftConfig(),
)

/**
 * Direct SyncPlay 1.6.4 peer over a WebSocket. Every inbound frame is decoded at the boundary and
 * reduced into [state]; the playback engine reacts to [SyncPlayEvent.Playback] actions.
 */
class SyncPlaySession(
    private val options: SyncPlayOptions,
    private val transport: SyncPlayTransport,
    private val clock: () -> Long = System::currentTimeMillis,
    /** Measured player position, so heartbeats correct real drift rather than modelled drift. */
    private val localPositionMs: () -> Long? = { null },
) {
    private val _state = MutableStateFlow(
        RoomSnapshot(
            machine = SyncplayMachine(options.username, 0, paused = true, positionMs = 0, lastUpdateMs = clock(), drift = options.drift),
            seats = emptyMap(),
            social = SocialLog(options.chatMax, options.reactionMax),
            link = LinkState.Idle,
        ),
    )
    val state: StateFlow<RoomSnapshot> = _state.asStateFlow()

    private val _events = MutableSharedFlow<SyncPlayEvent>(extraBufferCapacity = 64)
    val events: SharedFlow<SyncPlayEvent> = _events.asSharedFlow()

    private val socket = AtomicReference<SyncPlaySocket?>(null)
    private val pending = AtomicReference<CompletableDeferred<PlexResult<Unit>>?>(null)
    private val counter = AtomicLong(0)

    @Volatile private var authoritative = false

    /**
     * Whether the room has an authoritative timeline: a numbered command, or a live counter-only
     * State (which never carries `commandId`) that is already playing or past the start.
     */
    val hasAuthoritativeState: Boolean get() = authoritative || _state.value.machine.commandId > 0

    /** Connects and resolves once the server answered Hello and sent the room's current State. */
    suspend fun connect(timeoutMs: Long = 8_000): PlexResult<Unit> {
        val ready = CompletableDeferred<PlexResult<Unit>>()
        pending.set(ready)
        _state.update {
            it.copy(
                machine = if (it.machine.authority == Authority.Claimed) it.machine.copy(authority = Authority.Confirmed) else it.machine,
                link = LinkState.Connecting,
            )
        }
        val separator = if ('?' in options.url) '&' else '?'
        val url = options.token?.let { "${options.url}${separator}X-Plex-Token=${URLEncoder.encode(it, Charsets.UTF_8)}" } ?: options.url
        socket.getAndSet(transport.open(url, Listener()))?.close(1000, "Reconnecting")
        return withTimeoutOrNull(timeoutMs) { ready.await() } ?: run {
            socket.getAndSet(null)?.close(1000, "Connect timed out")
            _state.update { it.copy(link = LinkState.Closed) }
            PlexResult.err(
                PlexError.SyncPlay(
                    SyncPlayFailure.Timeout,
                    "SyncPlay did not answer Hello for room ${options.room} within ${timeoutMs}ms. Check the SyncPlay endpoint is reachable, then retry.",
                ),
            )
        }
    }

    fun seek(positionMs: Long): PlexResult<SyncplayStep> = command(SyncplayEvent.LocalSeek(clock(), positionMs))

    fun setPaused(paused: Boolean, positionMs: Long): PlexResult<SyncplayStep> =
        command(if (paused) SyncplayEvent.LocalPause(clock(), positionMs) else SyncplayEvent.LocalPlay(clock(), positionMs))

    fun setReady(isReady: Boolean): PlexResult<Unit> = send(Frames.ready(isReady))

    fun refreshSeats(): PlexResult<Unit> = send(Frames.list())

    fun sendChat(body: String): PlexResult<Unit> = send(Frames.chat(nextId(), body, clock()))

    fun react(emoji: String): PlexResult<Unit> = send(Frames.reaction(nextId(), emoji, clock()))

    fun close() {
        socket.getAndSet(null)?.close(1000, "Left room")
        _state.update { it.copy(link = LinkState.Closed) }
    }

    private fun nextId() = "${options.username}-${clock()}-${counter.incrementAndGet()}"

    private fun send(frame: String): PlexResult<Unit> {
        val open = socket.get()
        if (open == null || _state.value.link != LinkState.Open || !open.send(frame)) {
            return PlexResult.err(
                PlexError.SyncPlay(
                    SyncPlayFailure.NotConnected,
                    "Not connected to room ${options.room}; the action was not sent. Reconnect, then retry.",
                ),
            )
        }
        return PlexResult.ok(Unit)
    }

    private fun command(event: SyncplayEvent): PlexResult<SyncplayStep> {
        val preview = _state.value.machine.step(event)
        val action = preview.action
        if (action is SyncplayAction.Broadcast) {
            val sent = send(Frames.state(action.commandId, action.paused, action.positionMs, doSeek = true, nowMs = clock()))
            if (sent is PlexResult.Err) return sent
        }
        var step: SyncplayStep? = null
        _state.update { snapshot ->
            step = null
            snapshot.machine.step(event).also { step = it }.let { snapshot.copy(machine = it.machine) }
        }
        val applied = step ?: return PlexResult.err(PlexError.SyncPlay(SyncPlayFailure.NotConnected, "Local command was not applied."))
        _events.tryEmit(SyncPlayEvent.Playback(applied, options.username))
        return PlexResult.ok(applied)
    }

    /** Reduces one decoded frame. Internal so tests can drive it without a socket. */
    internal fun receive(frame: InboundFrame) {
        when (frame) {
            is InboundFrame.Hello -> {
                _events.tryEmit(SyncPlayEvent.Welcome(frame.username))
            }
            is InboundFrame.State -> {
                val now = clock()
                // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
                if (frame.commandId == null || frame.serverAck > 0) {
                    socket.get()?.send(Frames.serverAck(frame.serverAck, frame.paused, frame.positionMs, frame.ping, now))
                }
                val started = frame.commandId?.let { it > 0 } ?: (!frame.paused || frame.positionMs > 0)
                if (started) authoritative = true
                var step: SyncplayStep? = null
                _state.update { snapshot ->
                    // A CAS retry must not leak a step computed against a stale snapshot.
                    step = null
                    val event = remoteEvent(snapshot.machine, frame, now) ?: return@update snapshot
                    val next = snapshot.machine.step(event)
                    step = next
                    snapshot.copy(machine = next.machine)
                }
                val applied = step ?: return
                _events.tryEmit(SyncPlayEvent.Playback(applied, frame.setBy))
            }
            is InboundFrame.Presence -> _state.update { snapshot ->
                var seats = snapshot.seats - frame.left.toSet()
                frame.joined.filterNot(seats::containsKey).forEach { seats = seats + (it to Seat(it, null)) }
                frame.ready?.let { (name, ready) -> seats = seats + (name to Seat(name, ready)) }
                snapshot.copy(seats = seats)
            }
            is InboundFrame.Members -> _state.update { snapshot ->
                if (frame.room != options.room) snapshot else snapshot.copy(seats = frame.members.mapValues { (name, ready) -> Seat(name, ready) })
            }
            is InboundFrame.Chat -> {
                var inserted = false
                _state.update { snapshot ->
                    val next = snapshot.social.pushChat(frame.message)
                    inserted = next !== snapshot.social
                    snapshot.copy(social = next)
                }
                if (inserted) _events.tryEmit(SyncPlayEvent.Chat(frame.message))
            }
            is InboundFrame.ReactionFrame -> {
                var inserted = false
                _state.update { snapshot ->
                    val next = snapshot.social.pushReaction(frame.reaction)
                    inserted = next !== snapshot.social
                    snapshot.copy(social = next)
                }
                if (inserted) _events.tryEmit(SyncPlayEvent.ReactionBurst(frame.reaction))
            }
            is InboundFrame.ServerError -> _events.tryEmit(SyncPlayEvent.ProtocolError("Server rejected a frame: ${frame.detail}"))
            is InboundFrame.Malformed -> _events.tryEmit(SyncPlayEvent.ProtocolError(frame.detail))
            is InboundFrame.Ping -> socket.get()?.send(Frames.pong(frame.value))
            InboundFrame.Pong -> Unit
        }
    }

    /**
     * Arbiter event for a State frame, or null when a counter-only frame carries nothing new.
     * Live counter-only frames: a server counter means a peer changed playback; a client counter
     * acknowledges our own command; anything else is a heartbeat for the current state.
     */
    private fun remoteEvent(machine: SyncplayMachine, frame: InboundFrame.State, now: Long): SyncplayEvent.RemoteState? {
        val measured = localPositionMs()
        val (from, commandId) = when {
            frame.commandId != null -> frame.setBy to frame.commandId
            frame.serverAck > 0 -> frame.setBy to machine.commandId + 1
            frame.clientAck > 0 -> if (frame.clientAck == machine.commandId) options.username to machine.commandId else return null
            machine.authority == Authority.Claimed -> return null
            else -> frame.setBy to machine.commandId
        }
        return SyncplayEvent.RemoteState(now, from, commandId, frame.paused, frame.positionMs, measured)
    }

    private inner class Listener : SyncPlaySocketListener {
        @Volatile private var welcomed = false

        override fun onOpen() {
            socket.get()?.let {
                it.send(Frames.hello(options.username, options.room))
                it.send(Frames.list())
            }
        }

        override fun onMessage(text: String) {
            val frame = Frames.decode(text, clock())
            receive(frame)
            if (frame is InboundFrame.Hello) welcomed = true
            // The server answers Hello with the room's current State; then we are in sync.
            if (welcomed && frame is InboundFrame.State) {
                _state.update { it.copy(link = LinkState.Open) }
                pending.getAndSet(null)?.complete(PlexResult.ok(Unit))
            }
        }

        override fun onClosed(code: Int, reason: String) = finish(code, reason)

        override fun onFailure(message: String) = finish(1006, message)

        private fun finish(code: Int, reason: String) {
            _state.update { it.copy(link = LinkState.Closed) }
            pending.getAndSet(null)?.complete(
                PlexResult.err(
                    PlexError.SyncPlay(
                        SyncPlayFailure.ConnectFailed,
                        "SyncPlay closed before joining room ${options.room} (code $code${if (reason.isEmpty()) "" else ": $reason"}). " +
                            "Join the room over Watch Together first, then retry.",
                    ),
                ),
            )
            _events.tryEmit(SyncPlayEvent.Closed(code, reason))
        }
    }
}
