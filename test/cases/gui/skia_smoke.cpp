// The Skia backend, asserted without a window.
//
// `gui_window_skia` proves the whole thing on Windows - a real window, a real message loop, pixels
// read back from a device context. That leaves the backend untested everywhere else, because a
// window is not something a Linux runner can meaningfully create. This program closes the gap: the
// same display list, the same renderer, and `Snapshot` instead of `Present`, so the four pointer
// states are asserted from raw pixels on any platform.
//
// It is the same four assertions the window makes - idle, hover, press, and the colour state chose
// after a click - which is deliberate: two hosts, one behaviour, no room for the backend to differ.
#include <node.h>
#include <node_api.h>
#include <v8.h>

#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "display_list.h"
#include "renderer.h"

// core.cpp: the retained tree and the op stream, registered as the linked binding `ui-native`.
napi_value UiNativeInit(napi_env env, napi_value exports);

namespace {

constexpr int kWidth = 800;
constexpr int kHeight = 600;
constexpr int kProbeX = 136;  // the counter's centre, the same point the window samples
constexpr int kProbeY = 30;

struct App {
  v8::Isolate* isolate = nullptr;
  v8::Global<v8::Context> context;
  v8::Global<v8::Function> frame_fn;
  v8::Global<v8::Function> pointer_fn;
  std::vector<DrawCommand> display;
  std::unique_ptr<Renderer> renderer;
  std::string locale = "zh-CN";
  unsigned frames = 0;
};

App g_app;

class IsolateScope {
 public:
  explicit IsolateScope(v8::Isolate* isolate)
      : locker_(isolate), isolate_scope_(isolate), handle_scope_(isolate) {
    context_scope_.emplace(g_app.context.Get(isolate));
  }

 private:
  v8::Locker locker_;
  v8::Isolate::Scope isolate_scope_;
  v8::HandleScope handle_scope_;
  std::optional<v8::Context::Scope> context_scope_;
};

bool RefreshDisplay() {
  if (g_app.frame_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[2] = {v8::Integer::New(g_app.isolate, kWidth),
                                  v8::Integer::New(g_app.isolate, kHeight)};
  v8::Local<v8::Value> result;
  if (!g_app.frame_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 2, argv)
           .ToLocal(&result) ||
      !result->IsArray()) {
    return false;
  }
  g_app.display = gui::ReadDisplay(g_app.isolate, context, result.As<v8::Array>());
  g_app.frames += 1;
  return true;
}

bool DeliverPointer(const char* type, int x, int y) {
  if (g_app.pointer_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[3] = {v8::String::NewFromUtf8(g_app.isolate, type).ToLocalChecked(),
                                  v8::Integer::New(g_app.isolate, x),
                                  v8::Integer::New(g_app.isolate, y)};
  v8::Local<v8::Value> result;
  if (!g_app.pointer_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 3, argv)
           .ToLocal(&result)) {
    return false;
  }
  return result->IsBoolean() && result.As<v8::Boolean>()->Value();
}

// Draws the current display list and reads one pixel out of it.
uint32_t Probe(int x, int y) {
  g_app.renderer->Resize(kWidth, kHeight);
  g_app.renderer->Draw(g_app.display, g_app.locale);
  std::vector<uint32_t> pixels;
  int width = 0;
  int height = 0;
  g_app.renderer->Snapshot(&pixels, &width, &height);
  if (x < 0 || y < 0 || x >= width || y >= height) {
    return 0;
  }
  return pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)];
}

void Pump() {
  for (int i = 0; i < 2; ++i) {
    RefreshDisplay();
  }
}

