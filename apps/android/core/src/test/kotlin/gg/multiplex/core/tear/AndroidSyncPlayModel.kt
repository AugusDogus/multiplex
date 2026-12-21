package gg.multiplex.core.tear

import gg.multiplex.core.syncplay.Authority
import gg.multiplex.core.syncplay.ClaimRecovery
import gg.multiplex.core.syncplay.LeaderCandidate
import gg.multiplex.core.syncplay.LeaderElection
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.LivenessConfig
import gg.multiplex.core.syncplay.LivenessScheduler
import gg.multiplex.core.syncplay.LivenessWatchdog
import gg.multiplex.core.syncplay.RejectReason
import gg.multiplex.core.syncplay.RotationConfig
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.syncplay.SyncPlaySocket
import gg.multiplex.core.syncplay.SyncPlaySocketListener
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.testing.VirtualTime
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.doubleOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.longOrNull
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import kotlinx.serialization.json.putJsonObject
import kotlin.math.abs
import kotlin.math.roundToLong

/**
 * `android-syncplay`: three real [SyncPlaySession] peers (real [gg.multiplex.core.syncplay.SyncplayMachine]
 * arbiter, [LivenessWatchdog], [SocialLog][gg.multiplex.core.syncplay.SocialLog] and
 * [LeaderElection]) behind an in-memory SyncPlay relay that arbitrates like `packages/emulate`.
 * Links can turn into silent blackholes: frames vanish and no close ever arrives, so only the
 * watchdog can notice. Time is virtual; nothing sleeps.
 *
 * Planted bug `stale-claim-survives-blackhole` keeps an unacknowledged claim across the dead
 * socket (the pre-watchdog behaviour), so the room's replayed state looks stale on reconnect.
 */
internal object AndroidSyncPlayModel : TearModel {
    const val BUG = "stale-claim-survives-blackhole"

    override val info = TestInfo(
        id = "android-syncplay",
        description = "Three real Android SyncPlaySession peers: arbiter claims, silent-blackhole watchdog, claim rollback, reconnect, leader election, social log",
        maxSteps = 30,
        bug = BUG,
        concurrency = 2,
        cover = listOf(
            Cover("claim-acknowledged", 50.0),
            Cover("hard-seek", 30.0),
            Cover("stale-command-rejected", 10.0),
            Cover("blackhole-probed", 30.0),
            Cover("blackhole-detected", 30.0),
            Cover("claim-rolled-back", 20.0),
            Cover("reconnect-converged", 30.0),
            Cover("concurrent-claims", 20.0),
            Cover("claim-race-lost", 10.0),
            Cover("command-refused-offline", 10.0),
            Cover("primary-claim", 20.0),
            Cover("backup-failover-claim", 5.0),
            Cover("stagger-wait", 10.0),
            Cover("observer-refused", 10.0),
            Cover("chat-replay-deduped", 10.0),
        ),
    )

    override fun open(seed: ULong, bug: String?): TearTrial = Trial(bug == BUG)

    private val PEERS = listOf("ana", "ben", "cyd")
    private const val ROOM = "room-1"
    private val LIVENESS = LivenessConfig(idlePingMs = 3_000, pongTimeoutMs = 2_000)
    private val ROTATION = RotationConfig()
    private val json = Json

    private class Trial(stale: Boolean) : TearTrial {
        private val time = VirtualTime(start = 1_767_225_600_000)
        private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Unconfined)
        private val queue = ArrayDeque<Delivery>()
        private var flushing = false
        private val relay = Relay()
        private val labels = linkedSetOf<String>()
        private val events = mutableListOf<Pair<String, JsonElement?>>()
        private val observed = mutableListOf<Pair<Int, SyncPlayEvent>>()
        private val links = arrayOfNulls<Link>(PEERS.size)

        private val scheduler = LivenessScheduler { delayMs, task ->
            time.schedule(delayMs) {
                task()
                flush()
            }
        }

        private val sessions: List<SyncPlaySession> = PEERS.mapIndexed { index, name ->
            SyncPlaySession(
                SyncPlayOptions(url = "ws://relay/$ROOM", token = null, room = ROOM, username = name, chatMax = 3, reactionMax = 4, liveness = LIVENESS),
                transport = { _, listener -> Link(index, listener).also { links[index] = it; queue += Delivery.Open(it) } },
                clock = time.clock,
                scheduler = scheduler,
            ).also { session ->
                if (stale) session.claimRecovery = ClaimRecovery.KeepStale
                scope.launch(start = CoroutineStart.UNDISPATCHED) { session.events.collect { observed += index to it } }
            }
        }

