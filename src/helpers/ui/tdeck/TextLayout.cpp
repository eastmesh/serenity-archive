#include "TextLayout.h"

#include <string.h>

namespace textlayout {

namespace {

// U+00C0 to U+00FF as their nearest ASCII.
const char kLatin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
                       "aaaaaaaceeeeiiiidnooooo/ouuuuyty";

// Decodes one UTF-8 sequence at `s`. Sets *n to the bytes used (at least 1) and returns the code point,
// or -1 for a malformed sequence.
long decode(const unsigned char* s, size_t* n) {
  const unsigned char c = s[0];
  int extra;
  long cp;
  if (c < 0x80) {
    *n = 1;
    return c;
  } else if (c >= 0xC2 && c <= 0xDF) {
    extra = 1;
    cp = c & 0x1F;
  } else if (c >= 0xE0 && c <= 0xEF) {
    extra = 2;
    cp = c & 0x0F;
  } else if (c >= 0xF0 && c <= 0xF4) {
    extra = 3;
    cp = c & 0x07;
  } else {
    *n = 1;
    return -1;
  }
  for (int i = 1; i <= extra; i++) {
    if ((s[i] & 0xC0) != 0x80) {  // also stops at the terminating zero
      *n = i;
      return -1;
    }
    cp = (cp << 6) | (s[i] & 0x3F);
  }
  *n = extra + 1;
  if ((extra == 2 && cp < 0x800) || (extra == 3 && (cp < 0x10000 || cp > 0x10FFFF)) ||
      (cp >= 0xD800 && cp <= 0xDFFF)) {
    return -1;
  }
  return cp;
}

// Code points that only change the character before them (joiners, variation selectors, skin tones,
// combining accents, tags): left out, so an emoji sequence shows as one box.
bool isModifier(long cp) {
  return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x200B && cp <= 0x200F) || cp == 0x20E3 ||
         (cp >= 0xFE00 && cp <= 0xFE0F) || (cp >= 0x1F3FB && cp <= 0x1F3FF) || (cp >= 0xE0020 && cp <= 0xE007F);
}

// The ASCII for a code point outside ASCII, or nullptr when there is none.
const char* asciiFor(long cp, char* one) {
  if (cp >= 0xC0 && cp <= 0xFF) {
    one[0] = kLatin1[cp - 0xC0];
    one[1] = 0;
    return one;
  }
  switch (cp) {
    case 0xA0: case 0x2002: case 0x2003: case 0x2009: case 0x202F: return " ";
    case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x2032: case 0xB4: return "'";
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: case 0xAB: case 0xBB: return "\"";
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return "-";
    case 0x2026: return "...";
    case 0x2022: case 0xB7: return "*";
    case 0xB0: return "o";
    case 0x20AC: return "EUR";
    case 0xA3: return "GBP";
    default: return nullptr;
  }
}

}  // namespace

size_t toScreenText(const char* utf8, char* out, size_t cap) {
  if (cap == 0) return 0;
  size_t len = 0;
  const unsigned char* s = reinterpret_cast<const unsigned char*>(utf8 != nullptr ? utf8 : "");
  while (*s != 0) {
    size_t n;
    const long cp = decode(s, &n);
    s += n;
    char one[2];
    const char* put;
    if (cp == '\n') {
      put = "\n";
    } else if (cp == '\t') {
      put = " ";
    } else if (cp >= 0x20 && cp < 0x7F) {
      one[0] = static_cast<char>(cp);
      one[1] = 0;
      put = one;
    } else if (cp >= 0 && (cp < 0x20 || cp == 0x7F || isModifier(cp))) {
      continue;  // other control characters, and modifiers
    } else {
      put = cp < 0 ? nullptr : asciiFor(cp, one);
      if (put == nullptr) {
        static const char missing[2] = {kMissing, 0};
        put = missing;
      }
    }
    const size_t n_put = strlen(put);
    if (len + n_put >= cap) break;
    memcpy(&out[len], put, n_put);
    len += n_put;
  }
  out[len] = 0;
  return len;
}

int wrap(const char* text, int max_width, CharWidth width, void* ctx, Line* lines, int max_lines) {
  const size_t len = strlen(text);
  int count = 0;
  size_t i = 0;
  while (i < len && count < max_lines) {
    const size_t start = i;
    size_t j = i;
    size_t last_space = len;  // none yet
    int w = 0;
    while (j < len && text[j] != '\n') {
      const int cw = width(ctx, text[j]);
      if (w + cw > max_width && j > start) break;
      if (text[j] == ' ') last_space = j;
      w += cw;
      j++;
    }
    size_t end, next;
    bool wrapped = false;
    if (j >= len || text[j] == '\n') {
      end = j;
      next = j < len ? j + 1 : j;
    } else if (text[j] == ' ') {  // the line is full just before a space
      end = j;
      next = j;
      wrapped = true;
    } else if (last_space != len && last_space > start) {
      end = last_space;
      next = last_space + 1;
      wrapped = true;
    } else {  // one word wider than the line
      end = j;
      next = j;
      wrapped = true;
    }
    while (end > start && text[end - 1] == ' ') end--;
    lines[count].start = static_cast<uint16_t>(start);
    lines[count].len = static_cast<uint16_t>(end - start);
    count++;
    i = next;
    if (wrapped) {
      while (i < len && text[i] == ' ') i++;
    }
  }
  return count;
}

int textWidth(const char* text, size_t len, CharWidth width, void* ctx) {
  int w = 0;
  for (size_t i = 0; i < len && text[i] != 0; i++) w += width(ctx, text[i]);
  return w;
}

}  // namespace textlayout
