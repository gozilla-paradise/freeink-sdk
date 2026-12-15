// FreeInkBook — Page → 1bpp framebuffer compositor.

#include "render/PageRenderer.h"

#include <string.h>

#include "FreeInkThai.h"
#include "render/ImageRenderer.h"

namespace freeink {
namespace book {

namespace {

constexpr uint8_t kInkThreshold = 120;  // Mono1Sharp: coverage above this is ink

// Mono1Dithered text contrast curve. Dithering raw coverage linearly reads
// washed out on e-paper: every edge pixel goes probabilistically gray, and
// at body sizes edges are a large share of each glyph. Instead: a solid ink
// core (>= kInkSolid always plots), a faint fringe that never plots
// (< kInkFloor), and a narrow edge band between them dithered at boosted
// contrast — stems stay black, edges stay smooth.
constexpr uint8_t kInkSolid = 140;
constexpr uint8_t kInkFloor = 40;

// Mono1Gray: coverage from kGrayFloor is gray, from kGraySolid black. A lower
// floor fills in the counters of small Thai vowels; a higher solid level
// leaves one-pixel stems gray and thin at body sizes.
constexpr uint8_t kGrayFloor = 64;
constexpr uint8_t kGraySolid = 152;

// Bayer 4×4 (0..255 domain) — the same matrix DisplayTarget uses for alpha
// fonts, so SDK chrome and book pages dither identically.
constexpr uint8_t kBayer4[4][4] = {
    {15, 135, 45, 165}, {195, 75, 225, 105}, {60, 180, 30, 150}, {240, 120, 210, 90}};

// Maps a page-logical pixel into panel space (transforms match DisplayTarget).
// Returns false when the pixel is out of bounds.
inline bool toPanel(const FrameTarget& t, int32_t x, int32_t y, int32_t& px, int32_t& py) {
  const int32_t lw = t.rotation == FrameRotation::Portrait ||
                             t.rotation == FrameRotation::PortraitInverted
                         ? t.height
                         : t.width;
  const int32_t lh = lw == t.height ? t.width : t.height;
  if (x < 0 || y < 0 || x >= lw || y >= lh) return false;
  switch (t.rotation) {
    case FrameRotation::Portrait:  // 90° CW
      px = y;
      py = t.height - 1 - x;
      break;
    case FrameRotation::PortraitInverted:  // 90° CCW
      px = t.width - 1 - y;
      py = x;
      break;
    case FrameRotation::UpsideDown:  // 180°
      px = t.width - 1 - x;
      py = t.height - 1 - y;
      break;
    case FrameRotation::None:
      px = x;
      py = y;
      break;
  }
  return true;
}

inline void setBlack(const FrameTarget& t, int32_t x, int32_t y) {
  int32_t px, py;
  if (!toPanel(t, x, y, px, py)) return;
  const int32_t at = py * t.widthBytes + (px >> 3);
  const uint8_t keep = static_cast<uint8_t>(~(0x80u >> (px & 7)));
  t.framebuffer[at] &= keep;
  if (t.format == FrameFormat::Mono1Gray) t.grayPlane[at] &= keep;  // black wins over gray
}

// Mono1Gray: gray where the page is still white; black ink stays black.
inline void setGray(const FrameTarget& t, int32_t x, int32_t y) {
  int32_t px, py;
  if (!toPanel(t, x, y, px, py)) return;
  const int32_t at = py * t.widthBytes + (px >> 3);
  const uint8_t bit = static_cast<uint8_t>(0x80u >> (px & 7));
  if ((t.framebuffer[at] & bit) == 0) return;
  t.framebuffer[at] &= static_cast<uint8_t>(~bit);
  t.grayPlane[at] |= bit;
}

// Applies one glyph coverage sample (0 = transparent, 255 = full ink).
inline void inkPixel(const FrameTarget& t, int32_t x, int32_t y, uint8_t coverage) {
  if (coverage == 0) return;
  switch (t.format) {
    case FrameFormat::Gray8: {
      int32_t px, py;
      if (!toPanel(t, x, y, px, py)) return;
      // Ink darkens: keep the darker of existing and new (overlaps compose).
      uint8_t* dst = &t.framebuffer[py * t.widthBytes + px];
      const uint8_t lum = static_cast<uint8_t>(255 - coverage);
      if (lum < *dst) *dst = lum;
      break;
    }
    case FrameFormat::Mono1Sharp:
      if (coverage >= kInkThreshold) setBlack(t, x, y);
      break;
    case FrameFormat::Mono1Gray:
      if (coverage >= kGraySolid) {
        setBlack(t, x, y);
      } else if (coverage >= kGrayFloor) {
        setGray(t, x, y);
      }
      break;
    case FrameFormat::Mono1Dithered: {
      if (coverage >= kInkSolid) {
        setBlack(t, x, y);
        break;
      }
      if (coverage < kInkFloor) break;
      const uint32_t boosted =
          (static_cast<uint32_t>(coverage - kInkFloor) * 255u) / (kInkSolid - kInkFloor);
      if (boosted >= kBayer4[y & 3][x & 3]) setBlack(t, x, y);
      break;
    }
  }
}

uint32_t decodeUtf8(const char* text, uint32_t len, uint32_t& i) {
  const uint8_t b0 = static_cast<uint8_t>(text[i]);
  uint32_t cp = b0;
  uint32_t extra = 0;
  if (b0 >= 0xF0) {
    cp = b0 & 0x07;
    extra = 3;
  } else if (b0 >= 0xE0) {
    cp = b0 & 0x0F;
    extra = 2;
  } else if (b0 >= 0xC0) {
    cp = b0 & 0x1F;
    extra = 1;
  }
  ++i;
  while (extra > 0 && i < len && (static_cast<uint8_t>(text[i]) & 0xC0) == 0x80) {
    cp = (cp << 6) | (static_cast<uint8_t>(text[i]) & 0x3F);
    ++i;
    --extra;
  }
  return cp;
}

// Blits decoded rows into the frame. Mono targets get Floyd–Steinberg error
// diffusion (rows arrive strictly top-to-bottom, so the error rows carry
// between callbacks) — tonal grays render as smooth stipple instead of the
// ordered-dither crosshatch.
struct ImageBlit {
  const FrameTarget* target;
  int16_t x;
  int16_t y;
  int16_t* err;      // width+2 entries, index shifted by 1
  int16_t* errNext;  // width+2 entries
  uint16_t errWidth;

