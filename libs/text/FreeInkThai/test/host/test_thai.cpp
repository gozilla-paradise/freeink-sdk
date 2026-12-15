// FreeInkThai host tests: classes, cluster boundaries, dictionary, segmentation
// goldens and mark placement. Usage: test_thai DICT.bin SEGMENT_GOLDENS.txt
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "FreeInkThai.h"

using namespace freeink::thai;

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    ++checks;                                                          \
    if (!(cond)) {                                                     \
      ++failures;                                                      \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                  \
  } while (0)

static std::vector<uint32_t> decode(const std::string& s) {
  std::vector<uint32_t> out;
  for (size_t i = 0; i < s.size();) {
    const uint8_t c = static_cast<uint8_t>(s[i]);
    uint32_t cp;
    int n;
    if (c < 0x80) { cp = c; n = 1; }
    else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
    else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
    else { cp = c & 0x07; n = 4; }
    for (int k = 1; k < n; ++k) cp = (cp << 6) | (static_cast<uint8_t>(s[i + k]) & 0x3F);
    out.push_back(cp);
    i += n;
  }
  return out;
}

static std::string encode(const std::vector<uint32_t>& cps, size_t a, size_t b) {
  std::string s;
  for (size_t i = a; i < b; ++i) {
    const uint32_t cp = cps[i];
    if (cp < 0x80) s += static_cast<char>(cp);
    else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
    else { s += static_cast<char>(0xE0 | (cp >> 12)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
  }
  return s;
}

static std::vector<uint8_t> readFile(const char* path) {
  std::vector<uint8_t> data;
  FILE* f = fopen(path, "rb");
  if (!f) return data;
  fseek(f, 0, SEEK_END);
  data.resize(static_cast<size_t>(ftell(f)));
  fseek(f, 0, SEEK_SET);
  if (fread(data.data(), 1, data.size(), f) != data.size()) data.clear();
  fclose(f);
  return data;
}

static std::string segmentLine(ThaiSegmenter& seg, const std::string& line) {
  const std::vector<uint32_t> cps = decode(line);
  std::vector<uint8_t> starts(cps.size());
  seg.segment(cps.data(), static_cast<uint16_t>(cps.size()), starts.data());
  std::string out;
  size_t from = 0;
  for (size_t i = 1; i <= cps.size(); ++i) {
    if (i == cps.size() || starts[i]) {
      if (!out.empty()) out += "|";
      out += encode(cps, from, i);
      from = i;
    }
  }
  return out;
}

static void testClasses() {
  CHECK(classify(0x0E01) == ThaiClass::Consonant);
  CHECK(classify(0x0E2E) == ThaiClass::Consonant);
  CHECK(classify(0x0E40) == ThaiClass::LeadingVowel);
  CHECK(classify(0x0E44) == ThaiClass::LeadingVowel);
  CHECK(classify(0x0E33) == ThaiClass::FollowingVowel);
  CHECK(classify(0x0E31) == ThaiClass::AboveVowel);
  CHECK(classify(0x0E38) == ThaiClass::BelowVowel);
  CHECK(classify(0x0E49) == ThaiClass::Tone);
  CHECK(classify(0x0E4C) == ThaiClass::AboveMark);
  CHECK(classify(0x0E51) == ThaiClass::Digit);
  CHECK(classify(0x0E46) == ThaiClass::Sign);
  CHECK(classify('a') == ThaiClass::None);
  CHECK(classify(0x0E3B) == ThaiClass::None);
  CHECK(isCombining(0x0E48));
  CHECK(!isCombining(0x0E32));
}

static void testClusters() {
  // Never before a mark or following vowel.
  CHECK(!clusterBoundary(0x0E01, 0x0E48));  // ก่
  CHECK(!clusterBoundary(0x0E19, 0x0E33));  // นำ
  CHECK(!clusterBoundary(0x0E1B, 0x0E35));  // ปี
  // Never after a leading vowel.
  CHECK(!clusterBoundary(0x0E40, 0x0E01));  // เก
  // Mai han akat keeps its final.
  CHECK(!clusterBoundary(0x0E31, 0x0E19));  // ั + น
  // ๆ stays with its word.
  CHECK(!clusterBoundary(0x0E01, 0x0E46));
  // Ordinary consonant pairs are boundaries.
  CHECK(clusterBoundary(0x0E01, 0x0E02));
  CHECK(clusterBoundary(0x0E32, 0x0E01));   // า | ก
  CHECK(clusterBoundary(0x0E48, 0x0E40));   // ่ | เ
  CHECK(clusterBoundary(0, 0x0E40));
  CHECK(clusterBoundary('a', 0x0E01));
  CHECK(!clusterBoundary(0x0E51, 0x0E52));  // digits stay together
}

static void testDictionary(const ThaiDictionary& dict) {
  CHECK(dict.ready());
  CHECK(dict.wordCount() > 20000);
  const std::vector<uint32_t> thai = decode("ภาษาไทย");
  CHECK(dict.contains(thai.data(), 4));   // ภาษา
  CHECK(!dict.contains(thai.data(), 5));  // ภาษาไ
  uint8_t lens[8];
  const std::vector<uint32_t> sch = decode("โรงเรียน");
  const uint8_t n = dict.prefixes(sch.data(), static_cast<uint32_t>(sch.size()), lens, 8);
  CHECK(n >= 2);
  CHECK(n > 0 && lens[n - 1] == 8);  // the whole word
  for (uint8_t i = 1; i < n; ++i) CHECK(lens[i] > lens[i - 1]);
  ThaiDictionary bad;
  const uint8_t junk[32] = {};
  CHECK(!bad.init(junk, sizeof(junk)));
  CHECK(!bad.ready());
  CHECK(bad.prefixes(thai.data(), 4, lens, 8) == 0);
}

static void testSegmentation(ThaiSegmenter& seg, const char* goldensPath) {
  FILE* f = fopen(goldensPath, "r");
  CHECK(f != nullptr);
  if (!f) return;
  char buf[4096];
  int lines = 0;
  while (fgets(buf, sizeof(buf), f)) {
    std::string expect(buf);
    while (!expect.empty() && (expect.back() == '\n' || expect.back() == '\r')) expect.pop_back();
    if (expect.empty() || expect[0] == '#') continue;
    std::string plain;
    for (char c : expect) if (c != '|') plain += c;
    const std::string got = segmentLine(seg, plain);
    ++lines;
    ++checks;
    if (got != expect) {
      ++failures;
      fprintf(stderr, "FAIL segment:\n  want %s\n  got  %s\n", expect.c_str(), got.c_str());
    }
  }
  fclose(f);
  CHECK(lines >= 10);

  // Every word start is a cluster boundary, and unknown text stays whole.
  const std::string mixed = "ซฺฌฺฎฺพยพฺษเกม";
  const std::vector<uint32_t> cps = decode(mixed);
  std::vector<uint8_t> starts(cps.size());
  seg.segment(cps.data(), static_cast<uint16_t>(cps.size()), starts.data());
  CHECK(starts[0] == 1);
  for (size_t i = 1; i < cps.size(); ++i) {
    if (starts[i]) CHECK(clusterBoundary(cps[i - 1], cps[i]));
  }
  // A long run is clamped, not overrun.
  std::vector<uint32_t> longRun(400, 0x0E01);
  std::vector<uint8_t> longStarts(400, 0xAA);
  seg.segment(longRun.data(), 400, longStarts.data());
  CHECK(longStarts[0] == 1);
  CHECK(longStarts[ThaiSegmenter::kMaxRun] == 0xAA);  // untouched past the clamp
}

static void testMarks() {
  const uint16_t size = 24;
  // Natural positions as a font without GPOS might give them: every above
  // mark at the same height, overlapping the base's top.
  const GlyphBox base{0, -12, 10, 12};   // a short consonant, top at y=-12
  const GlyphBox upper{2, -16, 6, 3};    // sara ii, bottom at -13: already above
  const GlyphBox tone{3, -16, 4, 4};     // mai ek at the same height as the vowel
  {
    const uint32_t marks[2] = {0x0E35, 0x0E48};
    const GlyphBox boxes[2] = {upper, tone};
    MarkOffset out[2];
    placeMarks(0x0E17, base, marks, boxes, 2, size, out);
    // The vowel sits just above the base top; the tone above the vowel.
    const int vowelTop = upper.y + out[0].dy;
    const int vowelBottom = vowelTop + upper.h;
    const int toneBottom = tone.y + out[1].dy + tone.h;
    CHECK(vowelBottom <= base.y);
    CHECK(toneBottom <= vowelTop);
    CHECK(out[0].dx == 0 && out[1].dx == 0);
  }
  {
    // A tone with no vowel under it is pulled down near the base.
    const GlyphBox highTone{3, -24, 4, 4};
    const uint32_t marks[1] = {0x0E48};
    MarkOffset out[1];
    placeMarks(0x0E01, base, marks, &highTone, 1, size, out);
    const int bottom = highTone.y + out[0].dy + highTone.h;
    CHECK(bottom <= base.y);
    CHECK(bottom >= base.y - 4);
  }
  {
    // Tall consonant: above marks shift left, out of the ascender.
    const GlyphBox pla{0, -16, 10, 16};
    const uint32_t marks[2] = {0x0E35, 0x0E48};
    const GlyphBox boxes[2] = {upper, tone};
    MarkOffset out[2];
    placeMarks(0x0E1B, pla, marks, boxes, 2, size, out);
    CHECK(out[0].dx < 0);
    CHECK(out[1].dx < 0);
    CHECK(tone.y + out[1].dy + tone.h <= upper.y + out[0].dy);
  }
  {
    // ฎ: the lower vowel goes under the descender.
    const GlyphBox doChada{0, -12, 10, 16};  // descends 4 px
    const GlyphBox below{2, 1, 5, 4};
    const uint32_t marks[1] = {0x0E38};
    MarkOffset out[1];
    const ClusterPlacement p = placeMarks(0x0E0E, doChada, marks, &below, 1, size, out);
    CHECK(!p.clipBaseTail);
    CHECK(below.y + out[0].dy > 4);
    // ญ: the tail is clipped instead, so the vowel stays put.
    const ClusterPlacement q = placeMarks(0x0E0D, doChada, marks, &below, 1, size, out);
    CHECK(q.clipBaseTail);
    CHECK(out[0].dy == 0);
  }
  {
    // Empty boxes (spaces, missing glyphs) are left alone.
    const GlyphBox empty{0, 0, 0, 0};
    const uint32_t marks[1] = {0x0E48};
    MarkOffset out[1] = {{5, 5}};
    placeMarks(0x0E01, base, marks, &empty, 1, size, out);
    CHECK(out[0].dx == 0 && out[0].dy == 0);
  }
}

int main(int argc, char** argv) {
  if (argc != 3) {
    fprintf(stderr, "usage: test_thai DICT.bin GOLDENS.txt\n");
    return 2;
  }
  const std::vector<uint8_t> blob = readFile(argv[1]);
  ThaiDictionary dict;
  dict.init(blob.data(), static_cast<uint32_t>(blob.size()));
  static ThaiSegmenter seg(dict);
  testClasses();
  testClusters();
  testDictionary(dict);
  testSegmentation(seg, argv[2]);
  testMarks();
  printf("  dictionary %u words, %zu bytes, hash %08x; segmenter %zu B\n", dict.wordCount(), blob.size(),
         dict.contentHash(), sizeof(ThaiSegmenter));
  printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
