// A real window on top of the same framework: the demo a person can click.
//
// `gui_host` and `gui_app` are headless on purpose - they assert a clock and a tree. This file adds
// the one thing a person needs to believe it: a Win32 window whose message loop *is* the frame clock
// the case talks about. The pointer is three states, not one event:
//
//   WM_MOUSEMOVE   -> `__gui_pointer('move', x, y)` - the hovered node changes and the core paints
//                     its hover colour; nothing is diffed and nothing is re-rendered in JavaScript;
//   WM_LBUTTONDOWN -> `__gui_pointer('down', x, y)` - the node under the pointer paints its pressed
//                     colour until the button comes up;
//   WM_LBUTTONUP   -> `__gui_pointer('up', x, y)` - a click only if it started on the same node.
//
// Painting goes through a `Renderer`, so the same window can be drawn by GDI (always) or by Skia
// (when the port is installed with it): two backends, one display list.
//
// Two modes:
//
//   gui_window.exe <window-app.js>              the demo: an 800x600 window you can click
//   gui_window.exe <window-app.js> --self-test  a hidden window, scripted pointer, pixel readback
//
// The self-test is what runs in CI, and it exits 2 (which ctest reports as *skipped*, not passed)
// when the machine cannot create a window at all.
//
// NOMINMAX before <windows.h>: without it `max` becomes a macro and V8's headers stop compiling,
// which reads like a V8 error and is not one.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <imm.h>

#include <node.h>
#include <node_api.h>
#include <uv.h>
#include <v8.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "renderer.h"

// core.cpp: the retained tree and the op stream, registered as the linked binding `ui-native`.
napi_value UiNativeInit(napi_env env, napi_value exports);

namespace {

struct App {
  HWND window = nullptr;
  int width = 800;
  int height = 600;
  bool self_test = false;
  bool tracking_leave = false;
  unsigned frames = 0;
  unsigned clicks = 0;
  std::vector<DrawCommand> display;
  std::unique_ptr<Renderer> renderer;
  std::string locale = "en-US";

