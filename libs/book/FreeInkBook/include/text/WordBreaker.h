#pragma once

// Dictionary word breaking for scripts written without spaces (Thai).
//
// libunibreak (UAX #14) gives a run of Thai no break opportunities at all, so
// layout would cut Thai mid-word — even between a consonant and its marks.
// When LayoutParams::wordBreaker is set, layout calls refine() right after
// UAX #14: inside every Thai run it allows a break at each word boundary
// (FreeInkThai's dictionary segmenter) and forbids it everywhere else. The
// forced overflow cut then snaps back to a cluster boundary (canCut()).
//
// Holds the segmenter's working buffers (~3 KB): one instance per layout
// thread; refine() is not re-entrant.

#include <stdint.h>

#include "FreeInkThai.h"

namespace freeink {
namespace book {

class WordBreaker {
 public:
  explicit WordBreaker(const thai::ThaiDictionary& dict) : dict_(dict), segmenter_(dict) {}

  bool ready() const { return dict_.ready(); }
  // Changes when the dictionary does — folded into the page-cache key.
  uint32_t contentHash() const { return dict_.ready() ? dict_.contentHash() : 0; }

  // Rewrites the UAX #14 opportunities in breaks[0..len) (libunibreak
  // layout: breaks[b] is the opportunity after byte b) for the UTF-8 text.
  // Only positions between two Thai codepoints change.
  void refine(const char* text, uint32_t len, char* breaks);

  // False when a cut between `prev` and `cp` would split a cluster (a base
  // from its marks, a leading vowel from its consonant). Script-agnostic for
  // combining diacritics, Thai rules otherwise.
  static bool canCut(uint32_t prev, uint32_t cp);

 private:
  void refineRun(char* breaks, uint16_t n);
  const thai::ThaiDictionary& dict_;
  thai::ThaiSegmenter segmenter_;
  uint32_t cps_[thai::ThaiSegmenter::kMaxRun];
  uint32_t ends_[thai::ThaiSegmenter::kMaxRun];  // byte offset just past each codepoint
  uint8_t starts_[thai::ThaiSegmenter::kMaxRun];
};

}  // namespace book
}  // namespace freeink
