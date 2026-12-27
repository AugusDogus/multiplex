#ifndef MPX_HANGUL_H
#define MPX_HANGUL_H

/* Typing Korean: letters that come together into syllables. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Whether a codepoint is a letter on its own, not yet a syllable. */
bool mpx_hangul_is_letter(uint32_t codepoint);

/* Adds a letter to the end of a text. While *composing is set the last character
 * is still being put together, and takes the letter if it can: a vowel after a
 * finished syllable takes its last consonant along. Sets *composing. False, and
 * nothing changes, when it does not fit in cap bytes. */
bool mpx_hangul_type(char *text, size_t cap, bool *composing, uint32_t letter);

/* Takes the last letter back out of the syllable being composed. False when none
 * is, and the caller should delete a whole character. */
bool mpx_hangul_delete(char *text, bool *composing);

#endif /* MPX_HANGUL_H */
