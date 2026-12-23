package gg.multiplex.android.ui.tv

import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.BasicSecureTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.InputTransformation
import androidx.compose.foundation.text.input.KeyboardActionHandler
import androidx.compose.foundation.text.input.TextFieldDecorator
import androidx.compose.foundation.text.input.TextFieldLineLimits
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.platform.LocalSoftwareKeyboardController
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.tokens.MultiplexTokens

/**
 * A line of text typed with the system keyboard, which also listens. Focusing it only selects it;
 * pressing it opens the keyboard, so passing over it on the way elsewhere never does.
 */
@Composable
internal fun TvTextField(
    spot: FocusSpot,
    state: TextFieldState,
    label: String,
    onDone: () -> Unit,
    modifier: Modifier = Modifier,
    options: KeyboardOptions = KeyboardOptions.Default,
    accepts: InputTransformation? = null,
    secret: Boolean = false,
) {
    val palette = Multiplex.palette
    val keyboard = LocalSoftwareKeyboardController.current
    val interaction = remember { MutableInteractionSource() }
    val focused by interaction.collectIsFocusedAsState()
    // Compose opens the keyboard for a remote's OK only when the remote is a physical device, which a
    // phone acting as one is not. Typing starts here instead, and ends when focus moves on.
    var typing by remember { mutableIntStateOf(0) }
    LaunchedEffect(focused) { if (!focused) typing = 0 }
    LaunchedEffect(typing) {
        if (typing > 0) {
            withFrameNanos {}
            keyboard?.show()
        }
    }
    val outline = if (focused) BorderStroke(MultiplexTokens.Focus.OutlineWidth, palette.accent) else BorderStroke(Tv.px(Multiplex.env.caps.minStrokePx), palette.surface4)
    val typed = MaterialTheme.typography.titleSmall.copy(color = palette.textPrimary)
    val done = KeyboardActionHandler {
        keyboard?.hide()
        onDone()
    }
    val field = modifier
        .fillMaxWidth()
        .onPreviewKeyEvent { event ->
            if (event.key != Key.DirectionCenter && event.key != Key.Enter && event.key != Key.NumPadEnter) return@onPreviewKeyEvent false
            if (event.type == KeyEventType.KeyUp) typing++
            true
        }
        .focusSpot(spot.row, spot.item)
        .semantics { contentDescription = label }
    val frame = TextFieldDecorator { inner ->
        Box(
            Modifier.fillMaxWidth().height(Tv.action).background(palette.surface2, Tv.panelShape).border(outline, Tv.panelShape).padding(horizontal = Tv.gap - Tv.quarter),
            contentAlignment = Alignment.CenterStart,
        ) {
            if (state.text.isEmpty()) Text(label, style = MaterialTheme.typography.titleSmall, color = palette.textSecondary, maxLines = 1)
            inner()
        }
    }
    val keys = options.copy(showKeyboardOnFocus = typing > 0)
    val cursor = SolidColor(palette.accent)
    if (secret) {
        BasicSecureTextField(state, field, inputTransformation = accepts, textStyle = typed, keyboardOptions = keys, onKeyboardAction = done, interactionSource = interaction, cursorBrush = cursor, decorator = frame)
    } else {
        BasicTextField(state, field, inputTransformation = accepts, textStyle = typed, keyboardOptions = keys, onKeyboardAction = done, lineLimits = TextFieldLineLimits.SingleLine, interactionSource = interaction, cursorBrush = cursor, decorator = frame)
    }
}