  // The JavaScript side, owned for the life of the environment.
  v8::Isolate* isolate = nullptr;
  v8::Global<v8::Function> frame_fn;
  v8::Global<v8::Function> pointer_fn;
  v8::Global<v8::Function> locale_fn;
  v8::Global<v8::Function> key_fn;
  v8::Global<v8::Function> ime_fn;
  v8::Global<v8::Context> context;
};

App g_app;

// Enters the isolate, which is what the host must do between pumps: the window's thread and the
// runtime's thread are the same one, but the isolate is only ours while we hold the lock.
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

std::wstring Widen(const v8::Local<v8::String>& value, v8::Isolate* isolate) {
  v8::String::Utf8Value utf8(isolate, value);
  if (*utf8 == nullptr) {
    return {};
  }
  const int length = MultiByteToWideChar(CP_UTF8, 0, *utf8, -1, nullptr, 0);
  if (length <= 1) {
    return {};
  }
  std::wstring result(static_cast<size_t>(length - 1), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, *utf8, -1, &result[0], length);
  return result;
}

double Property(v8::Local<v8::Context> context, v8::Isolate* isolate, v8::Local<v8::Object> object,
                const char* name) {
  v8::Local<v8::Value> value;
  if (!object->Get(context, v8::String::NewFromUtf8(isolate, name).ToLocalChecked())
           .ToLocal(&value) ||
      !value->IsNumber()) {
    return 0.0;
  }
  return value.As<v8::Number>()->Value();
}

// Calls `__gui_frame(width, height)`. A null return means the frame is unchanged.
bool RefreshDisplay() {
  if (g_app.frame_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[2] = {v8::Integer::New(g_app.isolate, g_app.width),
                                  v8::Integer::New(g_app.isolate, g_app.height)};
  v8::Local<v8::Value> result;
  if (!g_app.frame_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 2, argv)
           .ToLocal(&result) ||
      !result->IsArray()) {
    return false;
  }

  v8::Local<v8::Array> boxes = result.As<v8::Array>();
  std::vector<DrawCommand> display;
  display.reserve(boxes->Length());
  for (uint32_t i = 0; i < boxes->Length(); ++i) {
    v8::Local<v8::Value> entry;
    if (!boxes->Get(context, i).ToLocal(&entry) || !entry->IsObject()) {
      continue;
    }
    v8::Local<v8::Object> box = entry.As<v8::Object>();
    DrawCommand command;
    const double x = Property(context, g_app.isolate, box, "x");
    const double y = Property(context, g_app.isolate, box, "y");
    const double w = Property(context, g_app.isolate, box, "width");
    const double h = Property(context, g_app.isolate, box, "height");
    command.box = {static_cast<LONG>(x), static_cast<LONG>(y), static_cast<LONG>(x + w),
                   static_cast<LONG>(y + h)};
    command.argb = static_cast<uint32_t>(Property(context, g_app.isolate, box, "color"));
    v8::Local<v8::Value> focused;
    if (box->Get(context, v8::String::NewFromUtf8Literal(g_app.isolate, "focused")).ToLocal(&focused) &&
        focused->IsBoolean()) {
      command.focused = focused.As<v8::Boolean>()->Value();
    }

    v8::Local<v8::Value> clip;
    if (box->Get(context, v8::String::NewFromUtf8Literal(g_app.isolate, "clip")).ToLocal(&clip) &&
        clip->IsObject()) {
      v8::Local<v8::Object> region = clip.As<v8::Object>();
      const double left = Property(context, g_app.isolate, region, "x");
      const double top = Property(context, g_app.isolate, region, "y");
      command.clip = {static_cast<LONG>(left), static_cast<LONG>(top),
                      static_cast<LONG>(left + Property(context, g_app.isolate, region, "width")),
                      static_cast<LONG>(top + Property(context, g_app.isolate, region, "height"))};
      command.has_clip = true;
    }

    v8::Local<v8::Value> lines;
    if (box->Get(context, v8::String::NewFromUtf8Literal(g_app.isolate, "lines")).ToLocal(&lines) &&
        lines->IsArray()) {
      v8::Local<v8::Array> array = lines.As<v8::Array>();
      command.fills = false;
      for (uint32_t line = 0; line < array->Length(); ++line) {
        v8::Local<v8::Value> text;
        if (array->Get(context, line).ToLocal(&text) && text->IsString()) {
          command.lines.push_back(Widen(text.As<v8::String>(), g_app.isolate));
        }
      }
    }
    display.push_back(std::move(command));
  }
  g_app.display = std::move(display);
  g_app.frames += 1;

  if (!g_app.locale_fn.IsEmpty()) {
    v8::Local<v8::Value> value;
    if (g_app.locale_fn.Get(g_app.isolate)
            ->Call(context, context->Global(), 0, nullptr)
            .ToLocal(&value) &&
        value->IsString()) {
      v8::String::Utf8Value utf8(g_app.isolate, value.As<v8::String>());
      if (*utf8 != nullptr) {
        g_app.locale = *utf8;
      }
    }
  }
  return true;
}

// `__gui_pointer(type, x, y)` -> whether the application handled it (a click, not a move).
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

// Only the keys a framework needs: Tab for focus order, Enter/Space for activation, Escape and the
// arrows for the usual shortcuts. Everything else is left to the host.
const char* KeyName(WPARAM key) {
  switch (key) {
    case VK_TAB:
      return "Tab";
    case VK_RETURN:
      return "Enter";
    case VK_SPACE:
      return "Space";
    case VK_ESCAPE:
      return "Escape";
    case VK_UP:
      return "ArrowUp";
    case VK_DOWN:
      return "ArrowDown";
    case VK_LEFT:
      return "ArrowLeft";
    case VK_RIGHT:
      return "ArrowRight";
    default:
      return nullptr;
  }
}

// `__gui_key(name, shift)` -> whether anything changed and a repaint is due.
bool DeliverKey(const char* name, bool shift) {
  if (g_app.key_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[2] = {v8::String::NewFromUtf8(g_app.isolate, name).ToLocalChecked(),
                                  v8::Boolean::New(g_app.isolate, shift)};
  v8::Local<v8::Value> result;
  if (!g_app.key_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 2, argv)
           .ToLocal(&result)) {
    return false;
  }
  return result->IsBoolean() && result.As<v8::Boolean>()->Value();
}

std::string Utf8FromWide(const wchar_t* data, int length) {
  if (length <= 0) {
    return {};
  }
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, data, length, nullptr, 0, nullptr, nullptr);
  std::string result(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, data, length, &result[0], bytes, nullptr, nullptr);
  return result;
}

// `__gui_ime(type, text, cursor)` -> whether the focused node handled that step.
bool DeliverIme(const char* type, const std::string& text, int cursor) {
  if (g_app.ime_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[3] = {v8::String::NewFromUtf8(g_app.isolate, type).ToLocalChecked(),
                                  v8::String::NewFromUtf8(g_app.isolate, text.c_str()).ToLocalChecked(),
                                  v8::Integer::New(g_app.isolate, cursor)};
  v8::Local<v8::Value> result;
  if (!g_app.ime_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 3, argv)
           .ToLocal(&result)) {
    return false;
  }
  return result->IsBoolean() && result.As<v8::Boolean>()->Value();
}

