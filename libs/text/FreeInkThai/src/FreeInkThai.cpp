#include "FreeInkThai.h"

#include <string.h>

namespace freeink {
namespace thai {

// --- classes and clusters --------------------------------------------------------

ThaiClass classify(uint32_t cp) {
  if (cp < 0x0E01 || cp > 0x0E5B) return ThaiClass::None;
  if (cp <= 0x0E2E) return ThaiClass::Consonant;
  switch (cp) {
    case 0x0E2F:  // ฯ
    case 0x0E3F:  // ฿
    case 0x0E46:  // ๆ
    case 0x0E4F:  // ๏
    case 0x0E5A:  // ๚
    case 0x0E5B:  // ๛
      return ThaiClass::Sign;
    case 0x0E30:  // ะ
    case 0x0E32:  // า
    case 0x0E33:  // ำ
    case 0x0E45:  // ๅ
      return ThaiClass::FollowingVowel;
    case 0x0E31:  // ั
    case 0x0E34:  // ิ
    case 0x0E35:  // ี
    case 0x0E36:  // ึ
    case 0x0E37:  // ื
    case 0x0E47:  // ็
      return ThaiClass::AboveVowel;
    case 0x0E38:  // ุ
    case 0x0E39:  // ู
    case 0x0E3A:  // ฺ
      return ThaiClass::BelowVowel;
    case 0x0E48:
    case 0x0E49:
    case 0x0E4A:
    case 0x0E4B:
      return ThaiClass::Tone;
    case 0x0E4C:  // ์
    case 0x0E4D:  // ํ
    case 0x0E4E:  // ๎
      return ThaiClass::AboveMark;
    default:
      break;
  }
  if (cp >= 0x0E40 && cp <= 0x0E44) return ThaiClass::LeadingVowel;
  if (cp >= 0x0E50 && cp <= 0x0E59) return ThaiClass::Digit;
  return ThaiClass::None;  // unassigned (U+0E3B..0E3E)
}

bool clusterBoundary(uint32_t prev, uint32_t cp) {
  if (prev == 0) return true;
  const ThaiClass c = classify(cp);
  const ThaiClass p = classify(prev);
  switch (c) {
    case ThaiClass::AboveVowel:
    case ThaiClass::BelowVowel:
    case ThaiClass::Tone:
    case ThaiClass::AboveMark:
    case ThaiClass::FollowingVowel:
      return false;
    default:
      break;
  }
  if (cp == 0x0E46 || cp == 0x0E2F) return false;      // ๆ ฯ end the word before them
  if (p == ThaiClass::LeadingVowel && c != ThaiClass::None) return false;
  if (prev == 0x0E31 && c == ThaiClass::Consonant) return false;  // mai han akat + final
  if (p == ThaiClass::Digit && c == ThaiClass::Digit) return false;
  return true;
}

// --- dictionary ------------------------------------------------------------------

namespace {

uint32_t readU32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 |
         static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24;
}

constexpr uint32_t kHeader = 24;

}  // namespace

bool ThaiDictionary::init(const uint8_t* blob, uint32_t size) {
  blob_ = nullptr;
  if (blob == nullptr || size < kHeader || memcmp(blob, "FTD1", 4) != 0 || readU32(blob + 4) != 1) {
    return false;
  }
  const uint32_t root = readU32(blob + 8);
  if (root < kHeader || root >= size) return false;
  blob_ = blob;
  size_ = size;
  root_ = root;
  wordCount_ = readU32(blob + 16);
  contentHash_ = readU32(blob + 20);
  return true;
}

uint32_t ThaiDictionary::child(uint32_t node, uint8_t label) const {
  const uint8_t head = blob_[node];
  const uint8_t count = head & 0x7F;
  const uint8_t* labels = blob_ + node + 1;
  // Labels are ascending: binary search.
  int lo = 0;
  int hi = count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) >> 1;
    if (labels[mid] == label) {
      const uint8_t* off = labels + count + 3 * mid;
      const uint32_t target = static_cast<uint32_t>(off[0]) | static_cast<uint32_t>(off[1]) << 8 |
                              static_cast<uint32_t>(off[2]) << 16;
      return target < size_ ? target : 0;
    }
    if (labels[mid] < label) lo = mid + 1;
    else hi = mid - 1;
  }
  return 0;
}

uint8_t ThaiDictionary::prefixes(const uint32_t* cps, uint32_t n, uint8_t* lengths, uint8_t cap) const {
  if (blob_ == nullptr) return 0;
  uint8_t found = 0;
  uint32_t node = root_;
  if (n > kMaxWordLength) n = kMaxWordLength;
  for (uint32_t i = 0; i < n && found < cap; ++i) {
    if (cps[i] < 0x0E01 || cps[i] > 0x0E7F) break;
    node = child(node, static_cast<uint8_t>(cps[i] - 0x0E00));
    if (node == 0) break;
    if (blob_[node] & 0x80) lengths[found++] = static_cast<uint8_t>(i + 1);
  }
  return found;
}

bool ThaiDictionary::contains(const uint32_t* cps, uint32_t n) const {
  if (blob_ == nullptr || n == 0 || n > kMaxWordLength) return false;
  uint32_t node = root_;
  for (uint32_t i = 0; i < n; ++i) {
    if (cps[i] < 0x0E01 || cps[i] > 0x0E7F) return false;
    node = child(node, static_cast<uint8_t>(cps[i] - 0x0E00));
    if (node == 0) return false;
  }
  return (blob_[node] & 0x80) != 0;
}

// --- segmentation ------------------------------------------------------------------

