package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.size
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.res.painterResource
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.R

/** The Multiplex logo, monochrome in [tint] (the surrounding [LocalContentColor] by default). */
@Composable
fun MultiplexLogo(
    size: Dp,
    modifier: Modifier = Modifier,
    tint: Color = LocalContentColor.current,
    contentDescription: String? = "Multiplex",
) {
    Icon(painterResource(R.drawable.ic_mark), contentDescription = contentDescription, modifier = modifier.size(size), tint = tint)
}