        init {
            sessions.indices.forEach(::connect)
            observed.clear()
        }

        // MARK: network

        private sealed interface Delivery {
            data class Open(val link: Link) : Delivery
            data class ToRelay(val link: Link, val text: String) : Delivery
            data class ToPeer(val link: Link, val text: String) : Delivery
        }

        /** One TCP connection. A blackholed link swallows frames both ways and never closes by itself. */
        private inner class Link(val peer: Int, val listener: SyncPlaySocketListener) : SyncPlaySocket {
            var closed = false
            var blackholed = false

            override fun send(text: String): Boolean {
                if (closed) return false
                if (blackholed && text.startsWith("{\"Ping\"")) labels += "blackhole-probed"
                queue += Delivery.ToRelay(this, text)
                return true
            }

            override fun close(code: Int, reason: String) = drop()

            override fun cancel() = drop()

            /** The client ended the socket; the relay sees the TCP stream end. */
            fun drop() {
                if (closed) return
                closed = true
                relay.leave(this)
            }
        }

        private fun flush() {
            if (flushing) return
            flushing = true
            try {
                while (true) {
                    when (val next = queue.removeFirstOrNull() ?: break) {
                        is Delivery.Open -> if (!next.link.closed) next.link.listener.onOpen()
                        is Delivery.ToRelay -> if (!next.link.closed && !next.link.blackholed) relay.receive(next.link, next.text)
                        is Delivery.ToPeer -> if (!next.link.closed && !next.link.blackholed) next.link.listener.onMessage(next.text)
                    }
                }
            } finally {
                flushing = false
            }
        }

        // MARK: relay

        /** An independent SyncPlay server: same arbitration as `packages/emulate/src/rooms.ts`. */
        private inner class Relay {
            var commandId = 1L
            var paused = true
            var positionMs = 0L
            var anchorMs = time.nowMs
            var setBy: String? = null
            val members = LinkedHashMap<Link, String>()
            val chats = LinkedHashMap<String, JsonObject>()
            val reactions = linkedSetOf<String>()
            var rejectedClaims = 0

            fun position(): Long = if (paused) positionMs else positionMs + (time.nowMs - anchorMs)

            private fun send(to: Link, frame: JsonObject) {
                queue += Delivery.ToPeer(to, frame.toString())
            }

            private fun broadcast(frame: JsonObject) = members.keys.toList().forEach { send(it, frame) }

            fun state(to: Link, author: Link? = null, ack: Long = 0, doSeek: Boolean = false) = send(
                to,
                buildJsonObject {
                    putJsonObject("State") {
                        put("commandId", commandId)
                        putJsonObject("playstate") {
                            put("paused", paused)
                            put("position", position() / 1_000.0)
                            put("doSeek", doSeek)
                            setBy?.let { put("setBy", it) }
                        }
                        putJsonObject("ignoringOnTheFly") {
                            put("client", if (author === to) ack else 0)
                            put("server", if (author != null && author !== to) commandId else 0)
                        }
                    }
                },
            )

            fun leave(link: Link) {
                val name = members.remove(link) ?: return
                broadcast(buildJsonObject { putJsonObject("Set") { putJsonObject("user") { putJsonObject(name) { putJsonObject("event") { put("left", true) } } } } })
            }

            fun receive(link: Link, text: String) {
                val frame = json.parseToJsonElement(text).jsonObject
                frame["Hello"]?.jsonObject?.let { hello ->
                    val name = hello["username"]?.jsonPrimitive?.contentOrNull ?: return
                    members[link] = name
                    send(link, buildJsonObject {
                        putJsonObject("Hello") {
                            put("version", "1.6.4")
                            putJsonObject("room") { put("name", ROOM) }
                            put("username", name)
                        }
                    })
                    broadcast(buildJsonObject { putJsonObject("Set") { putJsonObject("user") { putJsonObject(name) { putJsonObject("event") { put("joined", true) } } } } })
                    chats.values.forEach { send(link, it) }
                    state(link)
                    return
                }
                val member = members[link] ?: return
                frame["Ping"]?.let { send(link, buildJsonObject { put("Pong", it) }) }
                if (frame.containsKey("List")) {
                    send(link, buildJsonObject {
                        putJsonObject("List") { putJsonObject(ROOM) { members.values.forEach { putJsonObject(it) { put("isReady", JsonNull) } } } }
                    })
                }
                for (kind in listOf("Chat", "Reaction")) {
                    val body = frame[kind]?.jsonObject ?: continue
                    val id = body["id"]?.jsonPrimitive?.contentOrNull ?: continue
                    val data = buildJsonObject {
                        body.forEach { (key, value) -> put(key, value) }
                        put("userId", PEERS.indexOf(member) + 1L)
                        put("username", member)
                    }
                    val out = buildJsonObject { put(kind, data) }
                    if (kind == "Chat") {
                        if (id in chats) continue
                        chats[id] = out
                        if (chats.size > 100) chats.remove(chats.keys.first())
                    } else if (!reactions.add(id)) {
                        continue
                    }
                    broadcast(out)
                }
                frame["State"]?.jsonObject?.let { state ->
                    val claim = state["commandId"]?.jsonPrimitive?.longOrNull
                    val ack = state["ignoringOnTheFly"]?.jsonObject?.get("client")?.jsonPrimitive?.longOrNull ?: 0
                    // Legacy observers echo server ticks with client=0; those never become claims.
                    if (claim == null && ack == 0L) return
                    if (claim != null && claim <= commandId) {
                        rejectedClaims++
                        state(link)
                        return
                    }
                    val playstate = state["playstate"]?.jsonObject ?: return
                    commandId = claim ?: (commandId + 1)
                    paused = playstate["paused"]?.jsonPrimitive?.contentOrNull == "true"
                    positionMs = ((playstate["position"]?.jsonPrimitive?.doubleOrNull ?: 0.0) * 1_000).roundToLong()
                    anchorMs = time.nowMs
                    setBy = member
                    val doSeek = playstate["doSeek"]?.jsonPrimitive?.contentOrNull == "true"
                    members.keys.toList().forEach { state(it, author = link, ack = ack, doSeek = doSeek) }
                }
            }
        }

