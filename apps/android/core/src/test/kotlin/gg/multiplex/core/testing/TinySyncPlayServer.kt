package gg.multiplex.core.testing

import java.io.BufferedInputStream
import java.io.Closeable
import java.io.DataInputStream
import java.io.EOFException
import java.io.IOException
import java.io.OutputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.security.MessageDigest
import java.util.Base64
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/**
 * A raw-socket WebSocket server for SyncPlay integration tests. It completes the real RFC 6455
 * handshake, then hands each connection's text frames to [behaviour]. A connection whose
 * behaviour stops replying is a true silent blackhole: the TCP socket stays open and nothing,
 * not even a FIN, RST or WebSocket close, ever reaches the client.
 */
class TinySyncPlayServer(private val behaviour: (index: Int, Connection) -> Unit) : Closeable {
    private val server = ServerSocket(0, 8, InetAddress.getLoopbackAddress())
    private val connections = CopyOnWriteArrayList<Connection>()

    val url: String get() = "ws://127.0.0.1:${server.localPort}/syncplay"

    fun connection(index: Int): Connection = connections[index]

    init {
        Thread({
            var index = 0
            while (!server.isClosed) {
                val socket = try {
                    server.accept()
                } catch (_: IOException) {
                    break
                }
                val connection = Connection(socket)
                connections += connection
                val mine = index++
                Thread({ connection.serve { behaviour(mine, connection) } }, "tiny-syncplay-$mine").apply { isDaemon = true }.start()
            }
        }, "tiny-syncplay-accept").apply { isDaemon = true }.start()
    }

    class Connection(private val socket: Socket) {
        private val output: OutputStream = socket.getOutputStream()
        private val inbox = java.util.concurrent.LinkedBlockingQueue<String>()

        /** Every text frame the client sent, in order. */
        val received = CopyOnWriteArrayList<String>()

        /** Counted down when the client's side of the TCP stream ends (FIN, RST or close frame). */
        val ended = CountDownLatch(1)

        @Volatile var onText: (String) -> Unit = {}

        fun send(text: String) = synchronized(output) {
            val payload = text.toByteArray(Charsets.UTF_8)
            output.write(0x81)
            when {
                payload.size < 126 -> output.write(payload.size)
                else -> {
                    output.write(126)
                    output.write(payload.size shr 8 and 0xff)
                    output.write(payload.size and 0xff)
                }
            }
            output.write(payload)
            output.flush()
        }

        /** Starts the closing handshake with [code] and leaves the TCP stream open for the client's half. */
        fun sendClose(code: Int) = synchronized(output) {
            output.write(byteArrayOf(0x88.toByte(), 2, (code shr 8).toByte(), code.toByte()))
            output.flush()
        }

        /** The next text frame, or null after [timeoutMs]. */
        fun next(timeoutMs: Long = 5_000): String? = inbox.poll(timeoutMs, TimeUnit.MILLISECONDS)

        internal fun serve(configure: () -> Unit) {
            try {
                val input = DataInputStream(BufferedInputStream(socket.getInputStream()))
                handshake(input)
                configure()
                while (true) {
                    val head = input.readUnsignedByte()
                    val second = input.readUnsignedByte()
                    val length = when (val short = second and 0x7f) {
                        126 -> input.readUnsignedShort().toLong()
                        127 -> input.readLong()
                        else -> short.toLong()
                    }
                    val mask = ByteArray(4).also(input::readFully)
                    val payload = ByteArray(length.toInt()).also(input::readFully)
                    for (i in payload.indices) payload[i] = (payload[i].toInt() xor mask[i % 4].toInt()).toByte()
                    when (head and 0x0f) {
                        0x1 -> {
                            val text = String(payload, Charsets.UTF_8)
                            received += text
                            inbox += text
                            onText(text)
                        }
                        0x8 -> break
                    }
                }
            } catch (_: EOFException) {
                // The client's TCP stream ended.
            } catch (_: IOException) {
                // Reset or closed by the test.
            } finally {
                ended.countDown()
            }
        }

        private fun handshake(input: DataInputStream) {
            val headers = generateSequence { readLine(input) }.takeWhile { it.isNotEmpty() }.toList()
            val key = headers.firstNotNullOf { line ->
                line.substringAfter(':', "").trim().takeIf { line.lowercase().startsWith("sec-websocket-key:") }
            }
            val accept = Base64.getEncoder().encodeToString(
                MessageDigest.getInstance("SHA-1").digest((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").toByteArray(Charsets.US_ASCII)),
            )
            synchronized(output) {
                output.write(
                    "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: $accept\r\n\r\n"
                        .toByteArray(Charsets.US_ASCII),
                )
                output.flush()
            }
        }

        private fun readLine(input: DataInputStream): String {
            val line = StringBuilder()
            while (true) {
                val byte = input.readUnsignedByte()
                if (byte == '\n'.code) return line.toString().trimEnd('\r')
                line.append(byte.toChar())
            }
        }

        internal fun close() = runCatching { socket.close() }
    }

    override fun close() {
        runCatching { server.close() }
        connections.forEach { it.close() }
    }
}
