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
import kotlinx.coroutines.flow.updateAndGet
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

    /**
     * Drops the connection at once, without a closing handshake. A silent blackhole never answers
     * a close frame, so a graceful close would hold the dead socket until the OS gives up.
     */
    fun cancel() = close(LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE, "Heartbeat timeout")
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

                // OkHttp waits for our half of the closing handshake before it calls onClosed; without it a closed room looks connected.
                override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
                    listener.onClosed(code, reason)
                    webSocket.close(1000, null)
                }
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

            override fun cancel() = socket.cancel()
        }
    }
}

data class Seat(val username: String, val isReady: Boolean?)

enum class LinkState { Idle, Connecting, Open, Closed }

/** Everything the Watch Together room UI renders, as one atomically-updated snapshot. */
data class RoomSnapshot(
    val machine: SyncplayMachine,
    val seats: Map<String, Seat>,
    val link: LinkState,
    /** The last arbiter state the server confirmed; a dropped claim rolls [machine] back to it. */
    val confirmed: SyncplayMachine = machine,
    /** Whether the link has opened before, so a later [LinkState.Connecting] is a reconnect. */
    val joinedBefore: Boolean = false,
) {
    /** Advances the arbiter, remembering every server-confirmed state. */
    fun withMachine(next: SyncplayMachine): RoomSnapshot =
        copy(machine = next, confirmed = if (next.authority == Authority.Confirmed) next else confirmed)

    /**
     * This connection's name in the room, from the server's Hello. It is not the one asked for when
     * another device of the same person, or our own lost connection, still has that.
     */
    fun joinedAs(username: String): RoomSnapshot =
        copy(machine = machine.copy(localDeviceId = username), confirmed = confirmed.copy(localDeviceId = username))

    /**
     * Rolls an unacknowledged local claim back to the last server-confirmed state. The claim
     * belonged to a socket that is gone, so the room's replayed State on reconnect (which never
     * saw it) must not be rejected as stale.
     */
    fun droppingClaims(): RoomSnapshot = if (machine.authority == Authority.Claimed) copy(machine = confirmed) else this
}

/**
 * How a session settles local claims when its socket goes away. Only [RollBack] is correct;
 * [KeepStale] is the pre-watchdog behaviour (confirm the claim locally and keep its commandId),
 * which Tear plants as `stale-claim-survives-blackhole` to prove its model catches it.
 */
internal enum class ClaimRecovery { RollBack, KeepStale }

sealed interface SyncPlayEvent {
    data class Playback(val step: SyncplayStep, val setBy: String?) : SyncPlayEvent
    data class ProtocolError(val details: String) : SyncPlayEvent
    data class Closed(val code: Int, val reason: String) : SyncPlayEvent
}

data class SyncPlayOptions(
    /** SyncPlay WebSocket endpoint, for example `Endpoints.syncplay`. */
    val url: String,
    /** Emulator only: live SyncPlay must never see the Plex token. */
    val token: String?,
    val room: String,
    /** The name to ask for. The server answers `Hello` with the one it gave: [SyncplayMachine.localDeviceId]. */
    val username: String,
    /** `server://...` of what the room plays, announced with `Set.file` after `Hello`. */
    val sourceUri: String? = null,
    val drift: DriftConfig = DriftConfig(),
    val liveness: LivenessConfig = LivenessConfig(),
)

/**
 * Direct SyncPlay 1.6.4 peer over a WebSocket. Every inbound frame is decoded at the boundary and
 * reduced into [state]; the playback engine reacts to [SyncPlayEvent.Playback] actions.
 *
 * The [SyncPlayWire] follows the URL: live Plex hosts only ever receive `Hello`, `List`, `Set` and
 * counter-only `State` frames; JSON `Ping`/`Pong` and `commandId` stay on the emulator.
 *
 * While the link is open a [LivenessWatchdog] watches for a silent blackhole (a peer that stops
 * sending without FIN or RST): after [LivenessConfig.idlePingMs] of silence it probes ([Frames.probe]),
 * and when that goes unanswered it cancels the socket, rolls back unacknowledged claims and emits
 * [SyncPlayEvent.Closed] with [LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE] so the caller reconnects.
 */