        // MARK: actions

        private fun peerOf(action: JsonObject): Int =
            (action["peer"]?.jsonPrimitive?.longOrNull ?: 0L).toInt().coerceIn(0, PEERS.lastIndex)

        private fun live(peer: Int): Boolean {
            val link = links[peer]
            return sessions[peer].state.value.link == LinkState.Open && link != null && !link.closed && !link.blackholed
        }

        private fun connect(peer: Int) = runBlocking {
            val result = async(start = CoroutineStart.UNDISPATCHED) { sessions[peer].connect(timeoutMs = 1_000) }
            flush()
            result.await()
        }

        override fun act(actions: List<JsonElement>): List<JsonElement> {
            val commands = actions.count { (it as? JsonObject)?.containsKey("Command") == true }
            if (commands >= 2) labels += "concurrent-claims"
            val rejectedBefore = relay.rejectedClaims
            val results = actions.map { apply(it.jsonObject, deferFlush = actions.size > 1) }
            flush()
            if (commands >= 2 && relay.rejectedClaims > rejectedBefore) labels += "claim-race-lost"
            collectObserved()
            return results
        }

        private fun apply(action: JsonObject, deferFlush: Boolean): JsonElement {
            action["Command"]?.jsonObject?.let { command ->
                val peer = peerOf(command)
                val session = sessions[peer]
                val now = time.nowMs
                val position = session.state.value.machine.projectedPositionMs(now)
                val op = command["op"]
                val result = when {
                    op is JsonPrimitive && op.contentOrNull == "Play" -> session.setPaused(false, position)
                    op is JsonPrimitive && op.contentOrNull == "Pause" -> session.setPaused(true, position)
                    else -> session.seek((op as? JsonObject)?.get("Seek")?.jsonObject?.get("positionMs")?.jsonPrimitive?.longOrNull ?: 0L)
                }
                if (result is gg.multiplex.core.net.PlexResult.Err) labels += "command-refused-offline"
                if (!deferFlush) flush()
                return JsonPrimitive(result is gg.multiplex.core.net.PlexResult.Ok)
            }
            action["Blackhole"]?.jsonObject?.let { body ->
                val link = links[peerOf(body)]
                val applied = link != null && !link.closed && !link.blackholed
                if (applied) {
                    link.blackholed = true
                    events += "blackhole" to JsonPrimitive(PEERS[link.peer])
                }
                return JsonPrimitive(applied)
            }
            action["Advance"]?.jsonObject?.let { body ->
                val claimed = sessions.map { it.state.value.machine.authority == Authority.Claimed }
                flush()
                time.advanceBy(body["ms"]?.jsonPrimitive?.longOrNull ?: 0L)
                flush()
                collectObserved(claimedBefore = claimed)
                return JsonNull
            }
            action["Reconnect"]?.jsonObject?.let { body ->
                val peer = peerOf(body)
                if (sessions[peer].state.value.link != LinkState.Closed) return JsonPrimitive(false)
                val seen = sessions[peer].state.value.social.messages.map { it.id }.toSet()
                val replayed = relay.chats.keys.any { it in seen }
                val result = connect(peer)
                if (result is gg.multiplex.core.net.PlexResult.Ok) {
                    labels += "reconnect-converged"
                    if (replayed) labels += "chat-replay-deduped"
                }
                return JsonPrimitive(result is gg.multiplex.core.net.PlexResult.Ok)
            }
            action["Chat"]?.jsonObject?.let { body ->
                val ok = sessions[peerOf(body)].sendChat("hello") is gg.multiplex.core.net.PlexResult.Ok
                if (!deferFlush) flush()
                return JsonPrimitive(ok)
            }
            action["React"]?.jsonObject?.let { body ->
                val ok = sessions[peerOf(body)].react("popcorn") is gg.multiplex.core.net.PlexResult.Ok
                if (!deferFlush) flush()
                return JsonPrimitive(ok)
            }
            action["Rotate"]?.jsonObject?.let { body -> return rotate(body["elapsedMs"]?.jsonPrimitive?.longOrNull ?: 0L) }
            throw TearAssertion("action", "unknown action $action")
        }