// `__gui_pointer('wheel', x, y, delta)` -> whether a scroll container consumed it.
bool DeliverWheel(int x, int y, int delta) {
  if (g_app.pointer_fn.IsEmpty()) {
    return false;
  }
  IsolateScope scope(g_app.isolate);
  v8::Local<v8::Context> context = g_app.context.Get(g_app.isolate);
  v8::Local<v8::Value> argv[4] = {
      v8::String::NewFromUtf8(g_app.isolate, "wheel").ToLocalChecked(),
      v8::Integer::New(g_app.isolate, x), v8::Integer::New(g_app.isolate, y),
      v8::Integer::New(g_app.isolate, delta)};
  v8::Local<v8::Value> result;
  if (!g_app.pointer_fn.Get(g_app.isolate)
           ->Call(context, context->Global(), 4, argv)
           .ToLocal(&result)) {
    return false;
  }
  return result->IsBoolean() && result.As<v8::Boolean>()->Value();
}

void Repaint(HWND window) {
  if (g_app.renderer == nullptr) {
    return;
  }
  g_app.renderer->Resize(g_app.width, g_app.height);
  g_app.renderer->Draw(g_app.display, g_app.locale);
  InvalidateRect(window, nullptr, FALSE);
}

void PaintBuffered(HWND window) {
  PAINTSTRUCT paint_struct;
  HDC dc = BeginPaint(window, &paint_struct);
  if (dc != nullptr && g_app.renderer != nullptr) {
    g_app.renderer->Present(dc);
    EndPaint(window, &paint_struct);
  }
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case WM_MOUSEMOVE: {
      // A hidden window has no cursor over it, so leave-tracking would post WM_MOUSELEAVE
      // immediately and undo the hover the self-test just set. The self-test drives the pointer
      // itself; only a visible window needs the real tracking.
      if (!g_app.self_test && !g_app.tracking_leave) {
        TRACKMOUSEEVENT track{sizeof(TRACKMOUSEEVENT), TME_LEAVE, window, 0};
        g_app.tracking_leave = TrackMouseEvent(&track) != FALSE;
      }
      DeliverPointer("move", GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    }
    case WM_MOUSELEAVE: {
      g_app.tracking_leave = false;
      DeliverPointer("move", -1, -1);
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    }
    case WM_LBUTTONDOWN:
      DeliverPointer("down", GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam));
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    case WM_MOUSEWHEEL: {
      // WM_MOUSEWHEEL reports the cursor in screen coordinates, unlike the button messages.
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      ScreenToClient(window, &point);
      const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
      if (DeliverWheel(point.x, point.y, delta)) {
        if (RefreshDisplay()) {
          Repaint(window);
        }
      }
      return 0;
    }
    case WM_IME_STARTCOMPOSITION:
      DeliverIme("start", "", 0);
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    case WM_IME_ENDCOMPOSITION:
      DeliverIme("end", "", 0);
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    case WM_IME_COMPOSITION: {
      // The composition is UTF-16 from the input context; the framework works in UTF-8. GCS_CURSORPOS
      // is a byte offset into that string, so it takes two bytes per UTF-16 code unit.
      HIMC context = ImmGetContext(window);
      if (context == nullptr) {
        return 0;
      }
      if (lparam & GCS_RESULTSTR) {
        const int bytes = ImmGetCompositionStringW(context, GCS_RESULTSTR, nullptr, 0);
        std::vector<wchar_t> text(static_cast<size_t>(bytes) / sizeof(wchar_t) + 1, L'\0');
        ImmGetCompositionStringW(context, GCS_RESULTSTR, text.data(), bytes);
        DeliverIme("commit", Utf8FromWide(text.data(), bytes / static_cast<int>(sizeof(wchar_t))), 0);
      }
      if (lparam & GCS_COMPSTR) {
        const int bytes = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
        std::vector<wchar_t> text(static_cast<size_t>(bytes) / sizeof(wchar_t) + 1, L'\0');
        ImmGetCompositionStringW(context, GCS_COMPSTR, text.data(), bytes);
        const int cursor = ImmGetCompositionStringW(context, GCS_CURSORPOS, nullptr, 0);
        DeliverIme("update", Utf8FromWide(text.data(), bytes / static_cast<int>(sizeof(wchar_t))),
                   cursor / static_cast<int>(sizeof(wchar_t)));
      }
      ImmReleaseContext(window, context);
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    }
    case WM_KEYDOWN: {
      const char* name = KeyName(wparam);
      if (name != nullptr) {
        DeliverKey(name, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        if (RefreshDisplay()) {
          Repaint(window);
        }
      }
      return 0;
    }
    case WM_LBUTTONUP:
      if (DeliverPointer("up", GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam))) {
        g_app.clicks += 1;
      }
      if (RefreshDisplay()) {
        Repaint(window);
      }
      return 0;
    case WM_SIZE:
      g_app.width = LOWORD(lparam);
      g_app.height = HIWORD(lparam);
      if (g_app.renderer != nullptr) {
        g_app.renderer->Resize(g_app.width, g_app.height);
      }
      InvalidateRect(window, nullptr, FALSE);
      return 0;
    case WM_PAINT:
      PaintBuffered(window);
      return 0;
    case WM_PRINTCLIENT:
      // What PrintWindow asks for, and what any screenshot tool needs: the window can draw itself
      // into a DC it did not create. Also what makes the self-test's pixel readback honest.
      if (g_app.renderer != nullptr) {
        g_app.renderer->Present(reinterpret_cast<HDC>(wparam));
      }
      return 0;
    case WM_ERASEBKGND:
      return 1;
    case WM_DESTROY:
      PostQuitMessage(0);
      return 0;
    default:
      return DefWindowProc(window, message, wparam, lparam);
  }
}

