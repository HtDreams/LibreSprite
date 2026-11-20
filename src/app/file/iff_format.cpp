// LibreSprite
// Copyright (C) 2026  LibreSprite contributors
//
// This program is distributed under the terms of
// the End-User License Agreement for LibreSprite.
//
// Amiga IFF ILBM (indexed, EHB, HAM6, HAM8, 24/32-bit deep, PBM) and
// IFF ANIM (op 0, 5, 7, 8 load; op 5 save) file formats.

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "app/app.h"
#include "app/console.h"
#include "app/context.h"
#include "app/document.h"
#include "app/file/file.h"
#include "app/file/file_format.h"
#include "app/file/format_options.h"
#include "app/ini_file.h"
#include "base/convert_to.h"
#include "base/file_handle.h"
#include "base/fs.h"
#include "base/path.h"
#include "base/log.h"
#include "base/string.h"
#include "doc/doc.h"
#include "render/quantization.h"
#include "render/render.h"

#include "iff_options.xml.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace app {

using namespace base;

namespace {

enum IffMode { kAuto = 0, kIndexed, kEHB, kHAM6, kHAM8, kDeep24 };

enum { mskNone = 0, mskHasMask = 1, mskHasTransparentColor = 2 };
enum { camgEHB = 0x80, camgHAM = 0x800 };

class IffFormatOptions : public FormatOptions {
public:
  int mode = kAuto;
  bool compress = true;
  bool dither = false;
};

// ---- Big endian helpers -------------------------------------------------

inline uint32_t rd32(const uint8_t* p) { return (uint32_t(p[0])<<24) | (uint32_t(p[1])<<16) | (uint32_t(p[2])<<8) | p[3]; }
inline uint16_t rd16(const uint8_t* p) { return uint16_t((p[0]<<8) | p[1]); }
inline uint32_t fourcc(const char* s) { return rd32(reinterpret_cast<const uint8_t*>(s)); }

struct Chunk {
  uint32_t id;
  const uint8_t* data;
  uint32_t size;
};

// Returns the chunks inside [p, end). Stops at the first bad chunk.
std::vector<Chunk> parse_chunks(const uint8_t* p, const uint8_t* end)
{
  std::vector<Chunk> res;
  while (end - p >= 8) {
    Chunk c;
    c.id = rd32(p);
    c.size = rd32(p+4);
    c.data = p+8;
    if (c.size > uint32_t(end - c.data))
      c.size = uint32_t(end - c.data);   // Truncated file: keep what is there
    res.push_back(c);
    p = c.data + c.size + (c.size & 1);
    if (p > end)
      break;
  }
  return res;
}

// ---- Picture state ------------------------------------------------------

struct Bmhd {
  int w = 0, h = 0, planes = 0, masking = 0, compression = 0;
  int transparent = 0, pageW = 0, pageH = 0;
};

struct Picture {
  Bmhd bmhd;
  bool pbm = false;
  uint32_t camg = 0;
  bool hasCamg = false;
  std::vector<uint8_t> cmap;    // RGB triplets
  int rowbytes = 0;             // Bytes for one row of one plane
  std::vector<uint8_t> planes;  // Row by row, plane by plane (interleaved)
  std::vector<uint8_t> mask;    // One byte for each pixel (1 = opaque)
  bool hasMask = false;