class SyncPlaySession(
    private val options: SyncPlayOptions,
    private val transport: SyncPlayTransport,
    private val clock: () -> Long = System::currentTimeMillis,
    /** Measured player position, so heartbeats correct real drift rather than modelled drift. */
    private val localPositionMs: () -> Long? = { null },
    private val scheduler: LivenessScheduler = LivenessScheduler.Daemon,
) {
    /** Which dialect this session speaks, from [SyncPlayOptions.url]. */
    val wire: SyncPlayWire = SyncPlayWire.of(options.url)

    private val _state = MutableStateFlow(
        RoomSnapshot(
            machine = SyncplayMachine(options.username, 0, paused = true, positionMs = 0, lastUpdateMs = clock(), drift = options.drift),
            seats = emptyMap(),
            link = LinkState.Idle,
        ),
    )
    val state: StateFlow<RoomSnapshot> = _state.asStateFlow()

    private val _events = MutableSharedFlow<SyncPlayEvent>(extraBufferCapacity = 64)
    val events: SharedFlow<SyncPlayEvent> = _events.asSharedFlow()

    /** One socket generation. Callbacks from an older generation are ignored. */
    private class Link(val generation: Long, val socket: SyncPlaySocket)

    private val lock = Any()
    private val generation = AtomicLong(0)
    private val link = AtomicReference<Link?>(null)
    private val pending = AtomicReference<CompletableDeferred<PlexResult<Unit>>?>(null)
    private val liveness = AtomicReference<LivenessWatchdog?>(null)
    private val latency = AtomicReference(Latency())
    private val wakeup = AtomicReference<LivenessWakeup?>(null)

    /** Test seam for Tear's planted `stale-claim-survives-blackhole`; production always rolls back. */
    @Volatile internal var claimRecovery: ClaimRecovery = ClaimRecovery.RollBack

    @Volatile private var authoritative = false

    /** Set by [close], under [lock]. The caller has left the room, so a connect it still had on the way opens nothing. */
    private var left = false

    /**
     * Whether the room has an authoritative timeline: a numbered command, or a live counter-only
     * State (which never carries `commandId`) that is already playing or past the start.
     */
    val hasAuthoritativeState: Boolean get() = authoritative || _state.value.machine.commandId > 0

    /** Connects and resolves once the server answered Hello and sent the room's current State. */
    suspend fun connect(timeoutMs: Long = 8_000): PlexResult<Unit> {
        val ready = CompletableDeferred<PlexResult<Unit>>()
        val mine = synchronized(lock) {
            if (left) return notJoined(1000, "the room was left")
            val next = generation.incrementAndGet()
            disarm()
            pending.set(ready)
            latency.set(Latency())
            link.getAndSet(null)?.socket?.close(1000, "Reconnecting")
            _state.update { recover(it).copy(link = LinkState.Connecting) }
            next
        }
        val separator = if ('?' in options.url) '&' else '?'
        val url = options.token?.let { "${options.url}${separator}X-Plex-Token=${URLEncoder.encode(it, Charsets.UTF_8)}" } ?: options.url
        val listener = Listener(mine)
        val opened = transport.open(url, listener)
        val current = synchronized(lock) { (generation.get() == mine).also { if (it) link.set(Link(mine, opened)) } }
        if (!current) {
            opened.close(1000, "Superseded")
            return notJoined(1000, "superseded by a newer connect")
        }
        listener.attach(opened)
        return withTimeoutOrNull(timeoutMs) { ready.await() } ?: run {
            synchronized(lock) {
                if (generation.get() == mine) {
                    generation.incrementAndGet()
                    link.getAndSet(null)?.socket?.close(1000, "Connect timed out")
                    pending.compareAndSet(ready, null)
                    _state.update { recover(it).copy(link = LinkState.Closed) }
                }
            }
            PlexResult.err(
                PlexError.SyncPlay(
                    SyncPlayFailure.Timeout,
                    "The Watch Together room did not answer in time. Your video is still here. Check your connection, then join the room again.",
                    "SyncPlay did not answer Hello for room ${options.room} within ${timeoutMs}ms",
                ),
            )
        }
    }

    fun seek(positionMs: Long): PlexResult<SyncplayStep> = command(SyncplayEvent.LocalSeek(clock(), positionMs))

    fun setPaused(paused: Boolean, positionMs: Long): PlexResult<SyncplayStep> =
        command(if (paused) SyncplayEvent.LocalPause(clock(), positionMs) else SyncplayEvent.LocalPlay(clock(), positionMs))

    fun setReady(isReady: Boolean): PlexResult<Unit> = send(Frames.ready(isReady))

    /** Leaves the room for good and ends a [connect] still waiting. No [SyncPlayEvent.Closed] follows: the caller asked for it. */
    fun close() {
        synchronized(lock) {
            left = true
            generation.incrementAndGet()
            disarm()
            link.getAndSet(null)?.socket?.close(1000, "Left room")
            _state.update { recover(it).copy(link = LinkState.Closed) }
            pending.getAndSet(null)?.complete(notJoined(1000, "the room was left"))
        }
    }

    private fun recover(snapshot: RoomSnapshot): RoomSnapshot = when (claimRecovery) {
        ClaimRecovery.RollBack -> snapshot.droppingClaims()
        ClaimRecovery.KeepStale ->
            if (snapshot.machine.authority == Authority.Claimed) snapshot.copy(machine = snapshot.machine.copy(authority = Authority.Confirmed)) else snapshot
    }

    private fun notJoined(code: Int, reason: String): PlexResult<Unit> = PlexResult.err(
        PlexError.SyncPlay(
            SyncPlayFailure.ConnectFailed,
            "The Watch Together room could not be joined. It may have ended. Your video is still here. Try again, or ask the host for a new room.",
            "SyncPlay closed before joining room ${options.room} (code $code${if (reason.isEmpty()) "" else ": $reason"})",
        ),
    )

    private fun socketOf(mine: Long): SyncPlaySocket? = link.get()?.takeIf { it.generation == mine }?.socket

    /** Starts watching an open link; the first probe is due after [LivenessConfig.idlePingMs]. */
    private fun arm(mine: Long) {
        synchronized(lock) {
            if (generation.get() != mine || liveness.get() != null) return
            liveness.set(LivenessWatchdog.start(options.liveness, clock()))
            schedule(mine, options.liveness.idlePingMs)
        }
    }

    private fun disarm() {
        liveness.set(null)
        wakeup.getAndSet(null)?.cancel()
    }

    private fun schedule(mine: Long, delayMs: Long) {
        wakeup.getAndSet(scheduler.schedule(delayMs) { wake(mine) })?.cancel()
    }

    private fun wake(mine: Long) {
        val expired = synchronized(lock) { pollLiveness(mine) } ?: return
        teardown(
            mine,
            LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE,
            "Heartbeat timeout: no SyncPlay frame for ${expired.silentMs}ms, including the answer to a Ping probe. " +
                "The connection was dropped; reconnect to rejoin room ${options.room}.",
            cancelSocket = true,
        )
    }

    /** Advances the watchdog of generation [mine]; returns its expiry, else schedules the next wake. Holds [lock]. */
    private fun pollLiveness(mine: Long): LivenessVerdict.Expired? {
        if (generation.get() != mine) return null
        val now = clock()
        while (true) {
            val current = liveness.get() ?: return null
            val step = current.poll(now)
            // An inbound frame may reset the watchdog concurrently; never overwrite that reset.
            if (!liveness.compareAndSet(current, step.watchdog)) continue
            when (val verdict = step.verdict) {
                LivenessVerdict.Alive -> Unit
                LivenessVerdict.Probe -> socketOf(mine)?.send(Frames.probe(wire, now))
                is LivenessVerdict.Expired -> return verdict
            }
            schedule(mine, step.watchdog.deadlineMs - now)
            return null
        }
    }

    /**
     * Ends socket generation [mine] once: unacknowledged claims roll back to the last confirmed
     * state, a pending connect fails, and listeners hear [SyncPlayEvent.Closed].
     */
    private fun teardown(mine: Long, code: Int, reason: String, cancelSocket: Boolean) {
        synchronized(lock) {
            if (generation.get() != mine) return
            generation.incrementAndGet()
            disarm()
            val dropped = link.getAndSet(null)
            if (cancelSocket) dropped?.socket?.cancel()
            _state.update { recover(it).copy(link = LinkState.Closed) }
            pending.getAndSet(null)?.complete(notJoined(code, reason))
        }
        _events.tryEmit(SyncPlayEvent.Closed(code, reason))
    }

    private fun send(frame: String): PlexResult<Unit> {
        val open = link.get()?.socket
        if (open == null || _state.value.link != LinkState.Open || !open.send(frame)) {
            return PlexResult.err(
                PlexError.SyncPlay(
                    SyncPlayFailure.NotConnected,
                    "You are not connected to the room right now, so the others did not see that. Reconnect from the room, then try again.",
                    "Not connected to room ${options.room}",
                ),
            )
        }
        return PlexResult.ok(Unit)
    }

    private fun command(event: SyncplayEvent): PlexResult<SyncplayStep> {
        val preview = _state.value.machine.step(event)
        val action = preview.action
        if (action is SyncplayAction.Broadcast) {
            val sent = send(Frames.state(action.commandId, action.paused, action.positionMs, doSeek = true, nowMs = clock(), wire = wire))
            if (sent is PlexResult.Err) return sent
        }
        var step: SyncplayStep? = null
        _state.update { snapshot ->
            step = null
            snapshot.machine.step(event).also { step = it }.let { snapshot.withMachine(it.machine) }
        }
        val applied = step ?: return PlexResult.err(PlexError.SyncPlay(SyncPlayFailure.NotConnected, "The room did not take that. Try again."))
        _events.tryEmit(SyncPlayEvent.Playback(applied, applied.machine.localDeviceId))
        return PlexResult.ok(applied)
    }

    /** Reduces one decoded frame. Internal so tests can drive it without a socket. */
    internal fun receive(received: InboundFrame) {
        // The room played on while a playing frame was on its way.
        val frame = if (received is InboundFrame.State) {
            val measured = latency.updateAndGet { it.measure(received.ping, clock()) }
            if (received.paused) received else received.copy(positionMs = received.positionMs + measured.forwardMs.toLong())
        } else {
            received
        }
        when (frame) {
            is InboundFrame.Hello -> {
                _state.update { it.joinedAs(frame.username) }
                // As Plex clients do: the roster (live only; the emulator got it with Hello) and what we play.
                val socket = link.get()?.socket
                if (wire == SyncPlayWire.Live) socket?.send(Frames.list())
                options.sourceUri?.let { socket?.send(Frames.file(it)) }
            }
            is InboundFrame.State -> {
                val now = clock()
                val machine = _state.value.machine
                val again = machine.authority == Authority.Claimed && frame.serverAck > 0 && frame.clientAck < machine.commandId && isOurs(machine, frame)
                if (again) {
                    // The server ignores us until it is acknowledged, so it has dropped every claim since
                    // the one that comes back here. The acknowledgement carries the newest.
                    val claim = _state.updateAndGet { it.copy(machine = it.machine.sentAgain(now)) }.machine
                    val ping = latency.get().answer(frame.ping)
                    link.get()?.socket?.send(
                        Frames.state(claim.commandId, claim.paused, claim.positionMs, doSeek = true, nowMs = now, wire = wire, server = frame.serverAck, ping = ping),
                    )
                }
                // Answer every counter-only tick (and server changes) so the live server keeps us in sync.
                else if (frame.commandId == null || frame.serverAck > 0) {
                    // A peer's change moves this player too, so its old position means nothing yet.
                    val measured = if (frame.serverAck > 0) null else localPositionMs()
                    val reported = _state.value.machine.reportedPositionMs(frame.positionMs, frame.paused, measured)
                    link.get()?.socket?.send(Frames.serverAck(frame.serverAck, frame.paused, reported, latency.get().answer(frame.ping), now))
                }
                val started = frame.commandId?.let { it > 0 } ?: (!frame.paused || frame.positionMs > 0)
                if (started) authoritative = true
                var step: SyncplayStep? = null
                _state.update { snapshot ->
                    // A CAS retry must not leak a step computed against a stale snapshot.
                    step = null
                    val settled = settle(snapshot.machine, frame, now)
                    val event = remoteEvent(settled, frame, now) ?: return@update snapshot
                    val next = settled.step(event)
                    step = next
                    snapshot.withMachine(next.machine)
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
            is InboundFrame.ServerError -> _events.tryEmit(SyncPlayEvent.ProtocolError("Server rejected a frame: ${frame.detail}"))
            is InboundFrame.Malformed -> _events.tryEmit(SyncPlayEvent.ProtocolError(frame.detail))
            // Live Plex never sends a JSON Ping, and rejects a Pong; only the emulator is answered.
            is InboundFrame.Ping -> if (wire == SyncPlayWire.Emulator) link.get()?.socket?.send(Frames.pong(frame.value))
            InboundFrame.Pong -> Unit
        }
    }

    /** Whether [frame] is the receipt for a change of ours, which the server sends to everybody. */
    private fun isOurs(machine: SyncplayMachine, frame: InboundFrame.State): Boolean =
        frame.clientAck > 0 && frame.setBy == machine.localDeviceId

    /**
     * Gives up a claim whose receipt never came, so that it does not keep us apart: from here on
     * [frame], a tick, counts. Its counter stays used, so a late receipt never passes for the next one's.
     */
    private fun settle(machine: SyncplayMachine, frame: InboundFrame.State, now: Long): SyncplayMachine {
        val numbered = frame.commandId ?: machine.commandId
        val isReceipt = frame.serverAck > 0 || frame.clientAck == machine.commandId
        return if (isReceipt || numbered > machine.commandId || !machine.isUnanswered(now)) machine else machine.copy(commandId = numbered, authority = Authority.Confirmed)
    }

    /**
     * Arbiter event for a State frame, or null when a counter-only frame carries nothing new.
     * Live counter-only frames: a client counter acknowledges our own command, also when the server
     * sends that change to everybody with its own counter; any other server counter means a peer
     * changed playback; anything else is a heartbeat for the current state.
     */
    private fun remoteEvent(machine: SyncplayMachine, frame: InboundFrame.State, now: Long): SyncplayEvent.RemoteState? {
        val measured = localPositionMs()
        val (from, commandId) = when {
            frame.commandId != null -> frame.setBy to frame.commandId
            frame.serverAck > 0 && !isOurs(machine, frame) -> frame.setBy to machine.commandId + 1
            frame.clientAck > 0 -> if (frame.clientAck == machine.commandId) machine.localDeviceId to machine.commandId else return null
            machine.authority == Authority.Claimed -> return null
            else -> frame.setBy to machine.commandId
        }
        return SyncplayEvent.RemoteState(now, from, commandId, frame.paused, frame.positionMs, measured)
    }

    /** Callbacks of socket generation [mine]; once a newer generation exists they do nothing. */
    private inner class Listener(private val mine: Long) : SyncPlaySocketListener {
        @Volatile private var welcomed = false
        private var opened = false
        private var socket: SyncPlaySocket? = null

        private fun current() = generation.get() == mine

        /** Greets exactly once, whether the transport opens before or after [connect] stores it. */
        fun attach(open: SyncPlaySocket) {
            synchronized(this) {
                socket = open
                if (opened) greet(open)
            }
        }

        override fun onOpen() {
            synchronized(this) {
                opened = true
                socket?.let(::greet)
            }
        }

        private fun greet(open: SyncPlaySocket) {
            if (!current()) return
            open.send(Frames.hello(options.username, options.room))
            // Live Plex gets List once it answered Hello (see [receive]).
            if (wire == SyncPlayWire.Emulator) open.send(Frames.list())
        }

        override fun onMessage(text: String) {
            if (!current()) return
            liveness.updateAndGet { it?.onInbound(clock()) }
            val frame = Frames.decode(text)
            receive(frame)
            if (frame is InboundFrame.Hello) welcomed = true
            // The server answers Hello with the room's current State; then we are in sync.
            if (welcomed && frame is InboundFrame.State && current()) {
                _state.update { it.copy(link = LinkState.Open, joinedBefore = true) }
                pending.getAndSet(null)?.complete(PlexResult.ok(Unit))
                arm(mine)
            }
        }

        override fun onClosed(code: Int, reason: String) = teardown(mine, code, reason, cancelSocket = false)

        override fun onFailure(message: String) = teardown(mine, 1006, message, cancelSocket = false)
    }
}