HWND CreateAppWindow(bool visible) {
  (void)visible;
  WNDCLASSW window_class{};
  window_class.style = CS_HREDRAW | CS_VREDRAW;
  window_class.lpfnWndProc = WindowProc;
  window_class.hInstance = GetModuleHandle(nullptr);
  window_class.hCursor = LoadCursor(nullptr, IDC_ARROW);
  window_class.lpszClassName = L"vcpkg_port_node_gui";
  if (RegisterClassW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return nullptr;
  }
  RECT rect{0, 0, g_app.width, g_app.height};
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  return CreateWindowExW(0, window_class.lpszClassName, L"vcpkg-port-node: framework demo",
                         WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left,
                         rect.bottom - rect.top, nullptr, nullptr, window_class.hInstance, nullptr);
}

int RunSelfTest();

// Pumps the message queue once and refreshes the frame if the application produced a new one.
void PumpMessages(HWND window, bool* running) {
  MSG message;
  while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
    if (message.message == WM_QUIT) {
      *running = false;
      return;
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  if (RefreshDisplay()) {
    Repaint(window);
  }
}

}  // namespace

// --- the host ------------------------------------------------------------------------------------
//
// The same shape as cases/gui/main.cpp: the host owns the loop, the runtime is pumped once per frame.
// What is different is only who consumes the frame - here it is a window, not a test.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argv == nullptr || argc < 2) {
    MessageBoxW(nullptr, L"usage: gui_window.exe <window-app.js> [--self-test]",
                L"vcpkg-port-node", MB_OK);
    return 2;
  }
  for (int i = 2; i < argc; ++i) {
    if (wcscmp(argv[i], L"--self-test") == 0) {
      g_app.self_test = true;
    }
  }

  char script[MAX_PATH * 4] = {0};
  WideCharToMultiByte(CP_UTF8, 0, argv[1], -1, script, sizeof(script), nullptr, nullptr);

  std::vector<std::string> args = {std::string("gui_window"), std::string(script)};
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
  uv_loop_t* loop = reinterpret_cast<uv_loop_t*>(setup->event_loop());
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
    g_app.locale_fn = take("__gui_locale");
    g_app.key_fn = take("__gui_key");
    g_app.ime_fn = take("__gui_ime");
  }

  if (g_app.self_test) {
    const int result = RunSelfTest();
    g_app.context.Reset();
    g_app.frame_fn.Reset();
    g_app.pointer_fn.Reset();
    g_app.locale_fn.Reset();
    g_app.key_fn.Reset();
    g_app.ime_fn.Reset();
    node::Stop(setup->env());
    setup.reset();
    v8::V8::Dispose();
    v8::V8::DisposePlatform();
    platform.reset();
    node::TearDownOncePerProcess();
    return result;
  }

  HWND window = CreateAppWindow(true);
  if (window == nullptr) {
    std::fprintf(stderr, "gui: CreateWindowEx failed (%lu)\n", GetLastError());
    return 2;
  }
#ifdef GUI_WITH_SKIA
  g_app.renderer = CreateSkiaRenderer();
#else
  g_app.renderer = CreateGdiRenderer();
