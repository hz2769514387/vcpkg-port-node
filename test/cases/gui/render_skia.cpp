// The Skia backend.
//
// Same frame, different painter: the display list becomes SkCanvas calls on a raster surface, and
// the text is drawn by Skia's font manager rather than by GDI's font linking. That matters for one
// reason the GDI path cannot answer: font *fallback* is chosen per character, from the same
// typeface database the rest of the platform uses, and the preferred family follows the locale. A
// Chinese label in an en-US session should still find a face with the glyphs - and the fallback
// should be this code, not a side effect of GDI's font linking.
#include "renderer.h"

#include <cstring>

#include <include/core/SkCanvas.h>
#include <include/core/SkColor.h>
#include <include/core/SkFont.h>
#include <include/core/SkFontMgr.h>
#include <include/core/SkFontStyle.h>
#include <include/core/SkImageInfo.h>
#include <include/core/SkPaint.h>
#include <include/core/SkRect.h>
#include <include/core/SkSurface.h>
#include <include/core/SkTextBlob.h>
#include <include/core/SkTypeface.h>

// One factory per platform, because Skia has no default font manager any more: the typeface database
// is whichever system one the build was configured with. That choice *is* the font fallback.
#if defined(_WIN32)
#include <include/ports/SkTypeface_win.h>
#elif defined(__APPLE__)
#include <include/ports/SkFontMgr_mac_ct.h>
#else
#include <include/ports/SkFontMgr_fontconfig.h>
#include <include/ports/SkFontScanner_FreeType.h>
#endif

namespace {

constexpr float kFontSize = 13.0f;

// One code point, decoded from UTF-8, with the bytes it occupied.
struct Unit {
  uint32_t code_point = 0;
  size_t length = 0;
};

uint32_t Decode(const std::string& text, size_t at, size_t* length) {
  const unsigned char lead = static_cast<unsigned char>(text[at]);
  if (lead < 0x80) {
    *length = 1;
    return lead;
  }
  if ((lead & 0xE0) == 0xC0) {
    *length = 2;
    return ((lead & 0x1Fu) << 6) |
           (at + 1 < text.size() ? (static_cast<unsigned char>(text[at + 1]) & 0x3Fu) : 0);
  }
  if ((lead & 0xF0) == 0xE0) {
    *length = 3;
    return ((lead & 0x0Fu) << 12) |
           (at + 1 < text.size() ? ((static_cast<unsigned char>(text[at + 1]) & 0x3Fu) << 6) : 0) |
           (at + 2 < text.size() ? (static_cast<unsigned char>(text[at + 2]) & 0x3Fu) : 0);
  }
  *length = 4;
  return ((lead & 0x07u) << 18) |
         (at + 1 < text.size() ? ((static_cast<unsigned char>(text[at + 1]) & 0x3Fu) << 12) : 0) |
         (at + 2 < text.size() ? ((static_cast<unsigned char>(text[at + 2]) & 0x3Fu) << 6) : 0) |
         (at + 3 < text.size() ? (static_cast<unsigned char>(text[at + 3]) & 0x3Fu) : 0);
}

std::wstring Widen(const std::string& utf8) {
  if (utf8.empty()) {
    return {};
  }
  const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                                         nullptr, 0);
  std::wstring wide(static_cast<size_t>(length), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), &wide[0], length);
  return wide;
}

// The family a locale prefers before fallback starts. Skia's font manager would find the glyphs
// anyway; naming the family is what decides *which* of several CJK faces is used, and that is a
// locale question, not a glyph-coverage one.
const char* PreferredFamily(const std::string& locale) {
  if (locale.rfind("zh", 0) == 0) {
    return "Microsoft YaHei";
  }
  if (locale.rfind("ja", 0) == 0) {
    return "Yu Gothic";
  }
  if (locale.rfind("ko", 0) == 0) {
    return "Malgun Gothic";
  }
  return "Segoe UI";
}

const char* LocaleTag(const std::string& locale) {
  if (locale.rfind("zh", 0) == 0) {
    return "zh-Hans";
  }
  if (locale.rfind("ja", 0) == 0) {
    return "ja";
  }
  if (locale.rfind("ko", 0) == 0) {
    return "ko";
  }
  return "en";
}