        /**
         * Episode rotation: every reachable peer asks [LeaderElection] whether it may create the
         * next room at [elapsedMs]; the earliest claim (lowest stagger, then rank) wins.
         */
        private fun rotate(elapsedMs: Long): JsonElement {
            val candidates = PEERS.indices.map { index ->
                val present = relay.members.keys.any { it.peer == index }
                LeaderCandidate(plexUserId = index + 1L, deviceId = PEERS[index], canCreateRoom = index != 2, isPresent = present)
            }
            val ordered = LeaderElection.order(candidates)
            val claims = PEERS.indices.filter(::live).mapNotNull { index ->
                val claim = LeaderElection.claim(PEERS[index], candidates, elapsedMs, ROTATION)
                if (claim == null) {
                    when {
                        index == 2 -> labels += "observer-refused"
                        ordered.any { it.deviceId == PEERS[index] } -> labels += "stagger-wait"
                    }
                }
                claim
            }
            claims.forEach { claim ->
                if (claim.deviceId == PEERS[2]) throw TearAssertion("leader-election", "observer-only ${claim.deviceId} claimed room creation")
                if (claim.delayMs > elapsedMs) throw TearAssertion("leader-election", "${claim.deviceId} claimed ${claim.delayMs}ms stagger at ${elapsedMs}ms")
                val expectedRank = ordered.indexOfFirst { it.deviceId == claim.deviceId }
                if (claim.rank != expectedRank) {
                    throw TearAssertion("leader-election", "${claim.deviceId} claimed rank ${claim.rank}, order says $expectedRank", JsonPrimitive(expectedRank), JsonPrimitive(claim.rank))
                }
            }
            val winner = claims.minWithOrNull(compareBy({ it.delayMs }, { it.rank })) ?: return JsonNull
            val firstCreator = ordered.firstOrNull { it.canCreateRoom && live(PEERS.indexOf(it.deviceId)) }
            if (firstCreator != null && winner.deviceId != firstCreator.deviceId) {
                throw TearAssertion(
                    "leader-election",
                    "${winner.deviceId} won the rotation, but ${firstCreator.deviceId} ranks first among reachable creators",
                    JsonPrimitive(firstCreator.deviceId),
                    JsonPrimitive(winner.deviceId),
                )
            }
            labels += if (winner.deviceId == PEERS[0]) "primary-claim" else "backup-failover-claim"
            events += "leader" to JsonPrimitive(winner.deviceId)
            return JsonPrimitive(winner.deviceId)
        }

        private fun collectObserved(claimedBefore: List<Boolean> = emptyList()) {
            for ((peer, event) in observed) {
                when (event) {
                    is SyncPlayEvent.Playback -> {
                        when (event.step.rejectReason) {
                            RejectReason.SelfEcho -> labels += "claim-acknowledged"
                            RejectReason.StaleCommand -> labels += "stale-command-rejected"
                            null -> if (event.step.action is SyncplayAction.HardSeek && event.setBy != PEERS[peer]) labels += "hard-seek"
                        }
                    }
                    is SyncPlayEvent.Closed -> if (event.code == LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE) {
                        labels += "blackhole-detected"
                        events += "heartbeat-timeout" to JsonPrimitive(PEERS[peer])
                        if (claimedBefore.getOrElse(peer) { false }) labels += "claim-rolled-back"
                    }
                    else -> Unit
                }
            }
            observed.clear()
        }

