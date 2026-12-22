package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.unit.dp

private val SpinnerStroke = 2.dp

/** Material's leading icon and label for any button. While [busy], a spinner takes the icon's place, so the button never changes size. */
@Composable
fun ButtonLabel(text: String, icon: ImageVector, busy: Boolean = false) {
    if (busy) BusySpinner(Modifier.size(ButtonDefaults.IconSize)) else Icon(icon, null, Modifier.size(ButtonDefaults.IconSize))
    Spacer(Modifier.width(ButtonDefaults.IconSpacing))
    Text(text, maxLines = 1)
}

/** An indeterminate spinner in the surrounding content color, for inside buttons and icon buttons. */
@Composable
fun BusySpinner(modifier: Modifier = Modifier) {
    CircularProgressIndicator(modifier, color = LocalContentColor.current, strokeWidth = SpinnerStroke)
}