int Fail(const char* what, uint32_t got, uint32_t want) {
  std::printf("gui: skia smoke %s painted 0x%08x, expected 0x%08x\n", what, got, want);
  return 1;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::printf("usage: gui_skia_smoke <window-app.js>\n");
    return 2;
  }

  std::vector<std::string> args = {std::string("gui_skia_smoke"), std::string(argv[1])};
  std::shared_ptr<node::InitializationResult> initialization =
      node::InitializeOncePerProcess(
          args, {node::ProcessInitializationFlags::kNoInitializeV8,
                 node::ProcessInitializationFlags::kNoInitializeNodeV8Platform,
                 node::ProcessInitializationFlags::kDisableNodeOptionsEnv,
                 node::ProcessInitializationFlags::kNoDefaultSignalHandling});
  if (initialization->early_return() != 0) {
    return initialization->exit_code();
  }
  std::unique_ptr<node::MultiIsolatePlatform> platform = node::MultiIsolatePlatform::Create(4);
  v8::V8::InitializePlatform(platform.get());
  v8::V8::Initialize();

  std::vector<std::string> errors;
  std::unique_ptr<node::CommonEnvironmentSetup> setup = node::CommonEnvironmentSetup::Create(
      platform.get(), &errors, initialization->args(), initialization->exec_args());
  if (!setup) {
    for (const std::string& error : errors) {
      std::fprintf(stderr, "gui: %s\n", error.c_str());
    }
    return 1;
  }
  node::AddLinkedBinding(setup->env(), "ui-native", UiNativeInit,
                         NODE_API_DEFAULT_MODULE_API_VERSION);

  v8::Isolate* isolate = setup->isolate();
  g_app.isolate = isolate;
  {
    v8::Locker locker(isolate);
    v8::Isolate::Scope isolate_scope(isolate);
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = setup->context();
    v8::Context::Scope context_scope(context);
    g_app.context.Reset(isolate, context);

    v8::MaybeLocal<v8::Value> loaded = node::LoadEnvironment(
        setup->env(),
        "const Module = require('node:module');"
        "const load = Module._load;"
        "Module._load = function (request, parent, isMain) {"
        "  if (request === 'ui-native') return process._linkedBinding('ui-native');"
        "  return load.apply(this, arguments);"
        "};"
        "const publicRequire = Module.createRequire(process.cwd() + '/');"
        "globalThis.require = publicRequire;"
        "publicRequire(process.argv[1]);");
    if (loaded.IsEmpty()) {
      std::fprintf(stderr, "gui: the application script threw\n");
    }

    auto take = [&](const char* name) {
      v8::Local<v8::Value> value;
      if (!context->Global()
               ->Get(context, v8::String::NewFromUtf8(isolate, name).ToLocalChecked())
               .ToLocal(&value) ||
          !value->IsFunction()) {
        return v8::Global<v8::Function>();
      }
      return v8::Global<v8::Function>(isolate, value.As<v8::Function>());
    };
    g_app.frame_fn = take("__gui_frame");
    g_app.pointer_fn = take("__gui_pointer");
    v8::Local<v8::Value> locale;
    if (context->Global()
            ->Get(context, v8::String::NewFromUtf8Literal(isolate, "__gui_locale"))
            .ToLocal(&locale) &&
        locale->IsFunction()) {
      v8::Local<v8::Value> value;
      v8::Local<v8::Function> fn = locale.As<v8::Function>();
      if (fn->Call(context, context->Global(), 0, nullptr).ToLocal(&value) && value->IsString()) {
        v8::String::Utf8Value utf8(isolate, value.As<v8::String>());
        if (*utf8 != nullptr) {
          g_app.locale = *utf8;
        }
      }
    }
  }

  g_app.renderer = CreateSkiaRenderer();

  int result = 0;
  Pump();
  if (g_app.display.empty()) {
    std::printf("gui: skia smoke produced no display list\n");
    result = 1;
  }

  const uint32_t idle = result == 0 ? Probe(kProbeX, kProbeY) : 0;
  if (result == 0 && idle != 0xFF3060FFu) {
    result = Fail("idle", idle, 0xFF3060FFu);
  }

  uint32_t hovered = 0;
  uint32_t pressed = 0;
  uint32_t clicked = 0;
  if (result == 0) {
    DeliverPointer("move", kProbeX, kProbeY);
    Pump();
    hovered = Probe(kProbeX, kProbeY);
    if (hovered != 0xFF4A7BFFu) {
      result = Fail("hover", hovered, 0xFF4A7BFFu);
    }
  }
  if (result == 0) {
    DeliverPointer("down", kProbeX, kProbeY);
    Pump();
    pressed = Probe(kProbeX, kProbeY);
    if (pressed != 0xFF2A4FD0u) {
      result = Fail("press", pressed, 0xFF2A4FD0u);
    }
  }
  if (result == 0) {
    if (!DeliverPointer("up", kProbeX, kProbeY)) {
      std::printf("gui: skia smoke delivered a release with no click\n");
      result = 1;
    }
  }
  if (result == 0) {
    // The pointer stays over the button after a click, so it keeps painting the hover colour: move
    // it away to read the colour the state change produced.
    DeliverPointer("move", 400, 400);
    Pump();
    clicked = Probe(kProbeX, kProbeY);
    if (clicked != 0xFF40A060u) {
      result = Fail("after the click", clicked, 0xFF40A060u);
    }
  }

  if (result == 0) {
    std::printf(
        "gui: skia smoke [headless] painted %u frames, idle 0x%08x -> hover 0x%08x -> press "
        "0x%08x -> click 0x%08x\n",
        g_app.frames, idle, hovered, pressed, clicked);
  }

  g_app.renderer.reset();
  g_app.context.Reset();
  g_app.frame_fn.Reset();
  g_app.pointer_fn.Reset();
  node::Stop(setup->env());
  setup.reset();
  v8::V8::Dispose();
  v8::V8::DisposePlatform();
  platform.reset();
  node::TearDownOncePerProcess();
  return result;
}
