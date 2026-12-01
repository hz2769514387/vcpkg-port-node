// A GUI host: the window's frame clock drives the runtime, the layout engine and the drawing.
//
// This is the shape a UI toolkit uses when it embeds Node.js, and it is the only shape that keeps
// one clock for the whole process:
//
//   * the host owns the main thread and its loop. It never calls `node::SpinEventLoop`, which would
//     hand the thread to the runtime until the loop empties;
//   * once per frame it runs `uv_run(loop, UV_RUN_NOWAIT)`, so JavaScript sees timers, sockets and
//     immediates only at frame boundaries, and then `platform->DrainTasks(isolate)`, because V8's
//     microtask and worker queues are not uv's;
//   * the layout engine and the runtime live in the same process, so a frame is one call into
//     JavaScript and one call back out - no serialisation, no second copy of ICU or zlib.
//
// Three things a product must get from this file and cannot discover from the Node.js embedding
// documentation:
//
//   1. `kDisableNodeOptionsEnv` and `kNoDefaultSignalHandling`. An ambient NODE_OPTIONS must not be
//      able to change an application's runtime, and a GUI application owns its shutdown path - it
//      cannot have Node.js installing SIGINT/SIGTERM handlers behind its back.
//   2. `node::AddLinkedBinding` registers the framework's own N-API module inside the executable,
//      reachable as `process._linkedBinding('ui-native')`; the prelude below maps `require()` onto
//      it, which is what an application author writes. No node-gyp, no SDK, no rebuild.
//   3. A GUI executable is `/SUBSYSTEM:WINDOWS` and may own no console. `cases/gui` runs with one,
//      so the descriptor requirement cannot be asserted here; `docs/consumer-recipes.md` section 10
//      states it and the measurement behind it.
#include <node.h>
#include <node_api.h>
#include <uv.h>
#include <v8.h>

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

// binding.cpp: the N-API module this host publishes to its own JavaScript.
napi_value UiNativeInit(napi_env env, napi_value exports);

namespace {

constexpr unsigned kMaxIterations = 600;
constexpr unsigned kExpectedFrames = 3;

constexpr const char* kIterationGlobal = "__gui_iteration";
constexpr const char* kFramesGlobal = "__gui_frames";
constexpr const char* kDoneGlobal = "__gui_done";
constexpr const char* kErrorGlobal = "__gui_error";

v8::Local<v8::String> Name(v8::Isolate* isolate, const char* text) {
  return v8::String::NewFromUtf8(isolate, text).ToLocalChecked();
}

// Reads one of the globals the script writes back. Present so the two call sites below stay
// readable: the host reports what the script saw, and never interprets it.
bool ReadGlobal(v8::Local<v8::Context> context, v8::Isolate* isolate, const char* name,
                v8::Local<v8::Value>* out) {
  return context->Global()->Get(context, Name(isolate, name)).ToLocal(out);
}

}  // namespace

int main(int argc, char* argv[]) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <script.js>\n", argv[0]);
    return 2;
  }

  std::vector<std::string> args(argv, argv + argc);
  std::shared_ptr<node::InitializationResult> initialization =
      node::InitializeOncePerProcess(
          args, {node::ProcessInitializationFlags::kNoInitializeV8,
                 node::ProcessInitializationFlags::kNoInitializeNodeV8Platform,
                 node::ProcessInitializationFlags::kDisableNodeOptionsEnv,
                 node::ProcessInitializationFlags::kNoDefaultSignalHandling});
  for (const std::string& error : initialization->errors()) {
    std::fprintf(stderr, "gui: %s\n", error.c_str());
  }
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

  // The framework's native surface, before any application code exists.
  node::AddLinkedBinding(setup->env(), "ui-native", UiNativeInit,
                         NODE_API_DEFAULT_MODULE_API_VERSION);

  v8::Isolate* isolate = setup->isolate();
  uv_loop_t* loop = reinterpret_cast<uv_loop_t*>(setup->event_loop());
  if (loop == nullptr) {
    std::fprintf(stderr, "gui: the environment has no event loop\n");
    return 1;
  }

  int exit_code = 0;
  unsigned iterations = 0;
  bool done = false;
  int frames = 0;
  std::string script_error;
  {
    v8::Locker locker(isolate);
    v8::Isolate::Scope isolate_scope(isolate);
    v8::HandleScope handle_scope(isolate);
    v8::Local<v8::Context> context = setup->context();
    v8::Context::Scope context_scope(context);

    // The prelude a framework ships: map the module name onto the linked binding, then hand control
    // to the application's entry point. `createRequire` is what gives the application ordinary
    // `require` semantics without a main module of its own.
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
      exit_code = 1;
    }

    v8::Local<v8::String> iteration_name = Name(isolate, kIterationGlobal);
    for (; exit_code == 0 && iterations < kMaxIterations; ++iterations) {
      // Stamp the frame number where JavaScript can see it: the script asserts that exactly one
      // iteration elapsed between two of its frames, which is what "one clock" means.
      context->Global()
          ->Set(context, iteration_name, v8::Integer::NewFromUnsigned(isolate, iterations))
          .Check();

      uv_run(loop, UV_RUN_NOWAIT);
      platform->DrainTasks(isolate);

      // What a real host does between frames: wait for the next vsync, the next window message.
      // A production host waits on its message queue with `uv_backend_timeout(loop)` as the cap -
      // measured in docs/consumer-recipes.md section 10; a millisecond here keeps the case fast and
      // still gives timers a chance to fire.
      uv_sleep(1);

      v8::Local<v8::Value> value;
      if (ReadGlobal(context, isolate, kDoneGlobal, &value) && value->IsBoolean() &&
          value->BooleanValue(isolate)) {
        ++iterations;
        done = true;
        break;
      }
    }

    v8::Local<v8::Value> frames_value;
    if (ReadGlobal(context, isolate, kFramesGlobal, &frames_value) && frames_value->IsNumber()) {
      frames = frames_value->Int32Value(context).FromMaybe(0);
    }
    v8::Local<v8::Value> error_value;
    if (ReadGlobal(context, isolate, kErrorGlobal, &error_value) && error_value->IsString()) {
      v8::String::Utf8Value utf8(isolate, error_value);
      if (*utf8 != nullptr) {
        script_error = *utf8;
      }
    }
  }

  // The line ctest asserts on, plus the iteration count for the log. The count is not asserted:
  // it depends on when a 1 ms timer becomes due, and the property worth pinning down - one host
  // iteration per frame - is asserted by the script, where it is exact.
  std::printf("gui: frames %d iterations %u\n", frames, iterations);
  if (!script_error.empty()) {
    std::printf("gui: assertion failed: %s\n", script_error.c_str());
    exit_code = 1;
  }
  if (!done) {
    std::printf("gui: the script never finished within %u frames\n", kMaxIterations);
    exit_code = 1;
  }
  if (static_cast<unsigned>(frames) != kExpectedFrames) {
    std::printf("gui: expected %u frames, the script rendered %d\n", kExpectedFrames, frames);
    exit_code = 1;
  }

  node::Stop(setup->env());
  setup.reset();
  v8::V8::Dispose();
  v8::V8::DisposePlatform();
  platform.reset();
  node::TearDownOncePerProcess();
  return exit_code;
}
