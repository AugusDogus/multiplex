#include "mpx_hangul.h"

#include <string.h>

/* A syllable is 0xAC00 + (lead * 21 + vowel) * 28 + tail. Letters on their own are
 * U+3131..U+3163, the vowels last and in the order that syllables count them. */
enum {
  FIRST_LETTER = 0x3131,
  FIRST_VOWEL = 0x314F,
  LAST_LETTER = 0x3163,
  FIRST_SYLLABLE = 0xAC00,
  LAST_SYLLABLE = 0xD7A3,
  VOWELS = 21,
  TAILS = 28,
  BYTES = 3 /* Of each of them in UTF-8. */
};

/* The low bytes of the letters that begin a syllable, and that end one. */
static const uint8_t leads[] = {0x31, 0x32, 0x34, 0x37, 0x38, 0x39, 0x41,
                                0x42, 0x43, 0x45, 0x46, 0x47, 0x48, 0x49,
                                0x4A, 0x4B, 0x4C, 0x4D, 0x4E};
static const uint8_t tails[TAILS] = {
    0x00, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x39, 0x3A,
    0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x44, 0x45,
    0x46, 0x47, 0x48, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E};

/* Two letters that make one: vowels, then the ends of syllables. */
static const uint8_t pairs[][3] = {
    {0x57, 0x4F, 0x58}, {0x57, 0x50, 0x59}, {0x57, 0x63, 0x5A},
    {0x5C, 0x53, 0x5D}, {0x5C, 0x54, 0x5E}, {0x5C, 0x63, 0x5F},
    {0x61, 0x63, 0x62}, {0x31, 0x45, 0x33}, {0x34, 0x48, 0x35},
    {0x34, 0x4E, 0x36}, {0x39, 0x31, 0x3A}, {0x39, 0x41, 0x3B},
    {0x39, 0x42, 0x3C}, {0x39, 0x45, 0x3D}, {0x39, 0x4C, 0x3E},
    {0x39, 0x4D, 0x3F}, {0x39, 0x4E, 0x40}, {0x42, 0x45, 0x44}};

/* A character taken apart. Letters are low bytes, and 0 is none. */
typedef struct Syllable {
  uint8_t lead, vowel, tail;
} Syllable;

static int index_of(const uint8_t *list, size_t count, uint8_t letter) {
  for (size_t i = 0u; i < count; ++i)
    if (list[i] == letter)
      return (int)i;
  return -1;
}

static uint8_t joined(uint8_t first, uint8_t second) {
  for (size_t i = 0u; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    if (pairs[i][0] == first && pairs[i][1] == second)
      return pairs[i][2];
  return 0u;
}

/* The first of the two letters in one, or 0. The second goes to *second. */
static uint8_t parted(uint8_t both, uint8_t *second) {
  for (size_t i = 0u; i < sizeof(pairs) / sizeof(pairs[0]); ++i)
    if (pairs[i][2] == both) {
      *second = pairs[i][1];
      return pairs[i][0];
    }
  return 0u;
}

bool mpx_hangul_is_letter(uint32_t cp) {
  return cp >= FIRST_LETTER && cp <= LAST_LETTER;
}

static bool is_vowel(uint8_t letter) {
  return letter >= (FIRST_VOWEL & 0xFF);
}

/* The last character of a text, if it is Korean. */
static bool last_of(const char *text, size_t len, Syllable *out) {
  if (len < BYTES)
    return false;
  const uint8_t *p = (const uint8_t *)text + len - BYTES;
  const uint32_t cp = (uint32_t)(p[0] & 0x0Fu) << 12 |
                      (uint32_t)(p[1] & 0x3Fu) << 6 | (p[2] & 0x3Fu);
  *out = (Syllable){0};
  if (mpx_hangul_is_letter(cp)) {
    const uint8_t letter = (uint8_t)cp;
    if (is_vowel(letter))
      out->vowel = letter;
    else
      out->lead = letter;
    return true;
  }
  if (cp < FIRST_SYLLABLE || cp > LAST_SYLLABLE)
    return false;
  const uint32_t n = cp - FIRST_SYLLABLE;
  out->lead = leads[n / (VOWELS * TAILS)];
  out->vowel = (uint8_t)((FIRST_VOWEL & 0xFF) + n / TAILS % VOWELS);
  out->tail = tails[n % TAILS];
  return true;
}

static void put(char *at, Syllable s) {
  uint32_t cp = 0x3100u + (s.lead != 0u ? s.lead : s.vowel);
  if (s.lead != 0u && s.vowel != 0u)
    cp = FIRST_SYLLABLE +
         ((uint32_t)index_of(leads, sizeof(leads), s.lead) * VOWELS +
          (uint32_t)(s.vowel - (FIRST_VOWEL & 0xFF))) *
             TAILS +
         (uint32_t)index_of(tails, TAILS, s.tail);
  at[0] = (char)(0xE0u | cp >> 12);
  at[1] = (char)(0x80u | (cp >> 6 & 0x3Fu));
  at[2] = (char)(0x80u | (cp & 0x3Fu));
  at[3] = '\0';
}

/* Whether the syllable takes the letter. */
static bool takes(Syllable *s, uint8_t letter) {
  if (is_vowel(letter)) {
    if (s->tail != 0u)
      return false;
    if (s->vowel == 0u) {
      s->vowel = letter;
      return true;
    }
    const uint8_t both = joined(s->vowel, letter);
    s->vowel = both != 0u ? both : s->vowel;
    return both != 0u;
  }
  if (s->lead == 0u || s->vowel == 0u)
    return false;
  const uint8_t tail = s->tail == 0u ? letter : joined(s->tail, letter);
  if (tail == 0u || index_of(tails, TAILS, tail) < 0)
    return false;
  s->tail = tail;
  return true;
}

bool mpx_hangul_type(char *text, size_t cap, bool *composing, uint32_t cp) {
  size_t len = strlen(text);
  const uint8_t letter = (uint8_t)cp;
  Syllable last;
  Syllable next = is_vowel(letter) ? (Syllable){0u, letter, 0u}
                                   : (Syllable){letter, 0u, 0u};
  if (*composing && last_of(text, len, &last)) {
    if (takes(&last, letter)) {
      put(text + len - BYTES, last);
      return true;
    }
    if (len + BYTES >= cap)
      return false;
    if (is_vowel(letter) && last.tail != 0u) {
      /* The end of that syllable begins this one. */
      uint8_t second = last.tail;
      last.tail = parted(last.tail, &second);
      next.lead = second;
      put(text + len - BYTES, last);
    }
  }
  if (len + BYTES >= cap)
    return false;
  put(text + len, next);
  *composing = true;
  return true;
}

bool mpx_hangul_delete(char *text, bool *composing) {
  const size_t len = strlen(text);
  Syllable last;
  if (!*composing || !last_of(text, len, &last))
    return false;
  uint8_t second;
  if (last.tail != 0u) {
    last.tail = parted(last.tail, &second);
  } else if (last.vowel != 0u) {
    last.vowel = parted(last.vowel, &second);
  } else {
    last.lead = 0u;
  }
  if (last.lead == 0u && last.vowel == 0u) {
    text[len - BYTES] = '\0';
    *composing = false;
  } else {
    put(text + len - BYTES, last);
  }
  return true;
}