  bool isHam() const { return !pbm && (camg & camgHAM) && (bmhd.planes == 6 || bmhd.planes == 8); }
  bool isEhb() const { return !pbm && !isHam() && (camg & camgEHB) && bmhd.planes == 6; }
  bool isDeep() const { return !pbm && (bmhd.planes == 24 || bmhd.planes == 32); }
  int rowStride() const { return pbm ? rowbytes : rowbytes * bmhd.planes; }
};

bool parse_bmhd(const Chunk& c, Bmhd& b)
{
  if (c.size < 20)
    return false;
  const uint8_t* d = c.data;
  b.w = rd16(d);
  b.h = rd16(d+2);
  b.planes = d[8];
  b.masking = d[9];
  b.compression = d[10];
  b.transparent = rd16(d+12);
  b.pageW = rd16(d+16);
  b.pageH = rd16(d+18);
  return true;
}

// Expands one ByteRun1 stream. Returns false if the source ends too early.
bool unpack_byterun1(const uint8_t*& src, const uint8_t* end, uint8_t* dst, int n)
{
  int i = 0;
  while (i < n) {
    if (src >= end)
      return false;
    int8_t c = int8_t(*src++);
    if (c >= 0) {
      int cnt = c + 1;
      if (end - src < cnt)
        return false;
      for (int k=0; k<cnt; ++k, ++src)
        if (i < n) dst[i++] = *src;
    }
    else if (c != -128) {
      int cnt = 1 - c;
      if (src >= end)
        return false;
      uint8_t v = *src++;
      for (int k=0; k<cnt && i<n; ++k)
        dst[i++] = v;
    }
  }
  return true;
}

bool decode_body(const Chunk& body, Picture& pic)
{
  const Bmhd& b = pic.bmhd;
  const int stride = pic.rowStride();
  const bool maskPlane = (!pic.pbm && b.masking == mskHasMask);
  std::vector<uint8_t> maskRow(maskPlane ? pic.rowbytes: 0);

  pic.planes.assign(size_t(stride) * b.h, 0);
  if (maskPlane) {
    pic.mask.assign(size_t(b.w) * b.h, 1);
    pic.hasMask = true;
  }

  const uint8_t* src = body.data;
  const uint8_t* end = body.data + body.size;
  for (int y=0; y<b.h; ++y) {
    uint8_t* row = &pic.planes[size_t(y) * stride];
    int n = stride;
    for (int part=0; part<(maskPlane ? 2: 1); ++part) {
      uint8_t* dst = (part == 0 ? row: maskRow.data());
      if (part == 1)
        n = pic.rowbytes;
      if (b.compression == 1) {
        if (!unpack_byterun1(src, end, dst, n))
          return y > 0;         // Keep the rows decoded so far
      }
      else {
        int cnt = std::min<int>(n, int(end - src));
        std::memcpy(dst, src, cnt);
        src += cnt;
        if (cnt < n)
          return y > 0;
      }
    }
    if (maskPlane) {
      for (int x=0; x<b.w; ++x)
        pic.mask[size_t(y)*b.w + x] = (maskRow[x>>3] >> (7 - (x&7))) & 1;
    }
  }
  return true;
}

// Gets the pixel value (all planes) of the given row.
void planar_row_to_chunky(const Picture& pic, int y, uint32_t* out)
{
  const int w = pic.bmhd.w;
  const uint8_t* row = &pic.planes[size_t(y) * pic.rowStride()];
  if (pic.pbm) {
    for (int x=0; x<w; ++x)
      out[x] = row[x];
    return;
  }
  std::fill(out, out+w, 0);
  for (int p=0; p<pic.bmhd.planes; ++p) {
    const uint8_t* pl = row + p * pic.rowbytes;
    const uint32_t bit = 1u << p;
    for (int x=0; x<w; ++x)
      if (pl[x>>3] & (0x80 >> (x&7)))
        out[x] |= bit;
  }
}

// Builds the palette for indexed and EHB pictures.
std::shared_ptr<Palette> make_palette(const Picture& pic, int ncolors)
{
  auto pal = Palette::create(ncolors);
  const int n = int(pic.cmap.size() / 3);

  // Old 4-bit palettes store the colour in the high nibble only.
  bool fourBit = (n > 0 && pic.bmhd.planes <= 6);
  for (int i=0; i<n*3 && fourBit; ++i)
    if (pic.cmap[i] & 0x0f) fourBit = false;

  for (int i=0; i<ncolors; ++i) {
    int r = 0, g = 0, b = 0;
    if (i < n) {
      r = pic.cmap[i*3]; g = pic.cmap[i*3+1]; b = pic.cmap[i*3+2];
      if (fourBit) { r |= r>>4; g |= g>>4; b |= b>>4; }
    }
    pal->setEntry(i, rgba(r, g, b, 255));
  }
  if (pic.isEhb()) {
    for (int i=32; i<64 && i<ncolors; ++i) {
      color_t c = pal->getEntry(i-32);
      pal->setEntry(i, rgba(rgba_getr(c)>>1, rgba_getg(c)>>1, rgba_getb(c)>>1, 255));
    }
  }
  return pal;
}

// Converts the planar data of a picture to a new image.
ImageRef picture_to_image(const Picture& pic, const Palette* pal, bool useTransparent, int transparentIndex)
{
  const int w = pic.bmhd.w, h = pic.bmhd.h;
  const bool rgb = pic.isHam() || pic.isDeep();
  ImageRef img(Image::create(rgb ? IMAGE_RGB: IMAGE_INDEXED, w, h));
  std::vector<uint32_t> line(w);

  for (int y=0; y<h; ++y) {
    planar_row_to_chunky(pic, y, line.data());
    const uint8_t* m = (pic.hasMask ? &pic.mask[size_t(y)*w]: nullptr);

    if (!rgb) {
      uint8_t* dst = img->getPixelAddress(0, y);
      for (int x=0; x<w; ++x) {
        int v = int(line[x]);
        if (m && !m[x]) v = transparentIndex;
        dst[x] = uint8_t(v);
      }
      continue;
    }

    uint32_t* dst = reinterpret_cast<uint32_t*>(img->getPixelAddress(0, y));
    if (pic.isDeep()) {
      const bool alpha = (pic.bmhd.planes == 32);
      for (int x=0; x<w; ++x) {
        uint32_t v = line[x];
        int a = alpha ? int(v >> 24): 255;
        if (m && !m[x]) a = 0;
        dst[x] = rgba(v & 0xff, (v>>8) & 0xff, (v>>16) & 0xff, a);
      }
      continue;
    }

    // HAM6 / HAM8
    const bool ham8 = (pic.bmhd.planes == 8);
    const int shift = ham8 ? 6: 4;
    const int vmask = (1 << shift) - 1;
    color_t c = pal->getEntry(0);
    int r = rgba_getr(c), g = rgba_getg(c), b = rgba_getb(c);
    for (int x=0; x<w; ++x) {
      int v = int(line[x]);
      int ctl = v >> shift;
      int val = v & vmask;
      int ex = ham8 ? ((val << 2) | (val >> 4)): (val * 17);
      switch (ctl) {
        case 0: c = pal->getEntry(val); r = rgba_getr(c); g = rgba_getg(c); b = rgba_getb(c); break;
        case 1: b = ex; break;
        case 2: r = ex; break;
        case 3: g = ex; break;
      }
      dst[x] = rgba(r, g, b, (m && !m[x]) ? 0: 255);
    }
  }
  return img;
}

// ---- ANIM deltas --------------------------------------------------------

struct Anhd {
  int operation = 0;
  uint32_t reltime = 0;
  int interleave = 0;
  uint32_t bits = 0;
};

// Op 5: byte vertical delta.
bool apply_op5(Picture& pic, const Chunk& dlta, uint32_t bits)
{
  if (dlta.size < 64)
    return false;
  const bool xorMode = (bits & 2) != 0;
  const int stride = pic.rowStride();
  const int h = pic.bmhd.h;
  const uint8_t* end = dlta.data + dlta.size;

  for (int p=0; p<pic.bmhd.planes && p<16; ++p) {
    uint32_t off = rd32(dlta.data + p*4);
    if (!off)
      continue;
    if (off >= dlta.size)
      return false;
    const uint8_t* d = dlta.data + off;
    uint8_t* plane = pic.planes.data() + p*pic.rowbytes;

    for (int col=0; col<pic.rowbytes; ++col) {
      if (d >= end) return false;
      int ops = *d++;
      int y = 0;
      auto put = [&](uint8_t v) {
        if (y < h) {
          uint8_t& t = plane[size_t(y)*stride + col];
          t = xorMode ? uint8_t(t ^ v): v;
        }
        ++y;
      };
      for (int i=0; i<ops; ++i) {
        if (d >= end) return false;
        int op = *d++;
        if (op == 0) {
          if (end - d < 2) return false;
          int cnt = *d++;
          uint8_t v = *d++;
          while (cnt--) put(v);
        }
        else if (op & 0x80) {
          int cnt = op & 0x7f;
          if (end - d < cnt) return false;
          while (cnt--) put(*d++);
        }
        else
          y += op;
      }
    }
  }
  return true;
}

// Writes one data unit (2 or 4 bytes) in a plane column.
inline void put_unit(Picture& pic, uint8_t* plane, int col, int y, const uint8_t* v, int size)
{
  if (y >= pic.bmhd.h)
    return;
  uint8_t* t = plane + size_t(y)*pic.rowStride() + col*size;
  int n = std::min(size, pic.rowbytes - col*size);
  for (int k=0; k<n; ++k)
    t[k] = v[k];
}

// Op 7: short/long vertical delta, op codes and data in two lists.
bool apply_op7(Picture& pic, const Chunk& dlta, uint32_t bits)
{
  if (dlta.size < 64)
    return false;
  const int size = (bits & 1) ? 4: 2;
  const int cols = (pic.rowbytes + size - 1) / size;
  const uint8_t* end = dlta.data + dlta.size;

  for (int p=0; p<pic.bmhd.planes && p<8; ++p) {
    uint32_t opOff = rd32(dlta.data + p*4);
    uint32_t dataOff = rd32(dlta.data + 32 + p*4);
    if (!opOff)
      continue;
    if (opOff >= dlta.size || dataOff >= dlta.size)
      return false;
    const uint8_t* o = dlta.data + opOff;
    const uint8_t* d = dlta.data + dataOff;
    uint8_t* plane = pic.planes.data() + p*pic.rowbytes;

    for (int col=0; col<cols; ++col) {
      if (o >= end) return false;
      int ops = *o++;
      int y = 0;
      for (int i=0; i<ops; ++i) {
        if (o >= end) return false;
        int op = *o++;
        if (op == 0) {
          if (o >= end || end - d < size) return false;
          int cnt = *o++;
          const uint8_t* v = d; d += size;
          while (cnt--) put_unit(pic, plane, col, y++, v, size);
        }
        else if (op & 0x80) {
          int cnt = op & 0x7f;
          if (end - d < cnt*size) return false;
          while (cnt--) { put_unit(pic, plane, col, y++, d, size); d += size; }
        }
        else
          y += op;
      }
    }
  }
  return true;
}

// Op 8: short/long vertical delta, op codes and data mixed.
bool apply_op8(Picture& pic, const Chunk& dlta, uint32_t bits)
{
  if (dlta.size < 64)
    return false;
  const int size = (bits & 1) ? 4: 2;
  const int cols = (pic.rowbytes + size - 1) / size;
  const uint32_t uniqBit = (size == 4 ? 0x80000000u: 0x8000u);
  const uint8_t* end = dlta.data + dlta.size;
  auto get = [&](const uint8_t*& d) -> uint32_t {
    uint32_t v = (size == 4 ? rd32(d): rd16(d));
    d += size;
    return v;
  };

  for (int p=0; p<pic.bmhd.planes && p<16; ++p) {
    uint32_t off = rd32(dlta.data + p*4);
    if (!off)
      continue;
    if (off >= dlta.size)
      return false;
    const uint8_t* d = dlta.data + off;
    uint8_t* plane = pic.planes.data() + p*pic.rowbytes;

    for (int col=0; col<cols; ++col) {
      if (end - d < size) return false;
      uint32_t ops = get(d);
      int y = 0;
      for (uint32_t i=0; i<ops; ++i) {
        if (end - d < size) return false;
        uint32_t op = get(d);
        if (op == 0) {
          if (end - d < 2*size) return false;
          uint32_t cnt = get(d);
          const uint8_t* v = d; d += size;
          while (cnt-- && y < pic.bmhd.h) put_unit(pic, plane, col, y++, v, size);
        }
        else if (op & uniqBit) {
          uint32_t cnt = op & ~uniqBit;
          if (uint32_t(end - d) < cnt*size) return false;
          while (cnt--) { put_unit(pic, plane, col, y++, d, size); d += size; }
        }
        else
          y += int(op);
      }
    }
  }
  return true;
}

// ---- Loading ------------------------------------------------------------

// Reads the chunks of one FORM ILBM/PBM into the picture.
bool read_ilbm_chunks(FileOp* fop, const std::vector<Chunk>& chunks, Picture& pic,
                      bool first, Anhd* anhd, const Chunk** dlta, const Chunk** body)
{
  for (const Chunk& c : chunks) {
    if (c.id == fourcc("BMHD")) {
      Bmhd b;
      if (!parse_bmhd(c, b)) {
        fop->setError("Invalid IFF file: bad BMHD chunk\n");
        return false;
      }
      if (first)
        pic.bmhd = b;
    }
    else if (c.id == fourcc("CMAP")) {
      pic.cmap.assign(c.data, c.data + (c.size / 3) * 3);
    }
    else if (c.id == fourcc("CAMG") && c.size >= 4) {
      if (first) {
        pic.camg = rd32(c.data);
        pic.hasCamg = true;
      }
    }
    else if (c.id == fourcc("ANHD") && c.size >= 24 && anhd) {
      anhd->operation = c.data[0];
      anhd->reltime = rd32(c.data + 14);
      anhd->interleave = c.data[18];
      anhd->bits = rd32(c.data + 20);
    }
    else if (c.id == fourcc("DLTA") && dlta)
      *dlta = &c;
    else if (c.id == fourcc("BODY") && body)
      *body = &c;
  }
  return true;
}

bool check_picture(FileOp* fop, Picture& pic)
{
  Bmhd& b = pic.bmhd;
  if (b.w <= 0 || b.h <= 0 || b.w > kMaxFileImageDimension || b.h > kMaxFileImageDimension) {
    fop->setError("Invalid IFF file: bad width/height\n");
    return false;
  }
  bool ok = pic.pbm ? (b.planes == 8) : ((b.planes >= 1 && b.planes <= 8) || b.planes == 24 || b.planes == 32);
  if (!ok) {
    fop->setError("IFF file with %d bit planes is not supported\n", b.planes);
    return false;
  }
  if (b.compression > 1) {
    fop->setError("IFF compression %d is not supported\n", b.compression);
    return false;
  }
  // Old HAM files can have no CAMG chunk.
  if (!pic.hasCamg && b.planes == 6) {
    int n = int(pic.cmap.size() / 3);
    if (n > 0 && n <= 16) pic.camg = camgHAM;
    else if (n == 32) pic.camg = camgEHB;
  }
  pic.rowbytes = pic.pbm ? ((b.w + 1) & ~1): (((b.w + 15) >> 4) << 1);
  return true;
}

bool load_iff(FileOp* fop)
{
  std::vector<uint8_t> file;
  {
    FileHandle handle(open_file_with_exception(fop->filename(), "rb"));
    FILE* f = handle.get();
    uint8_t buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
      file.insert(file.end(), buf, buf+n);
  }
  if (file.size() < 12 || rd32(&file[0]) != fourcc("FORM")) {
    fop->setError("Not an IFF file\n");
    return false;
  }

  const uint8_t* begin = file.data();
  const uint8_t* end = begin + std::min<size_t>(file.size(), size_t(rd32(&file[4])) + 8);
  const uint32_t type = rd32(begin + 8);
  const bool isAnim = (type == fourcc("ANIM"));

  // Collect the FORMs of each frame.
  std::vector<std::pair<uint32_t, std::vector<Chunk>>> forms;
  if (isAnim) {
    for (const Chunk& c : parse_chunks(begin+12, end)) {
      if (c.id == fourcc("FORM") && c.size >= 4) {
        uint32_t t = rd32(c.data);
        if (t == fourcc("ILBM"))
          forms.push_back({t, parse_chunks(c.data+4, c.data+c.size)});
      }
    }
  }
  else if (type == fourcc("ILBM") || type == fourcc("PBM ")) {
    forms.push_back({type, parse_chunks(begin+12, end)});
  }
  else {
    fop->setError("IFF file type is not ILBM, PBM or ANIM\n");
    return false;
  }
  if (forms.empty()) {
    fop->setError("IFF ANIM file without frames\n");
    return false;
  }

  // First frame: a full picture.
  Picture pic;
  pic.pbm = (forms[0].first == fourcc("PBM "));
  const Chunk* body = nullptr;
  Anhd firstAnhd;
  if (!read_ilbm_chunks(fop, forms[0].second, pic, true, &firstAnhd, nullptr, &body))
    return false;
  if (pic.bmhd.w == 0) {
    fop->setError("IFF file without BMHD chunk\n");
    return false;
  }
  if (!check_picture(fop, pic))
    return false;
  if (!body || !decode_body(*body, pic)) {
    fop->setError("IFF file without valid BODY chunk\n");
    return false;
  }

  const Bmhd& b = pic.bmhd;
  const bool rgb = pic.isHam() || pic.isDeep();
  const int ncolors = rgb ? std::max(1, std::min(256, int(pic.cmap.size()/3))): (pic.isEhb() ? 64: (1 << b.planes));

  // Transparency: mask plane, or transparent colour on brushes.
  bool transparent = pic.hasMask;
  if (!rgb && b.masking == mskHasTransparentColor &&
      ((b.pageW && b.w < b.pageW) || (b.pageH && b.h < b.pageH)))
    transparent = true;
  int transparentIndex = std::min(b.transparent, ncolors-1);

  auto pal = make_palette(pic, rgb ? std::max(ncolors, pic.isHam() ? (b.planes == 8 ? 64: 16): 1): ncolors);
  pal->setFrame(0);

  Sprite* sprite = new Sprite(rgb ? IMAGE_RGB: IMAGE_INDEXED, b.w, b.h, pal->size());
  sprite->setPalette(*pal, true);
  if (!rgb && transparent)
    sprite->setTransparentColor(transparentIndex);
  LayerImage* layer = new LayerImage(sprite);
  sprite->folder()->addLayer(layer);
  if (!transparent)
    layer->configureAsBackground();

  std::vector<ImageRef> images;
  std::vector<int> durations;
  std::vector<std::shared_ptr<Palette>> palettes;
  images.push_back(picture_to_image(pic, pal.get(), transparent, transparentIndex));
  palettes.push_back(pal);
  durations.push_back(100);

  // Next frames: deltas over the buffer of one or two frames before.
  if (forms.size() > 1 && !pic.pbm && !fop->isOneFrame()) {
    std::vector<uint8_t> prev2 = pic.planes;   // Frame n-2
    std::vector<uint8_t> cur = pic.planes;     // Frame n-1
    const std::vector<uint8_t> frame0 = pic.planes;
    std::vector<uint8_t> frame1;

    for (size_t i=1; i<forms.size(); ++i) {
      Anhd anhd;
      const Chunk* dlta = nullptr;
      const Chunk* fbody = nullptr;
      std::vector<uint8_t> oldCmap = pic.cmap;
      if (!read_ilbm_chunks(fop, forms[i].second, pic, false, &anhd, &dlta, &fbody))
        break;

      pic.planes = (anhd.interleave == 1 ? cur: prev2);
      // Keep the frames read so far if a delta is bad or not supported.
      bool ok = false;
      switch (anhd.operation) {
        case 0: ok = (fbody && decode_body(*fbody, pic)); break;
        case 5: ok = (dlta && apply_op5(pic, *dlta, anhd.bits)); break;
        case 7: ok = (dlta && apply_op7(pic, *dlta, anhd.bits)); break;
        case 8: ok = (dlta && apply_op8(pic, *dlta, anhd.bits)); break;
      }
      if (!ok) {
        LOG("IFF ANIM: cannot read frame %d (operation %d)\n", int(i), anhd.operation);
        break;
      }

      if (pic.cmap != oldCmap) {
        pal = make_palette(pic, pal->size());
        pal->setFrame(frame_t(images.size()));
      }

      // The reltime of a frame is the time since the frame before.
      int ms = int(std::max<uint32_t>(1, anhd.reltime) * 1000 / 60);
      durations.back() = ms;
      durations.push_back(ms);
      images.push_back(picture_to_image(pic, pal.get(), transparent, transparentIndex));
      palettes.push_back(pal);

      if (i == 1)
        frame1 = pic.planes;
      prev2 = std::move(cur);
      cur = pic.planes;

      fop->setProgress(double(i+1) / double(forms.size()));
      if (fop->isStop())
        break;
    }

    // Remove the two loop frames that repeat frames 0 and 1.
    if (images.size() >= 4 && cur == frame1 && prev2 == frame0) {
      images.resize(images.size()-2);
      durations.resize(durations.size()-2);
      palettes.resize(palettes.size()-2);
    }
  }

  // Add the cels, join equal frames.
  std::shared_ptr<Cel> prevCel;
  frame_t out = 0;
  const Palette* lastPal = nullptr;
  for (size_t i=0; i<images.size(); ++i) {
    bool palChange = (palettes[i].get() != lastPal);
    if (prevCel && !palChange && count_diff_between_images(prevCel->image(), images[i].get()) == 0) {
      sprite->setFrameDuration(out-1, sprite->frameDuration(out-1) + durations[i]);
      continue;
    }
    if (palChange) {
      palettes[i]->setFrame(out);
      sprite->setPalette(*palettes[i], true);
      lastPal = palettes[i].get();
    }
    sprite->setTotalFrames(out+1);
    sprite->setFrameDuration(out, durations[i]);
    auto cel = std::make_shared<Cel>(out, images[i]);
    layer->addCel(cel);
    prevCel = cel;
    ++out;
  }

  fop->createDocument(sprite);
  return true;
}

// ---- Saving -------------------------------------------------------------

class Writer {
public:
  std::vector<uint8_t> buf;
  void u8(int v) { buf.push_back(uint8_t(v)); }
  void u16(int v) { u8(v >> 8); u8(v); }
  void u32(uint32_t v) { u16(int(v >> 16)); u16(int(v & 0xffff)); }
  void id(const char* s) { buf.insert(buf.end(), s, s+4); }
  void bytes(const uint8_t* p, size_t n) { buf.insert(buf.end(), p, p+n); }
  size_t begin(const char* s) { id(s); size_t pos = buf.size(); u32(0); return pos; }
  void end(size_t pos) {
    uint32_t size = uint32_t(buf.size() - pos - 4);
    buf[pos] = uint8_t(size >> 24); buf[pos+1] = uint8_t(size >> 16);
    buf[pos+2] = uint8_t(size >> 8); buf[pos+3] = uint8_t(size);
    if (size & 1) u8(0);
  }
};

void pack_byterun1(const uint8_t* src, int n, std::vector<uint8_t>& out)
{
  int i = 0;
  while (i < n) {
    int run = 1;
    while (i+run < n && run < 128 && src[i+run] == src[i]) ++run;
    if (run >= 3) {
      out.push_back(uint8_t(1 - run));
      out.push_back(src[i]);
      i += run;
      continue;
    }
    int start = i, len = 0;
    while (i < n && len < 128) {
      if (i+2 < n && src[i] == src[i+1] && src[i] == src[i+2])
        break;
      ++i; ++len;
    }
    out.push_back(uint8_t(len - 1));
    out.insert(out.end(), src+start, src+start+len);
  }
}

// One encoded frame: pixel values and an optional mask.
struct Encoded {
  std::vector<uint32_t> pixels;
  std::vector<uint8_t> mask;    // Empty if opaque
};

struct SaveSetup {
  int mode = kIndexed;
  int planes = 8;
  uint32_t camg = 0;
  std::shared_ptr<Palette> pal;      // CMAP (base palette for EHB/HAM)
  std::vector<color_t> ehb;          // 64 EHB colours
  bool masked = false;
  int transparentIndex = 0;
  bool dither = false;
};

inline int dist2(int r1, int g1, int b1, int r2, int g2, int b2)
{
  int dr = r1-r2, dg = g1-g2, db = b1-b2;
  return dr*dr*3 + dg*dg*4 + db*db*2;
}

int bits_for(int ncolors)
{
  int planes = 1;
  while ((1 << planes) < ncolors && planes < 8) ++planes;
  return planes;
}

// Finds the nearest colour of a palette. Exact colours are found in a
// map; other colours use a lazy table with 6 bits for each channel.
class NearestColor {
public:
  void reset(const std::vector<color_t>& colors, bool exactOnly) {
    m_r.clear(); m_g.clear(); m_b.clear();
    m_exact.clear();
    for (int i=0; i<int(colors.size()); ++i) {
      color_t c = colors[i];
      m_r.push_back(rgba_getr(c)); m_g.push_back(rgba_getg(c)); m_b.push_back(rgba_getb(c));
      m_exact.insert({c & 0xffffff, uint8_t(i)});
    }
    m_exactOnly = exactOnly;
    m_cache.clear();
    m_table.assign(exactOnly ? 0: 64*64*64, -1);
  }

