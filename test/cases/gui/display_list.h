// The one conversion from a JavaScript display list to the structure a renderer draws.
//
// Two hosts consume it - the Win32 window and the headless Skia smoke test - and they must agree on
// what a frame is down to the field names, or the window and the assertion would be testing
// different things. So the conversion lives here, is a header, and takes nothing but V8 handles.
#pragma once

#include <v8.h>

#include <cstdint>
#include <string>
#include <vector>

#include "renderer.h"

namespace gui {

inline double NumberProperty(v8::Local<v8::Context> context, v8::Isolate* isolate,
                             v8::Local<v8::Object> object, const char* name) {
  v8::Local<v8::Value> value;
  if (!object->Get(context, v8::String::NewFromUtf8(isolate, name).ToLocalChecked())
           .ToLocal(&value) ||
      !value->IsNumber()) {
    return 0.0;
  }
  return value.As<v8::Number>()->Value();
}

inline std::string StringProperty(v8::Isolate* isolate, v8::Local<v8::Context> context,
                                  v8::Local<v8::Object> object, const char* name) {
  v8::Local<v8::Value> value;
  if (!object->Get(context, v8::String::NewFromUtf8(isolate, name).ToLocalChecked())
           .ToLocal(&value) ||
      !value->IsString()) {
    return {};
  }
  v8::String::Utf8Value utf8(isolate, value.As<v8::String>());
  return *utf8 == nullptr ? std::string() : std::string(*utf8);
}

// The array `__gui_frame` returned, turned into draw commands. A box whose `lines` is an array is a
// text run; everything else is a filled rectangle, with an optional clip and focus ring.
inline std::vector<DrawCommand> ReadDisplay(v8::Isolate* isolate, v8::Local<v8::Context> context,
                                            v8::Local<v8::Array> boxes) {
  std::vector<DrawCommand> display;
  display.reserve(boxes->Length());
  for (uint32_t i = 0; i < boxes->Length(); ++i) {
    v8::Local<v8::Value> entry;
    if (!boxes->Get(context, i).ToLocal(&entry) || !entry->IsObject()) {
      continue;
    }
    v8::Local<v8::Object> box = entry.As<v8::Object>();
    DrawCommand command;
    const double x = NumberProperty(context, isolate, box, "x");
    const double y = NumberProperty(context, isolate, box, "y");
    const double width = NumberProperty(context, isolate, box, "width");
    const double height = NumberProperty(context, isolate, box, "height");
    // int on the platforms without windows.h, LONG with it; both accept these conversions.
    command.box = {static_cast<int>(x), static_cast<int>(y), static_cast<int>(x + width),
                   static_cast<int>(y + height)};
    command.argb = static_cast<uint32_t>(NumberProperty(context, isolate, box, "color"));

    v8::Local<v8::Value> focused;
    if (box->Get(context, v8::String::NewFromUtf8Literal(isolate, "focused")).ToLocal(&focused) &&
        focused->IsBoolean()) {
      command.focused = focused.As<v8::Boolean>()->Value();
    }

    v8::Local<v8::Value> clip;
    if (box->Get(context, v8::String::NewFromUtf8Literal(isolate, "clip")).ToLocal(&clip) &&
        clip->IsObject()) {
      v8::Local<v8::Object> region = clip.As<v8::Object>();
      const double left = NumberProperty(context, isolate, region, "x");
      const double top = NumberProperty(context, isolate, region, "y");
      command.clip = {static_cast<int>(left), static_cast<int>(top),
                      static_cast<int>(left + NumberProperty(context, isolate, region, "width")),
                      static_cast<int>(top + NumberProperty(context, isolate, region, "height"))};
      command.has_clip = true;
    }

    v8::Local<v8::Value> lines;
    if (box->Get(context, v8::String::NewFromUtf8Literal(isolate, "lines")).ToLocal(&lines) &&
        lines->IsArray()) {
      v8::Local<v8::Array> array = lines.As<v8::Array>();
      command.fills = false;
      for (uint32_t line = 0; line < array->Length(); ++line) {
        v8::Local<v8::Value> text;
        if (array->Get(context, line).ToLocal(&text) && text->IsString()) {
          v8::String::Utf8Value utf8(isolate, text.As<v8::String>());
          command.lines.push_back(*utf8 == nullptr ? std::string() : std::string(*utf8));
        }
      }
    }
    display.push_back(std::move(command));
  }
  return display;
}

}  // namespace gui
