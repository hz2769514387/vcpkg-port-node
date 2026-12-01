// The GDI backend: the one that always exists.
//
// It is what makes `gui_window` and its self-test work on any Windows machine, with no dependency
// beyond user32/gdi32 - which is also why the case can assert a pixel on every Windows leg. The Skia
// backend (`render_skia.cpp`) implements the same interface and is selected when the port has it.
#include "renderer.h"

namespace {

COLORREF ToColorRef(uint32_t argb) {
  return RGB((argb >> 16) & 0xff, (argb >> 8) & 0xff, argb & 0xff);
}

bool IsDark(uint32_t argb) {
  const int luminance = ((argb >> 16) & 0xff) * 30 + ((argb >> 8) & 0xff) * 59 + (argb & 0xff) * 11;
  return luminance < 12800;
}

class GdiRenderer final : public Renderer {
 public:
  ~GdiRenderer() override {
    if (bitmap_ != nullptr) {
      DeleteObject(bitmap_);
    }
    if (memory_ != nullptr) {
      DeleteDC(memory_);
    }
  }

  void Resize(int width, int height) override {
    if (width == width_ && height == height_ && memory_ != nullptr) {
      return;
    }
    width_ = width;
    height_ = height;
    HDC screen = GetDC(nullptr);
    HDC memory = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    ReleaseDC(nullptr, screen);
    if (bitmap_ != nullptr) {
      DeleteObject(bitmap_);
    }
    if (memory_ != nullptr) {
      DeleteDC(memory_);
    }
    memory_ = memory;
    bitmap_ = bitmap;
    old_bitmap_ = SelectObject(memory_, bitmap_);
  }

  void Draw(const std::vector<DrawCommand>& commands, const std::string&) override {
    if (memory_ == nullptr) {
      return;
    }
    RECT full{0, 0, width_, height_};
    HBRUSH background = CreateSolidBrush(RGB(255, 255, 255));
    FillRect(memory_, &full, background);
    DeleteObject(background);

    HGDIOBJ previous_font = SelectObject(memory_, GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(memory_, TRANSPARENT);
    for (const DrawCommand& command : commands) {
      const int saved = command.has_clip ? SaveDC(memory_) : 0;
      if (command.has_clip) {
        IntersectClipRect(memory_, command.clip.left, command.clip.top, command.clip.right,
                          command.clip.bottom);
      }
      if (command.fills) {
        HBRUSH brush = CreateSolidBrush(ToColorRef(command.argb));
        FillRect(memory_, &command.box, brush);
        DeleteObject(brush);
        if (command.focused) {
          HBRUSH ring = CreateSolidBrush(IsDark(command.argb) ? RGB(230, 230, 230) : RGB(20, 20, 20));
          FrameRect(memory_, &command.box, ring);
          DeleteObject(ring);
        }
        if (command.has_clip) {
          RestoreDC(memory_, saved);
        }
        continue;
      }
      SetTextColor(memory_, IsDark(command.argb) ? RGB(240, 240, 240) : RGB(20, 20, 20));
      int y = command.box.top;
      for (const std::wstring& line : command.lines) {
        RECT box = command.box;
        box.top = y;
        box.bottom = y + 16;
        DrawTextW(memory_, line.c_str(), -1, &box, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
        y += 16;
      }
      if (command.focused) {
        HBRUSH ring = CreateSolidBrush(IsDark(command.argb) ? RGB(230, 230, 230) : RGB(20, 20, 20));
        FrameRect(memory_, &command.box, ring);
        DeleteObject(ring);
      }
      if (command.has_clip) {
        RestoreDC(memory_, saved);
      }
    }
    SelectObject(memory_, previous_font);
  }

  void Present(HDC target) override {
    if (memory_ != nullptr) {
      BitBlt(target, 0, 0, width_, height_, memory_, 0, 0, SRCCOPY);
    }
  }

 private:
  int width_ = 0;
  int height_ = 0;
  HDC memory_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ old_bitmap_ = nullptr;
};

}  // namespace

std::unique_ptr<Renderer> CreateGdiRenderer() { return std::make_unique<GdiRenderer>(); }