  int size() const { return int(m_r.size()); }
  int r(int i) const { return m_r[i]; }
  int g(int i) const { return m_g[i]; }
  int b(int i) const { return m_b[i]; }

  int find(int r, int g, int b) {
    const uint32_t key = uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16);
    auto it = m_exact.find(key);
    if (it != m_exact.end())
      return it->second;
    if (m_exactOnly) {
      // Indexed output: keep the result exact for each colour.
      auto ct = m_cache.find(key);
      if (ct != m_cache.end())
        return ct->second;
      int best = search(r, g, b);
      m_cache.insert({key, uint8_t(best)});
      return best;
    }
    int16_t& t = m_table[((r >> 2) << 12) | ((g >> 2) << 6) | (b >> 2)];
    if (t < 0)
      t = int16_t(search((r & 0xfc) | 2, (g & 0xfc) | 2, (b & 0xfc) | 2));
    return t;
  }

private:
  int search(int r, int g, int b) const {
    int best = 0, bestd = 0x7fffffff;
    for (int k=0; k<int(m_r.size()); ++k) {
      int d = dist2(r, g, b, m_r[k], m_g[k], m_b[k]);
      if (d < bestd) { bestd = d; best = k; }
    }
    return best;
  }

  std::vector<int> m_r, m_g, m_b;
  std::unordered_map<uint32_t, uint8_t> m_exact;
  std::unordered_map<uint32_t, uint8_t> m_cache;
  std::vector<int16_t> m_table;
  bool m_exactOnly = false;
};

