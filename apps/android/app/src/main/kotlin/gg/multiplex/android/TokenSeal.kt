package gg.multiplex.android

import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.io.IOException
import java.security.GeneralSecurityException
import java.security.KeyStore
import java.security.ProviderException
import java.util.Base64
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/**
 * Encrypts tokens with a key that never leaves the Android Keystore. [name] is where a token is
 * kept, so one sealed for the emulator never opens as a live one. Phones do lose keys, or fail to
 * use them, so both ways can come to nothing instead of an exception.
 */
object TokenSeal {
    private const val STORE = "AndroidKeyStore"
    private const val KEY = "multiplex.token"
    private const val CIPHER = "AES/GCM/NoPadding"
    private const val KEY_BITS = 256
    private const val TAG_BITS = 128
    private const val IV_BYTES = 12

    /** Null when this device cannot keep a key at all. A damaged key is replaced by a new one first. */
    fun seal(name: String, token: String): String? = attempt { encrypt(name, token) } ?: attempt {
        store().deleteEntry(KEY)
        encrypt(name, token)
    }

    /** Null when the key is gone, or [sealed] is not what it sealed. */
    fun open(name: String, sealed: String): String? = attempt {
        val bytes = Base64.getDecoder().decode(sealed)
        val key = store().getKey(KEY, null) as? SecretKey
        if (key == null || bytes.size <= IV_BYTES) return@attempt null
        val cipher = Cipher.getInstance(CIPHER)
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(TAG_BITS, bytes, 0, IV_BYTES))
        cipher.updateAAD(name.toByteArray())
        cipher.doFinal(bytes, IV_BYTES, bytes.size - IV_BYTES).decodeToString()
    }

    private fun encrypt(name: String, token: String): String {
        val cipher = Cipher.getInstance(CIPHER)
        cipher.init(Cipher.ENCRYPT_MODE, store().getKey(KEY, null) as? SecretKey ?: newKey())
        cipher.updateAAD(name.toByteArray())
        return Base64.getEncoder().encodeToString(cipher.iv + cipher.doFinal(token.toByteArray()))
    }

    private fun store(): KeyStore = KeyStore.getInstance(STORE).apply { load(null) }

    private fun newKey(): SecretKey = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE).run {
        init(
            KeyGenParameterSpec.Builder(KEY, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(KEY_BITS)
                .build(),
        )
        generateKey()
    }

    /** Everything the Keystore and its ciphers are known to throw. */
    private fun attempt(block: () -> String?): String? = try {
        block()
    } catch (_: GeneralSecurityException) {
        null
    } catch (_: ProviderException) {
        null
    } catch (_: IllegalArgumentException) {
        null
    } catch (_: IllegalStateException) {
        null
    } catch (_: IOException) {
        null
    }
}