void ThaiSegmenter::segment(const uint32_t* cps, uint16_t n, uint8_t* wordStart) {
  if (n == 0) return;
  if (n > kMaxRun) n = kMaxRun;
  constexpr uint16_t kInf = 0xFFFF;
  for (uint16_t i = 0; i <= n; ++i) {
    unknown_[i] = kInf;
    words_[i] = kInf;
  }
  unknown_[0] = 0;
  words_[0] = 0;

  // Relaxes position `to` from `at`: fewer unknown clusters first, then fewer
  // words. Ties keep the earlier (longer-word) path found first.
  auto relax = [&](uint16_t at, uint16_t to, uint16_t addUnknown, bool unknownStep) {
    const uint16_t u = static_cast<uint16_t>(unknown_[at] + addUnknown);
    const uint16_t w = static_cast<uint16_t>(words_[at] + 1);
    if (u < unknown_[to] || (u == unknown_[to] && w < words_[to])) {
      unknown_[to] = u;
      words_[to] = w;
      from_[to] = at;
      viaUnknown_[to] = unknownStep ? 1 : 0;
    }
  };

  for (uint16_t i = 0; i < n; ++i) {
    if (unknown_[i] == kInf) continue;
    // Only start a word where the text may be cut.
    if (i > 0 && !clusterBoundary(cps[i - 1], cps[i])) continue;
    uint8_t lengths[ThaiDictionary::kMaxWordLength];
    const uint8_t found = dict_.prefixes(cps + i, n - i, lengths, sizeof(lengths));
    for (uint8_t k = found; k-- > 0;) {
      const uint16_t end = static_cast<uint16_t>(i + lengths[k]);
      if (end == n || clusterBoundary(cps[end - 1], cps[end])) relax(i, end, 0, false);
    }
    // Unknown text: one cluster.
    uint16_t end = static_cast<uint16_t>(i + 1);
    while (end < n && !clusterBoundary(cps[end - 1], cps[end])) ++end;
    relax(i, end, static_cast<uint16_t>(end - i), true);
  }

  memset(wordStart, 0, n);
  // Walk back; consecutive unknown clusters merge into one word.
  uint16_t pos = n;
  bool nextUnknown = false;
  while (pos > 0) {
    const uint16_t at = from_[pos];
    const bool unknown = viaUnknown_[pos] != 0;
    if (pos < n && !(unknown && nextUnknown)) wordStart[pos] = 1;
    nextUnknown = unknown;
    pos = at;
  }
  wordStart[0] = 1;
}

// --- mark placement --------------------------------------------------------------

namespace {

bool isTall(uint32_t cp) { return cp == 0x0E1B || cp == 0x0E1D || cp == 0x0E1F || cp == 0x0E2C; }
bool hasRemovableTail(uint32_t cp) { return cp == 0x0E0D || cp == 0x0E10; }  // ญ ฐ

}  // namespace

ClusterPlacement placeMarks(uint32_t base, const GlyphBox& baseBox, const uint32_t* marks,
                            const GlyphBox* markBoxes, uint8_t count, uint16_t sizePx,
                            MarkOffset* out) {
  ClusterPlacement placement{false};
  const int16_t gap = static_cast<int16_t>(sizePx >= 24 ? (sizePx + 12) / 24 : 1);
  // A mark floating more than this above where it would sit is pulled down
  // (fonts without mark positioning draw every tone at upper-vowel height).
  const int16_t slack = gap;
  const bool tall = isTall(base);
  const bool baseInk = baseBox.w > 0 && baseBox.h > 0;

  bool hasBelow = false;
  for (uint8_t i = 0; i < count; ++i) {
    if (classify(marks[i]) == ThaiClass::BelowVowel) hasBelow = true;
  }
  if (hasBelow && hasRemovableTail(base)) placement.clipBaseTail = true;

  // Above: stack from the base's ink top upward.
  int32_t top = baseInk ? baseBox.y : 0;
  bool stacked = false;  // an above mark has been placed already
  int16_t tallShift = 0;
  if (tall && baseInk) tallShift = static_cast<int16_t>(-(sizePx / 8 + gap));
  // Below: hang under the baseline, or under a descender that stays.
  int32_t bottom = 0;
  if (baseInk && !placement.clipBaseTail) {
    const int32_t baseBottom = baseBox.y + static_cast<int32_t>(baseBox.h);
    if (baseBottom > bottom) bottom = baseBottom;
  }

  for (uint8_t i = 0; i < count; ++i) {
    out[i] = {0, 0};
    const GlyphBox& b = markBoxes[i];
    if (b.w == 0 || b.h == 0) continue;
    const ThaiClass c = classify(marks[i]);
    if (c == ThaiClass::BelowVowel) {
      const int32_t want = bottom + gap;
      if (b.y < want) out[i].dy = static_cast<int16_t>(want - b.y);
      bottom = b.y + out[i].dy + static_cast<int32_t>(b.h);
      continue;
    }
    if (c != ThaiClass::AboveVowel && c != ThaiClass::Tone && c != ThaiClass::AboveMark) continue;
    const int32_t markBottom = b.y + static_cast<int32_t>(b.h);
    if (tall && !stacked) {
      // Beside the ascender at the font's own height.
      out[i].dx = tallShift;
    } else {
      const int32_t want = top - gap;  // bottom of this mark
      if (stacked || markBottom > want || markBottom < want - slack) {
        out[i].dy = static_cast<int16_t>(want - markBottom);
      }
      out[i].dx = tallShift;
    }
    top = b.y + out[i].dy;
    stacked = true;
  }
  return placement;
}

}  // namespace thai
}  // namespace freeink
