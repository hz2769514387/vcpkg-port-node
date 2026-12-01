// What a window backend has to do, and the one structure it consumes.
//
// The framework already decided what a frame looks like: a list of boxes, in draw order, each either
// a filled rectangle or a run of text lines. This header is where that list stops being GDI- or
// Skia-specific, so the two backends cannot drift apart in what they are given - only in how they
// paint it.
#pragma once

// Before <windows.h>, because every translation unit that includes this header ends up with Win32
// symbols: without NOMINMAX, `max` and `min` become macros and Skia's own headers stop compiling -
// with errors that name Skia and are not Skia's fault.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// One entry of the display list, already converted from the JavaScript object.
struct DrawCommand {
  RECT box{};
  uint32_t argb = 0xFF000000;   // the colour the framework chose: 0xAARRGGBB
  bool fills = true;            // a rectangle, or text inside the box
  std::vector<std::wstring> lines;  // already wrapped by the core, one entry per line
  // The region this command may paint inside. Set for anything under a clipping container - a
  // scrolled list, a modal - and empty for everything else.
  bool has_clip = false;
  RECT clip{};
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
  // Hands the finished frame to the window's device context.
  virtual void Present(HDC target) = 0;
};

std::unique_ptr<Renderer> CreateGdiRenderer();

#ifdef GUI_WITH_SKIA
std::unique_ptr<Renderer> CreateSkiaRenderer();
#endif