inline int clamp255(int v) { return v < 0 ? 0: (v > 255 ? 255: v); }

// Encodes one rendered frame to pixel values for the selected mode.
void encode_frame(const SaveSetup& s, NearestColor& nearest, const Image* img, Encoded& enc)
{
  const int w = img->width(), h = img->height();
  enc.pixels.assign(size_t(w)*h, 0);
  enc.mask.clear();
  if (s.masked)
    enc.mask.assign(size_t(w)*h, 1);

  if (img->pixelFormat() == IMAGE_INDEXED) {
    for (int y=0; y<h; ++y) {
      const uint8_t* src = img->getPixelAddress(0, y);
      for (int x=0; x<w; ++x) {
        enc.pixels[size_t(y)*w+x] = src[x];
        if (s.masked && src[x] == s.transparentIndex)
          enc.mask[size_t(y)*w+x] = 0;
      }
    }
    return;
  }

  const bool ham = (s.mode == kHAM6 || s.mode == kHAM8);
  const bool ham8 = (s.mode == kHAM8);
  const int shift = ham8 ? 6: 4;
  const bool dither = (s.dither && s.mode != kDeep24);

  // Floyd-Steinberg error rows (r, g, b), one pixel of border on each side.
  std::vector<int> errCur, errNext;
  if (dither) {
    errCur.assign(size_t(w+2)*3, 0);
    errNext.assign(size_t(w+2)*3, 0);
  }

  for (int y=0; y<h; ++y) {
    const uint32_t* src = reinterpret_cast<const uint32_t*>(img->getPixelAddress(0, y));
    int pr = 0, pg = 0, pb = 0;
    if (ham) {
      pr = nearest.r(0); pg = nearest.g(0); pb = nearest.b(0);
    }
    if (dither)
      std::fill(errNext.begin(), errNext.end(), 0);

    for (int x=0; x<w; ++x) {
      color_t c = src[x];
      const size_t i = size_t(y)*w + x;
      const bool transparent = (rgba_geta(c) == 0);
      if (s.masked && rgba_geta(c) < 128)
        enc.mask[i] = 0;
      int r = rgba_getr(c), g = rgba_getg(c), b = rgba_getb(c);
      if (transparent) r = g = b = 0;

      if (s.mode == kDeep24) {
        enc.pixels[i] = uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16);
        continue;
      }

      int* e = nullptr;
      if (dither && !transparent) {
        e = &errCur[size_t(x+1)*3];
        r = clamp255(r + e[0] / 16);
        g = clamp255(g + e[1] / 16);
        b = clamp255(b + e[2] / 16);
      }

      int best = nearest.find(r, g, b);
      int br = nearest.r(best), bg = nearest.g(best), bb = nearest.b(best);

      if (ham) {
        auto q = [&](int v) { return ham8 ? (v >> 2): ((v * 15 + 127) / 255); };
        auto ex = [&](int v) { return ham8 ? ((v << 2) | (v >> 4)): v * 17; };
        int bestd = dist2(r, g, b, br, bg, bb);
        int vr = q(r), vg = q(g), vb = q(b), d;
        if ((d = dist2(r, g, b, pr, pg, ex(vb))) < bestd) { bestd = d; best = (1 << shift) | vb; br = pr; bg = pg; bb = ex(vb); }
        if ((d = dist2(r, g, b, ex(vr), pg, pb)) < bestd) { bestd = d; best = (2 << shift) | vr; br = ex(vr); bg = pg; bb = pb; }
        if ((d = dist2(r, g, b, pr, ex(vg), pb)) < bestd) { bestd = d; best = (3 << shift) | vg; br = pr; bg = ex(vg); bb = pb; }
        pr = br; pg = bg; pb = bb;
      }
      enc.pixels[i] = uint32_t(best);

      if (e) {
        const int er = r - br, eg = g - bg, eb = b - bb;
        int* n = &errNext[size_t(x+1)*3];
        e[3] += er*7; e[4] += eg*7; e[5] += eb*7;
        n[-3] += er*3; n[-2] += eg*3; n[-1] += eb*3;
        n[0] += er*5; n[1] += eg*5; n[2] += eb*5;
        n[3] += er; n[4] += eg; n[5] += eb;
      }
    }
    if (dither)
      std::swap(errCur, errNext);
  }
}

