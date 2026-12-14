#pragma once

// Text helpers for the T-Deck's on-device chat: turning UTF-8 into what the screen's fonts can draw,
// and breaking it into lines. Plain C++ with no Arduino dependencies, so the native tests can check it.

#include <stddef.h>
#include <stdint.h>

namespace textlayout {

// Drawn as a small box: a character the fonts don't have (an emoji, a script other than Latin).
constexpr char kMissing = 0x7F;

// Converts UTF-8 into the single-byte characters the screen draws: printable ASCII as it is, line breaks
// kept, common punctuation and accented Latin letters as their nearest ASCII, and anything else as one
// kMissing (an emoji with its modifiers and joiners counts as one). Always terminates `out` when cap > 0.
// Returns the length written.
size_t toScreenText(const char* utf8, char* out, size_t cap);

// Width in pixels of one screen character.
typedef int (*CharWidth)(void* ctx, char c);

struct Line {
  uint16_t start;
  uint16_t len;
};

// Breaks `text` into lines no wider than `max_width`: at '\n', at spaces where it can, and inside a word
// only when the word alone is too wide. Spaces at the end of a line, and where a wrapped line starts,
// are left out. Returns the number of lines (0 for empty text), at most `max_lines`.
int wrap(const char* text, int max_width, CharWidth width, void* ctx, Line* lines, int max_lines);

// Width in pixels of the first `len` characters of `text`.
int textWidth(const char* text, size_t len, CharWidth width, void* ctx);

}  // namespace textlayout