        // MARK: invariants

        override fun check(): List<String> {
            val now = time.nowMs
            sessions.forEachIndexed { index, session ->
                val snapshot = session.state.value
                val machine = snapshot.machine
                val name = PEERS[index]
                if (snapshot.link == LinkState.Closed) {
                    // A claim belongs to its socket: once the socket is gone, no unacknowledged claim may remain.
                    if (machine.commandId > relay.commandId || machine != snapshot.confirmed) {
                        throw TearAssertion(
                            "no-claim-survives-close",
                            "$name's socket is closed but it still holds command ${machine.commandId} (${machine.authority}); the room is at ${relay.commandId}",
                            JsonPrimitive(relay.commandId),
                            JsonPrimitive(machine.commandId),
                        )
                    }
                }
                if (live(index)) {
                    val drift = abs(machine.projectedPositionMs(now) - relay.position())
                    if (machine.commandId != relay.commandId || machine.paused != relay.paused || drift > 1 || machine.authority != Authority.Confirmed) {
                        throw TearAssertion(
                            "converged",
                            "$name is at command ${machine.commandId} paused=${machine.paused} (${machine.authority}, drift ${drift}ms); the room is at ${relay.commandId} paused=${relay.paused}",
                            JsonPrimitive(relay.commandId),
                            JsonPrimitive(machine.commandId),
                        )
                    }
                }
                val social = snapshot.social
                if (social.messages.size > 3 || social.messages.map { it.id }.toSet().size != social.messages.size ||
                    social.reactions.size > 4 || social.reactions.map { it.id }.toSet().size != social.reactions.size
                ) {
                    throw TearAssertion("social-bounded", "$name holds ${social.messages.size} chats and ${social.reactions.size} reactions, or a duplicate id")
                }
            }
            return labels.toList().also { labels.clear() }
        }

        override fun choices(): List<JsonObject> {
            val peer = Gen.int(0, PEERS.lastIndex.toLong())
            val anyClosed = sessions.any { it.state.value.link == LinkState.Closed }
            val anyBlackholed = links.any { it != null && it.blackholed && !it.closed }
            return listOf(
                Gen.choice(
                    "Command",
                    Gen.obj(
                        "Command" to Gen.obj(
                            "peer" to peer,
                            "op" to Gen.frequency(
                                2 to Gen.constant("Play"),
                                2 to Gen.constant("Pause"),
                                1 to Gen.obj("Seek" to Gen.obj("positionMs" to Gen.int(0, 120_000))),
                            ),
                        ),
                    ),
                    weight = 6,
                ),
                Gen.choice("Blackhole", Gen.obj("Blackhole" to Gen.obj("peer" to peer)), weight = 1),
                Gen.choice("Advance", Gen.obj("Advance" to Gen.obj("ms" to Gen.frequency(2 to Gen.int(100, 2_500), 1 to Gen.int(3_000, 6_000)))), weight = if (anyBlackholed) 4 else 2),
                Gen.choice("Reconnect", Gen.obj("Reconnect" to Gen.obj("peer" to peer)), weight = if (anyClosed) 4 else 1),
                Gen.choice("Chat", Gen.obj("Chat" to Gen.obj("peer" to peer)), weight = 1),
                Gen.choice("React", Gen.obj("React" to Gen.obj("peer" to peer)), weight = 1),
                Gen.choice(
                    "Rotate",
                    Gen.obj("Rotate" to Gen.obj("elapsedMs" to Gen.frequency(1 to Gen.int(0, 2_000), 1 to Gen.int(7_000, 9_000), 1 to Gen.int(15_000, 17_000)))),
                    weight = 1,
                ),
            )
        }

        override fun snapshot(): JsonElement = buildJsonObject {
            putJsonObject("room") {
                put("commandId", relay.commandId)
                put("paused", relay.paused)
                put("positionMs", relay.position())
            }
            putJsonArray("peers") {
                sessions.forEachIndexed { index, session ->
                    val state = session.state.value
                    add(buildJsonObject {
                        put("name", PEERS[index])
                        put("link", state.link.name)
                        put("blackholed", links[index]?.blackholed == true)
                        put("commandId", state.machine.commandId)
                        put("authority", state.machine.authority.name)
                    })
                }
            }
        }

        override fun takeEvents(): List<Pair<String, JsonElement?>> = events.toList().also { events.clear() }

        override fun close() {
            sessions.forEach(SyncPlaySession::close)
            scope.cancel()
        }
    }
}