// Converts pixel values to interleaved planar rows.
void chunky_to_planar(const Encoded& enc, int w, int h, int planes, int rowbytes, bool withMask, std::vector<uint8_t>& out)
{
  const int nplanes = planes + (withMask ? 1: 0);
  out.assign(size_t(rowbytes) * nplanes * h, 0);
  for (int y=0; y<h; ++y) {
    uint8_t* row = &out[size_t(y) * rowbytes * nplanes];
    const uint32_t* px = &enc.pixels[size_t(y)*w];
    for (int x=0; x<w; ++x) {
      const uint8_t bit = uint8_t(0x80 >> (x&7));
      uint32_t v = px[x];
      for (int p=0; p<planes; ++p)
        if (v & (1u << p))
          row[p*rowbytes + (x>>3)] |= bit;
      if (withMask && enc.mask[size_t(y)*w+x])
        row[planes*rowbytes + (x>>3)] |= bit;
    }
  }
}

void write_bmhd(Writer& wr, int w, int h, const SaveSetup& s, bool compress)
{
  size_t pos = wr.begin("BMHD");
  wr.u16(w); wr.u16(h);
  wr.u16(0); wr.u16(0);
  wr.u8(s.planes);
  wr.u8(s.masked ? mskHasMask: mskNone);
  wr.u8(compress ? 1: 0);
  wr.u8(0);
  wr.u16(s.transparentIndex);
  wr.u8(1); wr.u8(1);
  wr.u16(w); wr.u16(h);
  wr.end(pos);
}