class SkiaRenderer final : public Renderer {
 public:
  SkiaRenderer() {
#if defined(_WIN32)
    font_manager_ = SkFontMgr_New_DirectWrite();
#elif defined(__APPLE__)
    font_manager_ = SkFontMgr_New_CoreText(nullptr);
#else
    font_manager_ = SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType());
#endif
  }

  void Resize(int width, int height) override {
    if (surface_ != nullptr && width == width_ && height == height_) {
      return;
    }
    width_ = width;
    height_ = height;
    surface_ = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(width, height));
  }

  void Draw(const std::vector<DrawCommand>& commands, const std::string& locale) override {
    if (surface_ == nullptr) {
      return;
    }
    SkCanvas* canvas = surface_->getCanvas();
    canvas->clear(SK_ColorWHITE);
    SkPaint paint;

    for (const DrawCommand& command : commands) {
      if (command.has_clip) {
        canvas->save();
        canvas->clipRect(SkRect::MakeLTRB(
            static_cast<float>(command.clip.left), static_cast<float>(command.clip.top),
            static_cast<float>(command.clip.right), static_cast<float>(command.clip.bottom)));
      }
      const SkRect rect = SkRect::MakeLTRB(static_cast<float>(command.box.left),
                                           static_cast<float>(command.box.top),
                                           static_cast<float>(command.box.right),
                                           static_cast<float>(command.box.bottom));
      if (command.fills) {
        paint.setColor(command.argb);
        paint.setStyle(SkPaint::kFill_Style);
        canvas->drawRect(rect, paint);
        if (command.focused) {
          SkPaint ring;
          ring.setStyle(SkPaint::kStroke_Style);
          ring.setStrokeWidth(1.0f);
          ring.setColor(IsDark(command.argb) ? SK_ColorWHITE : SK_ColorBLACK);
          canvas->drawRect(rect, ring);
        }
        if (command.has_clip) {
          canvas->restore();
        }
        continue;
      }
      if (command.lines.empty()) {
        continue;
      }
      paint.setColor(IsDark(command.argb) ? SK_ColorWHITE : SK_ColorBLACK);
      float y = static_cast<float>(command.box.top) + kFontSize;
      for (const std::string& line : command.lines) {
        DrawLine(canvas, line, static_cast<float>(command.box.left), y, locale, paint);
        y += 16.0f;
      }
      if (command.focused) {
        SkPaint ring;
        ring.setStyle(SkPaint::kStroke_Style);
        ring.setStrokeWidth(1.0f);
        ring.setColor(IsDark(command.argb) ? SK_ColorWHITE : SK_ColorBLACK);
        canvas->drawRect(rect, ring);
      }
      if (command.has_clip) {
        canvas->restore();
      }
    }
  }

  void Snapshot(std::vector<uint32_t>* pixels, int* width, int* height) override {
    *width = width_;
    *height = height_;
    pixels->assign(static_cast<size_t>(width_) * static_cast<size_t>(height_), 0xFF000000u);
    if (surface_ == nullptr) {
      return;
    }
    SkPixmap pixmap;
    if (!surface_->peekPixels(&pixmap)) {
      return;
    }
    for (int y = 0; y < pixmap.height(); ++y) {
      const uint32_t* row = pixmap.addr32(0, y);
      std::memcpy(pixels->data() + static_cast<size_t>(y) * static_cast<size_t>(pixmap.width()), row,
                  sizeof(uint32_t) * static_cast<size_t>(pixmap.width()));
    }
  }

#ifdef _WIN32
  void Present(HDC target) override {
    if (surface_ == nullptr) {
      return;
    }
    SkPixmap pixels;
    if (!surface_->peekPixels(&pixels)) {
      return;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = pixels.width();
    info.bmiHeader.biHeight = -pixels.height();  // top-down, like the surface
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(target, 0, 0, width_, height_, 0, 0, pixels.width(), pixels.height(),
                  pixels.addr(), &info, DIB_RGB_COLORS, SRCCOPY);
  }
#endif

 private:
  static bool IsDark(uint32_t argb) {
    const int luminance =
        ((argb >> 16) & 0xff) * 30 + ((argb >> 8) & 0xff) * 59 + (argb & 0xff) * 11;
    return luminance < 12800;
  }

  static std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) {
      return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                                           nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), &utf8[0], length,
                        nullptr, nullptr);
    return utf8;
  }

  // One line, split into runs of one typeface each. This is the fallback: the preferred family
  // covers most of the string, and any character it has no glyph for is looked up by codepoint.
  void DrawLine(SkCanvas* canvas, const std::string& utf8, float x, float y,
                const std::string& locale, const SkPaint& paint) {
    if (utf8.empty()) {
      return;
    }
    sk_sp<SkTypeface> preferred = font_manager_->matchFamilyStyle(PreferredFamily(locale),
                                                                  SkFontStyle());
    if (preferred == nullptr) {
      preferred = font_manager_->matchFamilyStyle(nullptr, SkFontStyle());
    }
    const char* tag = LocaleTag(locale);

    sk_sp<SkTypeface> current = preferred;
    std::string run;
    size_t at = 0;
    auto flush = [&](float* pen) {
      if (run.empty()) {
        return;
      }
      SkFont font(current, kFontSize);
      sk_sp<SkTextBlob> blob = SkTextBlob::MakeFromString(run.c_str(), font);
      canvas->drawTextBlob(blob.get(), *pen, y, paint);
      *pen += font.measureText(run.c_str(), run.size(), SkTextEncoding::kUTF8);
      run.clear();
    };

    float pen = x;
    while (at < utf8.size()) {
      size_t length = 1;
      const uint32_t code_point = Decode(utf8, at, &length);
      sk_sp<SkTypeface> face = current;
      if (current == nullptr || current->unicharToGlyph(code_point) == 0) {
        face = font_manager_->matchFamilyStyleCharacter(nullptr, SkFontStyle(), &tag, 1, code_point);
        if (face == nullptr) {
          face = current;
        }
      }
      if (face != current) {
        flush(&pen);
        current = face;
      }
      run.append(utf8, at, length);
      at += length;
    }
    flush(&pen);
  }

  sk_sp<SkFontMgr> font_manager_;
  sk_sp<SkSurface> surface_;
  int width_ = 0;
  int height_ = 0;
};

}  // namespace

std::unique_ptr<Renderer> CreateSkiaRenderer() { return std::make_unique<SkiaRenderer>(); }
