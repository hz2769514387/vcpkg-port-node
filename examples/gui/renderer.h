// What a window backend has to do, and the one structure it consumes.
//
// The framework already decided what a frame looks like: a list of boxes, in draw order, each either
// a filled rectangle or a run of text lines. This header is where that list stops being GDI- or
// Skia-specific, so the two backends cannot drift apart in what they are given - only in how they
// paint it.
//
// It is also platform-neutral on purpose. `Present` is a Windows concept (a device context), so it
// only exists there; `Draw` and `Snapshot` do not, which is what lets the Skia backend be tested on
// a Linux runner with no window and no display.
#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
using PixelBox = RECT;
#else
struct PixelBox {
  int left = 0;
  int top = 0;
  int right = 0;
  int bottom = 0;
};
#endif

// One entry of the display list, already converted from the JavaScript object. Text is UTF-8, the
// one encoding the whole pipeline agrees on; each backend converts for its own text API.
struct DrawCommand {
  PixelBox box{};
  uint32_t argb = 0xFF000000;       // the colour the framework chose: 0xAARRGGBB
  bool fills = true;                // a rectangle, or text inside the box
  std::vector<std::string> lines;   // already wrapped by the core, one entry per line
  // The region this command may paint inside. Set for anything under a clipping container - a
  // scrolled list, a modal - and empty for everything else.
  bool has_clip = false;
  PixelBox clip{};
  // A focus ring is a frame around the box, not a colour swap: colour alone cannot be seen by
  // everyone, and a ring is what every platform's keyboard user expects.
  bool focused = false;
};

class Renderer {
 public:
  virtual ~Renderer() = default;
  virtual void Resize(int width, int height) = 0;
  // Paints a frame into the backend's own surface. `locale` is what a font stack uses to pick a
  // preferred family before it starts falling back character by character.
  virtual void Draw(const std::vector<DrawCommand>& commands, const std::string& locale) = 0;

#ifdef _WIN32
  // Hands the finished frame to the window's device context.
  virtual void Present(HDC target) = 0;
#endif

  // The frame as pixels, 0xAARRGGBB, top-down, `width * height` entries. This is what a headless
  // assertion reads: a renderer that can only paint into a window cannot be tested on a machine
  // with no window, and the Skia backend has to be testable on Linux.
  virtual void Snapshot(std::vector<uint32_t>* pixels, int* width, int* height) = 0;
};

std::unique_ptr<Renderer> CreateGdiRenderer();

#ifdef GUI_WITH_SKIA
std::unique_ptr<Renderer> CreateSkiaRenderer();
#endif