void write_cmap(Writer& wr, const SaveSetup& s, const Palette* pal)
{
  if (s.mode == kDeep24)
    return;
  int n = (s.mode == kEHB ? 32: (s.mode == kHAM6 ? 16: (s.mode == kHAM8 ? 64: (1 << s.planes))));
  size_t pos = wr.begin("CMAP");
  for (int i=0; i<n; ++i) {
    color_t c = (i < pal->size() ? pal->getEntry(i): rgba(0, 0, 0, 255));
    int r = rgba_getr(c), g = rgba_getg(c), b = rgba_getb(c);
    if (s.mode == kHAM6) { r = (r >> 4) * 17; g = (g >> 4) * 17; b = (b >> 4) * 17; }
    wr.u8(r); wr.u8(g); wr.u8(b);
  }
  wr.end(pos);
}

void write_body(Writer& wr, const std::vector<uint8_t>& planar, int rowbytes, int nplanes, int h, bool compress)
{
  size_t pos = wr.begin("BODY");
  if (!compress)
    wr.bytes(planar.data(), planar.size());
  else {
    std::vector<uint8_t> out;
    for (int y=0; y<h; ++y)
      for (int p=0; p<nplanes; ++p)
        pack_byterun1(&planar[(size_t(y)*nplanes + p) * rowbytes], rowbytes, out);
    wr.bytes(out.data(), out.size());
  }
  wr.end(pos);
}

// Encodes one plane column as op 5 operations.
void encode_op5_column(const uint8_t* cur, const uint8_t* ref, int stride, int h, std::vector<uint8_t>& out)
{
  std::vector<uint8_t> ops;
  int nops = 0;
  int y = 0;
  auto same = [&](int yy) { return cur[size_t(yy)*stride] == ref[size_t(yy)*stride]; };
  auto val = [&](int yy) { return cur[size_t(yy)*stride]; };

  while (y < h) {
    if (same(y)) {
      int n = 0;
      while (y+n < h && n < 127 && same(y+n)) ++n;
      if (y+n >= h) break;     // No trailing skip
      ops.push_back(uint8_t(n)); ++nops;
      y += n;
      continue;
    }
    int run = 1;
    while (y+run < h && run < 255 && val(y+run) == val(y)) ++run;
    if (run >= 3) {
      ops.push_back(0); ops.push_back(uint8_t(run)); ops.push_back(val(y)); ++nops;
      y += run;
      continue;
    }
    int n = 0;
    while (y+n < h && n < 127) {
      if (y+n+1 < h && same(y+n) && same(y+n+1)) break;
      if (y+n+2 < h && val(y+n) == val(y+n+1) && val(y+n) == val(y+n+2)) break;
      ++n;
    }
    ops.push_back(uint8_t(0x80 | n)); ++nops;
    for (int k=0; k<n; ++k) ops.push_back(val(y+k));
    y += n;
  }

  if (nops > 255) {
    // Too many operations: write the column as unique runs.
    ops.clear(); nops = 0;
    for (y=0; y<h; ) {
      int n = std::min(127, h - y);
      ops.push_back(uint8_t(0x80 | n)); ++nops;
      for (int k=0; k<n; ++k) ops.push_back(val(y+k));
      y += n;
    }
  }
  out.push_back(uint8_t(nops));
  out.insert(out.end(), ops.begin(), ops.end());
}

void write_op5_dlta(Writer& wr, const std::vector<uint8_t>& cur, const std::vector<uint8_t>& ref, int rowbytes, int planes, int h)
{
  const int stride = rowbytes * planes;
  std::vector<uint8_t> data;
  uint32_t ptr[16] = { 0 };

  for (int p=0; p<planes; ++p) {
    bool changed = false;
    for (int y=0; y<h && !changed; ++y)
      changed = std::memcmp(&cur[size_t(y)*stride + p*rowbytes], &ref[size_t(y)*stride + p*rowbytes], rowbytes) != 0;
    if (!changed)
      continue;
    ptr[p] = uint32_t(64 + data.size());
    for (int col=0; col<rowbytes; ++col)
      encode_op5_column(&cur[p*rowbytes + col], &ref[p*rowbytes + col], stride, h, data);
  }

  size_t pos = wr.begin("DLTA");
  for (int i=0; i<16; ++i) wr.u32(ptr[i]);
  wr.bytes(data.data(), data.size());
  wr.end(pos);
}

void write_anhd(Writer& wr, int w, int h, int jiffies)
{
  size_t pos = wr.begin("ANHD");
  wr.u8(5);                 // Operation: byte vertical delta
  wr.u8(0);
  wr.u16(w); wr.u16(h);
  wr.u16(0); wr.u16(0);
  wr.u32(0);                // abstime
  wr.u32(uint32_t(jiffies));// reltime
  wr.u8(0);                 // interleave: 0 = two frames back
  wr.u8(0);
  wr.u32(0);                // bits
  for (int i=0; i<16; ++i) wr.u8(0);
  wr.end(pos);
}

int mode_from_extension(const std::string& filename)
{
  std::string ext = base::string_to_lower(base::get_file_extension(filename));
  if (ext == "ham" || ext == "ham6") return kHAM6;
  if (ext == "ham8") return kHAM8;
  if (ext == "ehb") return kEHB;
  return -1;
}

// Reports palette progress as the first part of the save progress.
class PaletteProgress : public render::PaletteOptimizerDelegate {
public:
  PaletteProgress(FileOp* fop, double scale) : m_fop(fop), m_scale(scale) { }
  void onPaletteOptimizerProgress(double progress) override {
    m_max = std::max(m_max, progress * m_scale);
    m_fop->setProgress(m_max);
  }
  bool onPaletteOptimizerContinue() override { return !m_fop->isStop(); }
private:
  FileOp* m_fop;
  double m_scale;
  double m_max = 0.0;
};

