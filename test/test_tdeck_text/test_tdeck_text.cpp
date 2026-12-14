#include <gtest/gtest.h>

#include <helpers/ui/tdeck/TextLayout.h>

#include <string>
#include <vector>

using textlayout::kMissing;

namespace {

std::string screen(const char* s, size_t cap = 128) {
  std::vector<char> out(cap);
  textlayout::toScreenText(s, out.data(), cap);
  return std::string(out.data());
}

// Every character is 1 wide, so widths are character counts.
int unitWidth(void*, char) { return 1; }

std::vector<std::string> wrapped(const char* text, int width) {
  textlayout::Line lines[16];
  int n = textlayout::wrap(text, width, unitWidth, nullptr, lines, 16);
  std::vector<std::string> out;
  for (int i = 0; i < n; i++) out.emplace_back(text + lines[i].start, lines[i].len);
  return out;
}

}  // namespace

TEST(TDeckText, KeepsAscii) {
  EXPECT_EQ(screen("Hello, world! 123 ~"), "Hello, world! 123 ~");
  EXPECT_EQ(screen("two\nlines"), "two\nlines");
  EXPECT_EQ(screen("tab\there"), "tab here");
  EXPECT_EQ(screen("bell\a gone"), "bell gone");
}

TEST(TDeckText, FoldsLatinAndPunctuation) {
  EXPECT_EQ(screen("Caf\xC3\xA9 \xC3\x9C" "ber Stra\xC3\x9F" "e"), "Cafe Uber Strase");
  EXPECT_EQ(screen("\xE2\x80\x9Cquoted\xE2\x80\x9D it\xE2\x80\x99s"), "\"quoted\" it's");
  EXPECT_EQ(screen("wait\xE2\x80\xA6 a\xE2\x80\x94" "b"), "wait... a-b");
}

TEST(TDeckText, OneBoxPerEmoji) {
  std::string box(1, kMissing);
  EXPECT_EQ(screen("hi \xF0\x9F\x91\x8D"), "hi " + box);                       // thumbs up
  EXPECT_EQ(screen("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD!"), box + "!");           // with a skin tone
  EXPECT_EQ(screen("\xE2\x9D\xA4\xEF\xB8\x8F"), box);                          // heart with variation selector
  EXPECT_EQ(screen("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x92\xBB"), box + box);  // ZWJ sequence: two pictures
  EXPECT_EQ(screen("\xD0\x9F\xD1\x80\xD0\xB8"), box + box + box);              // Cyrillic
}

TEST(TDeckText, BadBytesAreBoxes) {
  std::string box(1, kMissing);
  EXPECT_EQ(screen("a\xFF" "b"), "a" + box + "b");
  EXPECT_EQ(screen("a\xC3"), "a" + box);  // cut short
  EXPECT_EQ(screen("\xED\xA0\x80"), box);  // surrogate
}

TEST(TDeckText, StopsAtCapacity) {
  EXPECT_EQ(screen("abcdefgh", 5), "abcd");
  EXPECT_EQ(screen("ab\xE2\x80\xA6", 5), "ab");  // "..." doesn't fit whole
  char out[1] = {'x'};
  EXPECT_EQ(textlayout::toScreenText("abc", out, 1), 0u);
  EXPECT_EQ(out[0], 0);
}

TEST(TDeckText, WrapsAtSpaces) {
  EXPECT_EQ(wrapped("the quick brown fox", 10), (std::vector<std::string>{"the quick", "brown fox"}));
  EXPECT_EQ(wrapped("exactly ten", 11), (std::vector<std::string>{"exactly ten"}));
  EXPECT_EQ(wrapped("abcde fghij", 5), (std::vector<std::string>{"abcde", "fghij"}));
  EXPECT_EQ(wrapped("a   b", 2), (std::vector<std::string>{"a", "b"}));
}

TEST(TDeckText, BreaksLongWords) {
  EXPECT_EQ(wrapped("abcdefghij", 4), (std::vector<std::string>{"abcd", "efgh", "ij"}));
  EXPECT_EQ(wrapped("hi abcdefghij", 4), (std::vector<std::string>{"hi", "abcd", "efgh", "ij"}));
}

TEST(TDeckText, KeepsLineBreaks) {
  EXPECT_EQ(wrapped("one\ntwo", 10), (std::vector<std::string>{"one", "two"}));
  EXPECT_EQ(wrapped("one\n\nthree", 10), (std::vector<std::string>{"one", "", "three"}));
  EXPECT_TRUE(wrapped("", 10).empty());
}

TEST(TDeckText, StopsAtMaxLines) {
  textlayout::Line lines[2];
  EXPECT_EQ(textlayout::wrap("a b c d", 1, unitWidth, nullptr, lines, 2), 2);
}

TEST(TDeckText, MeasuresWidth) {
  EXPECT_EQ(textlayout::textWidth("abc", 2, unitWidth, nullptr), 2);
  EXPECT_EQ(textlayout::textWidth("ab", 10, unitWidth, nullptr), 2);
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
