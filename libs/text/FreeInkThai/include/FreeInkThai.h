#pragma once

// FreeInk SDK — Thai text support (FreeInkThai).
//
// Thai is written without spaces between words, stacks vowel and tone marks
// above and below its consonants, and has letters that must never be split
// from their neighbours (a leading vowel from the consonant it precedes, a
// mark from its base). This library gives a layout or rendering engine what
// it needs for that, with no allocation and no dependencies:
//
//   * classify() — the character classes of U+0E00..U+0E7F;
//   * clusterBoundary() — where text may be cut at all (a simplified Thai
//     Character Cluster rule set);
//   * ThaiDictionary + ThaiSegmenter — dictionary word segmentation (minimum
//     unknown text, then fewest words), so lines break between words;
//   * placeMarks() — where to draw the marks of one cluster so they stack
//     instead of colliding, from glyph ink boxes alone (works with any font).

#include <stddef.h>
#include <stdint.h>

namespace freeink {
namespace thai {

enum class ThaiClass : uint8_t {
  None,            // not Thai
  Consonant,       // ก..ฮ (U+0E01..U+0E2E)
  LeadingVowel,    // เ แ โ ใ ไ — written before the consonant they follow in speech
  FollowingVowel,  // ะ า ำ ๅ — spacing vowels after the consonant
  AboveVowel,      // ั ิ ี ึ ื ็
  BelowVowel,      // ุ ู ฺ
  Tone,            // ่ ้ ๊ ๋
  AboveMark,       // ์ ํ ๎ (thanthakhat, nikhahit, yamakkan)
  Sign,            // ฯ ๆ ฿ ๏ ๚ ๛
  Digit,           // ๐..๙
};

ThaiClass classify(uint32_t cp);

inline bool isThai(uint32_t cp) { return cp >= 0x0E01 && cp <= 0x0E5B; }

// A non-spacing mark drawn over or under its base (above/below vowels, tones,
// above marks).
inline bool isCombining(uint32_t cp) {
  const ThaiClass c = classify(cp);
  return c == ThaiClass::AboveVowel || c == ThaiClass::BelowVowel || c == ThaiClass::Tone ||
         c == ThaiClass::AboveMark;
}

// True when text may be cut between `prev` and `cp` (both codepoints; prev =
// 0 at the start of text). False inside a cluster: before a mark or a
// following vowel, after a leading vowel, after mai han akat (it needs its
// final consonant), before ๆ/ฯ, and between Thai digits. Any pair that is not
// Thai on both relevant sides is a boundary.
bool clusterBoundary(uint32_t prev, uint32_t cp);

// --- dictionary ----------------------------------------------------------------

// A compiled word list (tools/build_dict.py), read in place: point it at
// flash, a memory-mapped partition or a loaded file. Nothing is copied.
class ThaiDictionary {
 public:
  static constexpr uint8_t kMaxWordLength = 64;  // codepoints; longer entries are never reported

  bool init(const uint8_t* blob, uint32_t size);
  bool ready() const { return blob_ != nullptr; }
  uint32_t wordCount() const { return wordCount_; }
  // FNV-1a of the source word list: changes when the dictionary does.
  uint32_t contentHash() const { return contentHash_; }

  // Lengths (in codepoints) of every dictionary word that is a prefix of
  // cps[0..n), ascending. Returns how many were written (at most `cap`).
  uint8_t prefixes(const uint32_t* cps, uint32_t n, uint8_t* lengths, uint8_t cap) const;
  bool contains(const uint32_t* cps, uint32_t n) const;

 private:
  uint32_t child(uint32_t node, uint8_t label) const;  // 0 = none
  const uint8_t* blob_ = nullptr;
  uint32_t size_ = 0;
  uint32_t root_ = 0;
  uint32_t wordCount_ = 0;
  uint32_t contentHash_ = 0;
};

// Splits runs of Thai into words. Holds its working buffers (~3 KB), so keep
// one instance per thread of layout; it is not re-entrant.
class ThaiSegmenter {
 public:
  static constexpr uint16_t kMaxRun = 256;  // codepoints per segment() call

  explicit ThaiSegmenter(const ThaiDictionary& dict) : dict_(dict) {}

  // cps[0..n) is a run of Thai codepoints (n <= kMaxRun). Sets wordStart[i]
  // to 1 when a word begins at cps[i] (wordStart[0] is always 1), else 0.
  // Dictionary words are preferred; text the dictionary does not know is kept
  // together as one word (cluster boundaries inside it are still valid
  // emergency cut points via clusterBoundary()).
  void segment(const uint32_t* cps, uint16_t n, uint8_t* wordStart);

 private:
  const ThaiDictionary& dict_;
  // DP over cut positions: (unknown clusters, words) to reach position i,
  // and the step that got there.
  uint16_t unknown_[kMaxRun + 1];
  uint16_t words_[kMaxRun + 1];
  uint16_t from_[kMaxRun + 1];
  uint8_t viaUnknown_[kMaxRun + 1];
};

// --- mark placement ------------------------------------------------------------

// A glyph's ink box relative to the base's pen position: x grows right, y
// grows down, the baseline is y = 0 (so x = pen offset + xoff, y = yoff for a
// FreeInkFont GlyphBitmap).
struct GlyphBox {
  int16_t x;
  int16_t y;
  uint16_t w;
  uint16_t h;
};

struct MarkOffset {
  int16_t dx;
  int16_t dy;
};

struct ClusterPlacement {
  bool clipBaseTail;  // draw the base only down to the baseline (ญ ฐ over a lower vowel)
};

constexpr uint8_t kMaxClusterMarks = 4;

// Computes where to draw the combining marks that follow `base`, from ink
// boxes at their natural (font-designed) positions. Above marks stack in
// order (vowel or nikhahit, then tone or thanthakhat) a small gap above what
// is beneath them; marks over the tall consonants ป ฝ ฟ ฬ shift left of the
// ascender; lower vowels clear the descenders of ฎ ฏ, while ญ ฐ lose their
// tail instead. Marks with an empty box are left in place.
ClusterPlacement placeMarks(uint32_t base, const GlyphBox& baseBox, const uint32_t* marks,
                            const GlyphBox* markBoxes, uint8_t count, uint16_t sizePx,
                            MarkOffset* out);

}  // namespace thai
}  // namespace freeink