// Makes an optimized palette from some frames (at most 32 frames).
bool make_optimized_palette(FileOp* fop, const Sprite* sprite, frame_t nframes, Palette* pal)
{
  PaletteProgress progress(fop, 0.25);
  render::PaletteOptimizer optimizer;
  ImageRef flat(Image::create(IMAGE_RGB, sprite->width(), sprite->height()));
  render::Render render;
  const frame_t step = std::max<frame_t>(1, (nframes + 31) / 32);
  for (frame_t f=0; f<nframes; f+=step) {
    flat->clear(0);
    render.renderSprite(flat.get(), sprite, f);
    optimizer.feedWithImage(flat.get(), false);
    progress.onPaletteOptimizerProgress(0.5 * double(f+1) / double(nframes));
    if (fop->isStop())
      return false;
  }
  optimizer.calculate(*pal, -1, nullptr);
  progress.onPaletteOptimizerProgress(1.0);
  return true;
}

// Improves the 32 EHB base colours with some k-means steps. A pixel
// near a half-bright colour moves its base colour too.
void refine_ehb_palette(const Sprite* sprite, frame_t nframes, Palette* pal)
{
  const int w = sprite->width(), h = sprite->height();
  std::vector<uint32_t> samples;
  ImageRef flat(Image::create(IMAGE_RGB, w, h));
  render::Render render;
  const frame_t fstep = std::max<frame_t>(1, (nframes + 3) / 4);
  const int nf = int((nframes + fstep - 1) / fstep);
  const size_t perFrame = 65536 / std::max(1, nf);
  const size_t pstep = std::max<size_t>(1, size_t(w) * h / perFrame);
  for (frame_t f=0; f<nframes; f+=fstep) {
    flat->clear(0);
    render.renderSprite(flat.get(), sprite, f);
    for (size_t i=0; i<size_t(w)*h; i+=pstep) {
      color_t c = reinterpret_cast<const uint32_t*>(flat->getPixelAddress(0, int(i / w)))[i % w];
      if (rgba_geta(c) > 0)
        samples.push_back(c);
    }
  }
  if (samples.empty())
    return;

  int base[32][3];
  for (int i=0; i<32; ++i) {
    color_t c = pal->getEntry(i);
    base[i][0] = rgba_getr(c); base[i][1] = rgba_getg(c); base[i][2] = rgba_getb(c);
  }
  for (int iter=0; iter<8; ++iter) {
    double sum[32][3] = { { 0 } };
    double cnt[32] = { 0 };
    for (color_t c : samples) {
      int r = rgba_getr(c), g = rgba_getg(c), b = rgba_getb(c);
      int best = 0, bestd = 0x7fffffff;
      for (int k=0; k<64; ++k) {
        int k0 = k & 31, sh = k >> 5;
        int d = dist2(r, g, b, base[k0][0] >> sh, base[k0][1] >> sh, base[k0][2] >> sh);
        if (d < bestd) { bestd = d; best = k; }
      }
      int k0 = best & 31, m = (best >> 5) + 1;
      sum[k0][0] += r*m; sum[k0][1] += g*m; sum[k0][2] += b*m;
      cnt[k0] += 1;
    }
    for (int i=0; i<32; ++i) {
      if (cnt[i] == 0)
        continue;
      for (int k=0; k<3; ++k)
        base[i][k] = clamp255(int(sum[i][k] / cnt[i] + 0.5));
    }
  }
  for (int i=0; i<32; ++i)
    pal->setEntry(i, rgba(base[i][0], base[i][1], base[i][2], 255));
}

bool save_iff(FileOp* fop, bool anim)
{
  const Sprite* sprite = fop->document()->sprite();
  const int w = sprite->width(), h = sprite->height();

  IffFormatOptions defaults;
  const IffFormatOptions* opts = dynamic_cast<const IffFormatOptions*>(fop->sequenceGetFormatOptions().get());
  if (!opts) {
    defaults.mode = std::max(int(kAuto), mode_from_extension(fop->filename()));
    opts = &defaults;
  }

  SaveSetup s;
  s.mode = opts->mode;
  if (s.mode == kAuto)
    s.mode = (sprite->pixelFormat() == IMAGE_INDEXED ? kIndexed: (anim ? kHAM8: kDeep24));
  if (anim && s.mode == kDeep24)
    s.mode = kHAM8;

  const frame_t nframes = (anim ? sprite->totalFrames(): frame_t(1));
  const bool directIndexed = (s.mode == kIndexed && sprite->pixelFormat() == IMAGE_INDEXED);
  const bool hasAlpha = (sprite->backgroundLayer() == nullptr);
  s.masked = (!anim && hasAlpha);
  s.transparentIndex = (directIndexed ? sprite->transparentColor(): 0);

  // Build the palette for the mode.
  switch (s.mode) {
    case kIndexed:
      if (directIndexed) {
        s.pal = Palette::create(std::max(2, std::min(256, sprite->palette(0)->size())));
        for (int i=0; i<s.pal->size(); ++i)
          s.pal->setEntry(i, sprite->palette(0)->getEntry(i));
      }
      else {
        s.pal = Palette::create(256);
        if (!make_optimized_palette(fop, sprite, nframes, s.pal.get()))
          return false;
      }
      s.planes = bits_for(s.pal->size());
      break;
    case kEHB:
    case kHAM6:
    case kHAM8: {
      const int n = (s.mode == kEHB ? 32: (s.mode == kHAM6 ? 16: 64));
      s.pal = Palette::create(n);
      s.pal->setFrame(0);
      if (!make_optimized_palette(fop, sprite, nframes, s.pal.get()))
        return false;
      if (s.mode == kHAM6) {
        for (int i=0; i<n; ++i) {
          color_t c = s.pal->getEntry(i);
          s.pal->setEntry(i, rgba((rgba_getr(c)>>4)*17, (rgba_getg(c)>>4)*17, (rgba_getb(c)>>4)*17, 255));
        }
      }
      if (s.mode == kEHB) {
        refine_ehb_palette(sprite, nframes, s.pal.get());
        s.ehb.resize(64);
        for (int i=0; i<32; ++i) {
          color_t c = s.pal->getEntry(i);
          s.ehb[i] = c;
          s.ehb[i+32] = rgba(rgba_getr(c)>>1, rgba_getg(c)>>1, rgba_getb(c)>>1, 255);
        }
      }
      s.planes = (s.mode == kHAM8 ? 8: 6);
      s.camg = (s.mode == kEHB ? camgEHB: camgHAM);
      break;
    }
    case kDeep24:
      s.planes = 24;
      s.pal = Palette::create(1);
      break;
  }

  s.dither = opts->dither;
  NearestColor nearest;
  {
    std::vector<color_t> colors;
    if (s.mode == kEHB)
      colors = s.ehb;
    else
      for (int i=0; i<s.pal->size(); ++i)
        colors.push_back(s.pal->getEntry(i));
    nearest.reset(colors, s.mode == kIndexed || s.mode == kEHB);
  }
  const double progressBase = (directIndexed || s.mode == kDeep24 ? 0.0: 0.25);

  const int rowbytes = ((w + 15) >> 4) << 1;
  ImageRef img(Image::create(directIndexed ? IMAGE_INDEXED: IMAGE_RGB, w, h));
  render::Render render;
  Encoded enc;
  std::vector<uint8_t> planar, prev1, prev2, frame0, frame1;

  Writer wr;
  size_t animForm = 0;
  if (anim) {
    wr.id("FORM");
    animForm = wr.buf.size();
    wr.u32(0);
    wr.id("ANIM");
  }

  const Palette* lastPal = nullptr;
  auto renderFrame = [&](frame_t f) {
    img->clear(directIndexed ? sprite->transparentColor(): 0);
    render.renderSprite(img.get(), sprite, f);
    encode_frame(s, nearest, img.get(), enc);
    chunky_to_planar(enc, w, h, s.planes, rowbytes, s.masked, planar);
  };
  auto jiffies = [&](frame_t f) {
    return std::max(1, (sprite->frameDuration(f) * 60 + 500) / 1000);
  };

  // Two extra deltas at the end repeat frames 0 and 1 for looping.
  const frame_t total = (anim && nframes > 1 ? nframes + 2: nframes);
  for (frame_t i=0; i<total; ++i) {
    const frame_t f = (i < nframes ? i: i - nframes);
    const Palette* fpal = (directIndexed ? sprite->palette(f): s.pal.get());
    if (i < nframes)
      renderFrame(f);
    else
      planar = (f == 0 ? frame0: frame1);

    size_t form = 0;
    if (anim) form = wr.begin("FORM");
    else { wr.id("FORM"); form = wr.buf.size(); wr.u32(0); }
    wr.id("ILBM");

    if (i == 0) {
      write_bmhd(wr, w, h, s, opts->compress);
      write_cmap(wr, s, fpal);
      if (s.camg) {
        size_t pos = wr.begin("CAMG");
        wr.u32(s.camg);
        wr.end(pos);
      }
      write_body(wr, planar, rowbytes, s.planes + (s.masked ? 1: 0), h, opts->compress);
      frame0 = planar;
      prev1 = prev2 = planar;
    }
    else {
      write_anhd(wr, w, h, jiffies(i > 0 ? (i-1) % nframes: 0));
      if (fpal != lastPal && fpal->countDiff(*lastPal, nullptr, nullptr) > 0)
        write_cmap(wr, s, fpal);
      write_op5_dlta(wr, planar, prev2, rowbytes, s.planes, h);
      if (i == 1)
        frame1 = planar;
      prev2 = std::move(prev1);
      prev1 = planar;
    }
    lastPal = fpal;

    if (anim) wr.end(form);
    else {
      uint32_t size = uint32_t(wr.buf.size() - form - 4);
      wr.buf[form] = uint8_t(size >> 24); wr.buf[form+1] = uint8_t(size >> 16);
      wr.buf[form+2] = uint8_t(size >> 8); wr.buf[form+3] = uint8_t(size);
    }

    fop->setProgress(progressBase + (1.0 - progressBase) * double(i+1) / double(total + 1));
    if (fop->isStop())
      break;
  }

  if (anim) {
    uint32_t size = uint32_t(wr.buf.size() - animForm - 4);
    wr.buf[animForm] = uint8_t(size >> 24); wr.buf[animForm+1] = uint8_t(size >> 16);
    wr.buf[animForm+2] = uint8_t(size >> 8); wr.buf[animForm+3] = uint8_t(size);
  }

  FileHandle handle(open_file_with_exception(fop->filename(), "wb"));
  if (std::fwrite(wr.buf.data(), 1, wr.buf.size(), handle.get()) != wr.buf.size()) {
    fop->setError("Error writing the IFF file\n");
    return false;
  }
  fop->setProgress(1.0);
  return true;
}

