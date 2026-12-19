package gg.multiplex.core.account

import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.resolveUrl
import org.w3c.dom.Element
import org.xml.sax.InputSource
import org.xml.sax.SAXException
import java.io.IOException
import java.io.StringReader
import javax.xml.parsers.DocumentBuilderFactory
import javax.xml.parsers.ParserConfigurationException

/** A Plex friend from `GET /api/users`, invitable to Watch Together rooms by [id]. */
data class Friend(val id: Long, val title: String, val username: String?, val thumb: String?) {
    /** What the UI shows; a raw numeric id is never the label. */
    val displayName: String get() = title.ifBlank { username?.takeIf(String::isNotBlank) ?: "Plex friend" }
}

/** Parses the plex.tv `<MediaContainer><User id=".." title=".." username=".." thumb=".."/>` friends list. */
object FriendsXml {
    private const val OPERATION = "Read Plex friends"

    /**
     * DOCTYPEs and external entities are refused where the parser supports the switches (the JVM);
     * Android's DOM parser rejects those feature names but never resolves external entities.
     */
    private val HARDENING = mapOf(
        "http://apache.org/xml/features/disallow-doctype-decl" to true,
        "http://xml.org/sax/features/external-general-entities" to false,
        "http://xml.org/sax/features/external-parameter-entities" to false,
    )

    private fun factory(): DocumentBuilderFactory = DocumentBuilderFactory.newInstance().apply {
        isNamespaceAware = false
        isExpandEntityReferences = false
        HARDENING.forEach { (feature, enabled) ->
            try {
                setFeature(feature, enabled)
            } catch (_: ParserConfigurationException) {
                // Unsupported switch on this platform's parser; see the HARDENING note above.
            }
        }
    }

    fun parse(xml: String, source: String): PlexResult<List<Friend>> {
        val document = try {
            factory().newDocumentBuilder().parse(InputSource(StringReader(xml)))
        } catch (e: SAXException) {
            return malformed(source, e.message)
        } catch (e: IOException) {
            return malformed(source, e.message)
        } catch (e: ParserConfigurationException) {
            return malformed(source, e.message)
        }
        val root = document.documentElement ?: return malformed(source, "empty document")
        val users = root.childNodes.let { nodes -> (0 until nodes.length).map(nodes::item) }
            .filterIsInstance<Element>()
            .filter { it.tagName == "User" }
            .mapNotNull { user ->
                val id = user.getAttribute("id").toLongOrNull() ?: return@mapNotNull null
                Friend(
                    id = id,
                    title = user.getAttribute("title"),
                    username = user.getAttribute("username").ifBlank { null },
                    thumb = user.getAttribute("thumb").ifBlank { null },
                )
            }
        return PlexResult.ok(users)
    }

    private fun malformed(source: String, why: String?): PlexResult<Nothing> = PlexResult.err(
        PlexError.Decode(
            OPERATION,
            source,
            "plex.tv returned a friends list Multiplex could not read (${why ?: "malformed XML"}). Nothing was changed; rooms still work without invites, retry later.",
        ),
    )
}

/** Client-direct friends list for Watch Together invites. */
class FriendsClient(private val context: PlexContext, private val http: PlexHttp) {
    suspend fun friends(session: Session): PlexResult<List<Friend>> =
        resolveUrl("List Plex friends", context.endpoints.plexTv, "/api/users").flatMap { url ->
            http.xml("List Plex friends", url, token = session.token).flatMap { body -> FriendsXml.parse(body, PlexHttp.redact(url)) }
        }
}
