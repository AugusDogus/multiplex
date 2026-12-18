package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.size
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.addPathNodes
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp

/** Path of the Multiplex looped-square `⌘` mark in a 24x24 viewport. */
const val MULTIPLEX_LOGO_PATH = "M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3"

/** The Multiplex `⌘` mark as a 24x24 stroked vector; [Icon] tints it with its content color. */
val MultiplexLogoVector: ImageVector = ImageVector.Builder(
    name = "MultiplexLogo",
    defaultWidth = 24.dp,
    defaultHeight = 24.dp,
    viewportWidth = 24f,
    viewportHeight = 24f,
).addPath(
    pathData = addPathNodes(MULTIPLEX_LOGO_PATH),
    fill = null,
    stroke = SolidColor(Color.Black),
    strokeLineWidth = 2f,
    strokeLineCap = StrokeCap.Round,
    strokeLineJoin = StrokeJoin.Round,
).build()

/** The Multiplex logo, monochrome in [tint] (the surrounding [LocalContentColor] by default). */
@Composable
fun MultiplexLogo(
    size: Dp,
    modifier: Modifier = Modifier,
    tint: Color = LocalContentColor.current,
    contentDescription: String? = "Multiplex",
) {
    Icon(MultiplexLogoVector, contentDescription = contentDescription, modifier = modifier.size(size), tint = tint)
}