base::SharedPtr<FormatOptions> get_iff_options(FileOp* fop, bool anim)
{
  base::SharedPtr<IffFormatOptions> opts(new IffFormatOptions);
  const IffFormatOptions* old = dynamic_cast<const IffFormatOptions*>(fop->document()->getFormatOptions().get());
  if (old)
    *opts = *old;

  opts->mode = get_config_int("IFF", "Mode", opts->mode);
  opts->compress = get_config_bool("IFF", "Compress", opts->compress);
  opts->dither = get_config_bool("IFF", "Dither", opts->dither);
  int extMode = mode_from_extension(fop->filename());
  if (extMode >= 0)
    opts->mode = extMode;

  if (!fop->context() || !App::instance()->isGui())
    return opts;

  try {
    app::gen::IffOptions win;
    if (anim)
      win.mode()->removeItem(kDeep24);
    win.mode()->setSelectedItemIndex(std::min(opts->mode, win.mode()->getItemCount()-1));
    win.compress()->setSelected(opts->compress);
    win.dither()->setSelected(opts->dither);

    win.openWindowInForeground();

    if (win.closer() != win.ok())
      return base::SharedPtr<FormatOptions>(nullptr);

    opts->mode = base::convert_to<int>(win.mode()->getValue());
    opts->compress = win.compress()->isSelected();
    opts->dither = win.dither()->isSelected();
    set_config_int("IFF", "Mode", opts->mode);
    set_config_bool("IFF", "Compress", opts->compress);
    set_config_bool("IFF", "Dither", opts->dither);
    return opts;
  }
  catch (std::exception& e) {
    Console::showException(e);
    return base::SharedPtr<FormatOptions>(nullptr);
  }
}

} // anonymous namespace

class IffFormat : public FileFormat {
  const char* onGetName() const override { return "iff"; }
  const char* onGetExtensions() const override { return "iff,ilbm,lbm,ham,ham6,ham8,ehb"; }
  int onGetFlags() const override {
    return
      FILE_SUPPORT_LOAD |
      FILE_SUPPORT_SAVE |
      FILE_SUPPORT_RGB |
      FILE_SUPPORT_RGBA |
      FILE_SUPPORT_GRAY |
      FILE_SUPPORT_GRAYA |
      FILE_SUPPORT_INDEXED |
      FILE_SUPPORT_GET_FORMAT_OPTIONS;
  }
  bool onLoad(FileOp* fop) override { return load_iff(fop); }
  bool onSave(FileOp* fop) override { return save_iff(fop, false); }
  base::SharedPtr<FormatOptions> onGetFormatOptions(FileOp* fop) override { return get_iff_options(fop, false); }
};

class AnimFormat : public FileFormat {
  const char* onGetName() const override { return "anim"; }
  const char* onGetExtensions() const override { return "anim,anm"; }
  int onGetFlags() const override {
    return
      FILE_SUPPORT_LOAD |
      FILE_SUPPORT_SAVE |
      FILE_SUPPORT_RGB |
      FILE_SUPPORT_GRAY |
      FILE_SUPPORT_INDEXED |
      FILE_SUPPORT_FRAMES |
      FILE_SUPPORT_PALETTES |
      FILE_SUPPORT_GET_FORMAT_OPTIONS;
  }
  bool onLoad(FileOp* fop) override { return load_iff(fop); }
  bool onSave(FileOp* fop) override { return save_iff(fop, true); }
  base::SharedPtr<FormatOptions> onGetFormatOptions(FileOp* fop) override { return get_iff_options(fop, true); }
};

static FileFormat::Regular<IffFormat> ff_iff{"iff"};
static FileFormat::Regular<AnimFormat> ff_anim{"anim"};

} // namespace app