#endif
  g_app.renderer->Resize(g_app.width, g_app.height);
  ShowWindow(window, SW_SHOW);
  UpdateWindow(window);

  bool running = true;
  while (running) {
    PumpMessages(window, &running);
    if (!running) {
      break;
    }
    // The frame clock: one pump per iteration, then a repaint if the application produced a frame.
    // A real host would wait on the message queue with uv_backend_timeout as its cap; a millisecond
    // here keeps the demo responsive without spinning.
    uv_run(loop, UV_RUN_NOWAIT);
    platform->DrainTasks(isolate);
    Sleep(1);
  }

  g_app.renderer.reset();
  g_app.context.Reset();
  g_app.frame_fn.Reset();
  g_app.pointer_fn.Reset();
  g_app.locale_fn.Reset();
  node::Stop(setup->env());
  setup.reset();
  v8::V8::Dispose();
  v8::V8::DisposePlatform();
  platform.reset();
  node::TearDownOncePerProcess();
  return 0;
}

namespace {

// Paints into a memory DC and reads a pixel: the only way to assert drawing without a screen.
int RunSelfTest() {
  HWND window = CreateAppWindow(false);
  if (window == nullptr) {
    std::printf("gui: window self-test unavailable (CreateWindowEx failed, error %lu)\n",
                GetLastError());
    return 2;
  }
#ifdef GUI_WITH_SKIA
  g_app.renderer = CreateSkiaRenderer();
  const char* backend = "skia";
#else
  g_app.renderer = CreateGdiRenderer();
  const char* backend = "gdi";
#endif
  g_app.renderer->Resize(g_app.width, g_app.height);

  HDC screen = GetDC(window);
  HDC memory = CreateCompatibleDC(screen);
  HBITMAP bitmap = CreateCompatibleBitmap(screen, g_app.width, g_app.height);
  HGDIOBJ previous = SelectObject(memory, bitmap);

  // The counter is the only 120x40 box near the top; its centre is a stable sample point.
  const int x = 136;
  const int y = 30;
  auto sample = [&]() {
    g_app.renderer->Draw(g_app.display, g_app.locale);
    g_app.renderer->Present(memory);
    return GetPixel(memory, x, y);
  };
  auto pump = [&]() {
    bool running = true;
    PumpMessages(window, &running);
    for (int i = 0; i < 2; ++i) {
      RefreshDisplay();
    }
  };

  pump();
  if (g_app.display.empty()) {
    std::printf("gui: window self-test produced no display list\n");
    return 1;
  }
  const COLORREF idle = sample();

  PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
  pump();
  const COLORREF hovered = sample();

  PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
  pump();
  const COLORREF pressed = sample();

  PostMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
  pump();
  // The pointer is still over the button, so it still paints its hover colour: move it away before
  // reading the colour the *state* change produced.
  PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(400, 400));
  pump();
  const COLORREF clicked = sample();

  SelectObject(memory, previous);
  DeleteObject(bitmap);
  DeleteDC(memory);
  ReleaseDC(window, screen);
  DestroyWindow(window);

  // The demo's colours, in the order the pointer produces them.
  const COLORREF want_idle = RGB(0x30, 0x60, 0xff);
  const COLORREF want_hover = RGB(0x4a, 0x7b, 0xff);
  const COLORREF want_press = RGB(0x2a, 0x4f, 0xd0);
  const COLORREF want_clicked = RGB(0x40, 0xa0, 0x60);
  if (idle != want_idle) {
    std::printf("gui: window self-test painted 0x%06lx idle, expected 0x%06lx\n", idle, want_idle);
    return 1;
  }
  if (hovered != want_hover) {
    std::printf("gui: window self-test painted 0x%06lx on hover, expected 0x%06lx\n", hovered,
                want_hover);
    return 1;
  }
  if (pressed != want_press) {
    std::printf("gui: window self-test painted 0x%06lx while pressed, expected 0x%06lx\n", pressed,
                want_press);
    return 1;
  }
  if (clicked != want_clicked) {
    std::printf("gui: window self-test painted 0x%06lx after the click, expected 0x%06lx\n", clicked,
                want_clicked);
    return 1;
  }
  if (g_app.clicks != 1) {
    std::printf("gui: window self-test delivered %u clicks, expected 1\n", g_app.clicks);
    return 1;
  }
  std::printf(
      "gui: window self-test [%s] painted %u frames, idle 0x%06lx -> hover 0x%06lx -> press "
      "0x%06lx -> click 0x%06lx\n",
      backend, g_app.frames, idle, hovered, pressed, clicked);
  return 0;
}

}  // namespace