  static bool onRow(void* user, uint16_t rowY, const uint8_t* gray, uint16_t width) {
    ImageBlit* self = static_cast<ImageBlit*>(user);
    const FrameTarget& t = *self->target;
    if (t.format == FrameFormat::Gray8) {
      for (uint16_t i = 0; i < width; ++i) {
        int32_t px, py;
        if (toPanel(t, self->x + i, self->y + rowY, px, py)) {
          t.framebuffer[py * t.widthBytes + px] = gray[i];
        }
      }
      return true;
    }
    if (width > self->errWidth) width = self->errWidth;
    for (uint16_t i = 0; i < width; ++i) {
      int32_t v = gray[i] + self->err[i + 1];
      if (v < 0) v = 0;
      if (v > 255) v = 255;
      const bool black = v < 128;
      if (black) setBlack(t, self->x + i, self->y + rowY);
      const int32_t residual = v - (black ? 0 : 255);
      self->err[i + 2] = static_cast<int16_t>(self->err[i + 2] + residual * 7 / 16);
      self->errNext[i] = static_cast<int16_t>(self->errNext[i] + residual * 3 / 16);
      self->errNext[i + 1] = static_cast<int16_t>(self->errNext[i + 1] + residual * 5 / 16);
      self->errNext[i + 2] = static_cast<int16_t>(self->errNext[i + 2] + residual / 16);
    }
    memcpy(self->err, self->errNext, (self->errWidth + 2u) * sizeof(int16_t));
    memset(self->errNext, 0, (self->errWidth + 2u) * sizeof(int16_t));
    return true;
  }
};

}  // namespace

namespace {

// Draws one glyph at (x, baselineY) shifted by its bearings; `clipBelow`
// drops every row under the baseline (a Thai consonant's tail).
void drawGlyph(const FrameTarget& target, const GlyphBitmap& glyph, int32_t x, int32_t baselineY,
               int strikes, bool clipBelow) {
  for (int s = 0; s < strikes; ++s) {
    for (uint16_t gy = 0; gy < glyph.height; ++gy) {
      const int32_t dy = baselineY + glyph.yoff + gy;
      if (clipBelow && dy >= baselineY) break;
      const uint8_t* srcRow = glyph.pixels + static_cast<uint32_t>(gy) * glyph.width;
      for (uint16_t gx = 0; gx < glyph.width; ++gx) {
        inkPixel(target, x + glyph.xoff + gx + s, dy, srcRow[gx]);
      }
    }
  }
}

// Synthetic bold (double-strike, +1 px) when the run wants bold but no bold
// face is registered; advance stays the measured one.
int strikesFor(uint8_t runFlags, uint8_t faceFlags) {
  return (runFlags & StyleBold) != 0 && (faceFlags & StyleBold) == 0 ? 2 : 1;
}

constexpr uint32_t kSaraAm = 0x0E33;
constexpr uint32_t kNikhahit = 0x0E4D;
constexpr uint32_t kSaraAa = 0x0E32;

// A Thai base and the marks after it, drawn as one unit so the marks stack
// (FreeInkThai::placeMarks) instead of colliding: TTF faces here get no GPOS
// mark positioning, so every mark arrives at its font-default height.
struct ThaiCluster {
  uint32_t marks[thai::kMaxClusterMarks];
  int32_t pens[thai::kMaxClusterMarks];
  uint8_t count = 0;
  bool saraAm = false;  // ends in ำ drawn as nikhahit (stacked) + า
};

// Collects the marks after a Thai base at text[i..). Returns the index past
// them (i itself when there are none, or nothing needs stacking).
uint32_t collectThaiCluster(const char* text, uint32_t len, uint32_t i, ThaiCluster& c) {
  c.count = 0;
  c.saraAm = false;
  uint32_t j = i;
  bool above = false;
  while (j < len && c.count < thai::kMaxClusterMarks) {
    uint32_t k = j;
    const uint32_t m = decodeUtf8(text, len, k);
    if (thai::isCombining(m)) {
      c.marks[c.count++] = m;
      const thai::ThaiClass cls = thai::classify(m);
      if (cls != thai::ThaiClass::BelowVowel) above = true;
      j = k;
      continue;
    }
    // Sara am's ring sits where an upper mark goes: split it only when a
    // mark above would collide with it (น้ำ); a lone ำ draws as designed.
    if (m == kSaraAm && above && c.count < thai::kMaxClusterMarks) {
      c.saraAm = true;
      j = k;
    }
    break;
  }
  return c.count > 0 ? j : i;
}

}  // namespace

uint32_t PageRenderer::renderText(const Page& page, FontChain& fonts, const FrameTarget& target,
                                  uint32_t* firstMissingOut) {
  uint32_t missing = 0;
  auto noteMissing = [&](uint32_t cp) {
    if (cp != ' ' && cp != 0xA0 && missing++ == 0 && firstMissingOut != nullptr) *firstMissingOut = cp;
  };
  for (uint16_t r = 0; r < page.runCount; ++r) {
    const PageTextRun& run = page.runs[r];
    int32_t penX = run.x;
    uint32_t i = 0;
    uint32_t prev = 0;
    ThaiCluster cluster;
    while (i < run.len) {
      const uint32_t cp = decodeUtf8(run.text, run.len, i);
      if (prev != 0) penX += fonts.kerning(prev, cp, run.sizePx, run.styleFlags);
      uint8_t faceFlags = 0;
      RenderFont* font = fonts.fontFor(cp, run.styleFlags, &faceFlags);
      const GlyphBitmap* glyph = font != nullptr ? font->rasterize(cp, run.sizePx) : nullptr;
      if (glyph == nullptr) noteMissing(cp);

      const uint32_t clusterEnd =
          thai::isThai(cp) && !thai::isCombining(cp) ? collectThaiCluster(run.text, run.len, i, cluster) : i;
      if (clusterEnd == i || glyph == nullptr) {
        if (glyph != nullptr) drawGlyph(target, *glyph, penX, run.baselineY, strikesFor(run.styleFlags, faceFlags), false);
        penX += fonts.advance(cp, run.sizePx, run.styleFlags);
        prev = cp;
        continue;
      }

      // --- Thai cluster: base + marks --------------------------------------
      const int32_t baseX = penX;
      const thai::GlyphBox baseBox{static_cast<int16_t>(glyph->xoff), static_cast<int16_t>(glyph->yoff),
                                   glyph->width, glyph->height};
      // Pen positions replay layout's measurement (kerning + advance per
      // codepoint, ำ included as itself), so the run keeps its width.
      penX += fonts.advance(cp, run.sizePx, run.styleFlags);
      uint32_t last = cp;
      for (uint8_t m = 0; m < cluster.count; ++m) {
        penX += fonts.kerning(last, cluster.marks[m], run.sizePx, run.styleFlags);
        cluster.pens[m] = penX;
        penX += fonts.advance(cluster.marks[m], run.sizePx, run.styleFlags);
        last = cluster.marks[m];
      }
      int32_t amPen = 0;
      if (cluster.saraAm) {
        penX += fonts.kerning(last, kSaraAm, run.sizePx, run.styleFlags);
        amPen = penX;
        penX += fonts.advance(kSaraAm, run.sizePx, run.styleFlags);
        last = kSaraAm;
      }

      // Marks to place: ำ's ring goes first (on the base, under the tone).
      uint32_t marks[thai::kMaxClusterMarks + 1];
      int32_t pens[thai::kMaxClusterMarks + 1];
      uint8_t n = 0;
      if (cluster.saraAm) {
        marks[n] = kNikhahit;
        pens[n++] = amPen;
      }
      for (uint8_t m = 0; m < cluster.count; ++m) {
        marks[n] = cluster.marks[m];
        pens[n++] = cluster.pens[m];
      }
      thai::GlyphBox boxes[thai::kMaxClusterMarks + 1];
      for (uint8_t m = 0; m < n; ++m) {
        RenderFont* mf = fonts.fontFor(marks[m], run.styleFlags);
        const GlyphBitmap* g = mf != nullptr ? mf->rasterize(marks[m], run.sizePx) : nullptr;
        boxes[m] = g != nullptr ? thai::GlyphBox{static_cast<int16_t>(pens[m] - baseX + g->xoff),
                                                 static_cast<int16_t>(g->yoff), g->width, g->height}
                                : thai::GlyphBox{0, 0, 0, 0};
      }
      thai::MarkOffset offsets[thai::kMaxClusterMarks + 1];
      const thai::ClusterPlacement placement =
          thai::placeMarks(cp, baseBox, marks, boxes, n, run.sizePx, offsets);

      // Draw: base (glyph pointers are re-fetched — a cache flush while
      // rasterizing the marks may have moved them), then each mark.
      glyph = font->rasterize(cp, run.sizePx);
      if (glyph != nullptr) {
        drawGlyph(target, *glyph, baseX, run.baselineY, strikesFor(run.styleFlags, faceFlags),
                  placement.clipBaseTail);
      }
      for (uint8_t m = 0; m < n; ++m) {
        uint8_t mFlags = 0;
        RenderFont* mf = fonts.fontFor(marks[m], run.styleFlags, &mFlags);
        const GlyphBitmap* g = mf != nullptr ? mf->rasterize(marks[m], run.sizePx) : nullptr;
        if (g == nullptr) {
          noteMissing(marks[m]);
          continue;
        }
        drawGlyph(target, *g, pens[m] + offsets[m].dx, run.baselineY + offsets[m].dy,
                  strikesFor(run.styleFlags, mFlags), false);
      }
      if (cluster.saraAm) {
        uint8_t aFlags = 0;
        RenderFont* af = fonts.fontFor(kSaraAa, run.styleFlags, &aFlags);
        const GlyphBitmap* g = af != nullptr ? af->rasterize(kSaraAa, run.sizePx) : nullptr;
        if (g != nullptr) drawGlyph(target, *g, amPen, run.baselineY, strikesFor(run.styleFlags, aFlags), false);
      }
      prev = last;
      i = clusterEnd;
    }
    if (run.styleFlags & StyleUnderline) {
      const int32_t y = run.baselineY + (run.sizePx >= 24 ? 3 : 2);
      const int32_t thickness = run.sizePx >= 28 ? 2 : 1;
      for (int32_t t = 0; t < thickness; ++t) {
        for (int32_t x = run.x; x < penX; ++x) inkPixel(target, x, y + t, 255);
      }
    }
  }
  return missing;
}

BookStatus PageRenderer::renderImages(const Page& page, BookSource& source,
                                      const ZipCatalog& zip, Arena& scratch,
                                      const FrameTarget& target) {
  BookStatus worst = BookStatus::Ok;
  for (uint16_t m = 0; m < page.imageCount; ++m) {
    const PageImage& image = page.images[m];
    const size_t marked = scratch.mark();
    int16_t* err = scratch.allocArray<int16_t>(image.width + 2u);
    int16_t* errNext = scratch.allocArray<int16_t>(image.width + 2u);
    if (err == nullptr || errNext == nullptr) {
      scratch.release(marked);
      return BookStatus::OutOfMemory;
    }
    memset(err, 0, (image.width + 2u) * sizeof(int16_t));
    memset(errNext, 0, (image.width + 2u) * sizeof(int16_t));
    ImageBlit blit{&target, image.x, image.y, err, errNext, image.width};
    const BookStatus status =
        ImageRenderer::render(source, zip, image, scratch, ImageBlit::onRow, &blit);
    scratch.release(marked);
    // Unsupported formats leave their reserved space blank; real I/O errors
    // are reported (with the rest of the page still drawn).
    if (status != BookStatus::Ok && status != BookStatus::Unsupported) worst = status;
  }
  return worst;
}

BookStatus PageRenderer::render(const Page& page, FontChain& fonts, BookSource& source,
                                const ZipCatalog& zip, Arena& scratch,
                                const FrameTarget& target) {
  renderText(page, fonts, target);
  return renderImages(page, source, zip, scratch, target);
}

}  // namespace book
}  // namespace freeink
