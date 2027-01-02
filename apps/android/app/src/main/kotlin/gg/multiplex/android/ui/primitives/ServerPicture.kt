package gg.multiplex.android.ui.primitives

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.layout.ContentScale
import coil3.compose.AsyncImage
import coil3.compose.LocalPlatformContext
import coil3.compose.preferEndFirstIntrinsicSize
import coil3.decode.DataSource
import coil3.request.ImageRequest
import coil3.request.SuccessResult
import coil3.request.allowHardware
import coil3.request.transitionFactory
import coil3.transition.CrossfadeTransition
import coil3.transition.Transition
import gg.multiplex.android.Pictures
import gg.multiplex.core.media.PictureAddress
import gg.multiplex.tokens.MultiplexTokens

/** Goes up when a server answers again: what it could not send then is worth asking for once more. */
val LocalReturns = compositionLocalOf { 0 }

/** A picture that had to be fetched fades in. One from this device is simply there. */
private val FadeFromNetwork = Transition.Factory { target, result ->
    val isFetched = (result as? SuccessResult)?.dataSource == DataSource.NETWORK
    (if (isFetched) CrossfadeTransition.Factory(MultiplexTokens.Motion.LiftMs) else Transition.Factory.NONE).create(target, result)
}

/**
 * The picture at [url]. While it is on its way, and when it does not come, the same one in another size
 * is drawn if this device has it. One that is missing is asked for again once its server is back.
 */
@Composable
fun ServerPicture(
    url: String?,
    contentDescription: String?,
    modifier: Modifier = Modifier,
    contentScale: ContentScale = ContentScale.Crop,
    alignment: Alignment = Alignment.Center,
    onShown: () -> Unit = {},
) {
    if (url == null) return
    // The address of a server can change under a picture that stays the same.
    val wanted = remember(url) { PictureAddress.parse(url)?.key ?: url }
    val returns = LocalReturns.current
    var isMissing by remember(wanted) { mutableStateOf(false) }
    var attempt by remember(wanted) { mutableIntStateOf(0) }
    LaunchedEffect(returns) {
        if (isMissing) attempt++
        isMissing = false
    }
    val context = LocalPlatformContext.current
    val request = remember(url, attempt, context) {
        // What stands in meanwhile can have another shape, which must not decide how the picture is cropped.
        ImageRequest.Builder(context).data(url).placeholderMemoryCacheKey(Pictures.meanwhile(url)).allowHardware(true).transitionFactory(FadeFromNetwork).preferEndFirstIntrinsicSize(true).build()
    }
    key(wanted, attempt) {
        AsyncImage(
            model = request,
            contentDescription = contentDescription,
            contentScale = contentScale,
            alignment = alignment,
            onSuccess = {
                // A stand-in goes by its own key.
                isMissing = PictureAddress.parse(url) != null && it.result.request.diskCacheKey != wanted
                onShown()
            },
            onError = { isMissing = true },
            modifier = modifier,
        )
    }
}
