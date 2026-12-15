#include "text/WordBreaker.h"

#include "linebreak.h"

namespace freeink {
namespace book {

namespace {

uint32_t decode(const char* s, uint32_t len, uint32_t& i) {
  const uint8_t c = static_cast<uint8_t>(s[i]);
  uint32_t cp;
  uint32_t n;
  if (c < 0x80) { cp = c; n = 1; }
  else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
  else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
  else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 4; }
  else { ++i; return 0xFFFD; }
  if (i + n > len) { i = len; return 0xFFFD; }
  for (uint32_t k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & 0x3F);
  i += n;
  return cp;
}

bool isCombiningDiacritic(uint32_t cp) {
  return (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
         (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) ||
         (cp >= 0xFE20 && cp <= 0xFE2F);
}

}  // namespace

bool WordBreaker::canCut(uint32_t prev, uint32_t cp) {
  if (isCombiningDiacritic(cp)) return false;
  if (thai::isThai(prev) || thai::isThai(cp)) return thai::clusterBoundary(prev, cp);
  return true;
}

void WordBreaker::refine(const char* text, uint32_t len, char* breaks) {
  if (!dict_.ready()) return;
  // Cheap reject: Thai is U+0E00..0E7F, lead byte 0xE0 then 0xB8/0xB9.
  bool any = false;
  for (uint32_t b = 0; b + 1 < len; ++b) {
    if (static_cast<uint8_t>(text[b]) == 0xE0 &&
        (static_cast<uint8_t>(text[b + 1]) & 0xFE) == 0xB8) {
      any = true;
      break;
    }
  }
  if (!any) return;

  uint16_t n = 0;
  uint32_t i = 0;
  while (i < len) {
    const uint32_t cp = decode(text, len, i);
    if (thai::isThai(cp)) {
      cps_[n] = cp;
      ends_[n] = i;
      ++n;
      if (n == thai::ThaiSegmenter::kMaxRun) {
        // A full buffer: segment it, then carry the last (possibly cut)
        // word over into the next batch so it is segmented whole.
        segmenter_.segment(cps_, n, starts_);
        uint16_t keep = n;
        while (keep > 1 && !starts_[keep - 1]) --keep;
        --keep;  // index of the last word start
        if (keep == 0) keep = n - 1;  // one giant unknown word: carry one codepoint
        refineRun(breaks, keep + 1);  // positions up to that word's start
        const uint16_t carry = static_cast<uint16_t>(n - keep);
        for (uint16_t k = 0; k < carry; ++k) {
          cps_[k] = cps_[keep + k];
          ends_[k] = ends_[keep + k];
        }
        n = carry;
      }
      continue;
    }
    if (n > 0) {
      segmenter_.segment(cps_, n, starts_);
      refineRun(breaks, n);
      n = 0;
    }
  }
  if (n > 0) {
    segmenter_.segment(cps_, n, starts_);
    refineRun(breaks, n);
  }
}

// Applies starts_[1..n) to the opportunities between cps_[k-1] and cps_[k].
void WordBreaker::refineRun(char* breaks, uint16_t n) {
  for (uint16_t k = 1; k < n; ++k) {
    char& slot = breaks[ends_[k - 1] - 1];
    if (slot == LINEBREAK_MUSTBREAK) continue;
    slot = starts_[k] ? LINEBREAK_ALLOWBREAK : LINEBREAK_NOBREAK;
  }
}

}  // namespace book
}  // namespace freeink
