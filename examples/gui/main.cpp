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
// Four things a product must get from this file and cannot discover from the Node.js embedding
// documentation:
//
//   1. `kDisableNodeOptionsEnv` and `kNoDefaultSignalHandling`. An ambient NODE_OPTIONS must not be
//      able to change an application's runtime, and a GUI application owns its shutdown path - it
//      cannot have Node.js installing SIGINT/SIGTERM handlers behind its back.
//   2. `node::AddLinkedBinding` registers the framework's own N-API module inside the executable,
//      reachable as `process._linkedBinding('ui-native')`; the prelude below maps `require()` onto
//      it, which is what an application author writes. No node-gyp, no SDK, no rebuild. The binding
//      is per *environment*, which is what makes a reload start from a clean tree.
//   3. `uv_backend_timeout` is what a host hands to its own wait. Asked inside a callback it always
//      answers 0, so the number is stamped after each pump and read by the script on the next frame.
//   4. A GUI executable is `/SUBSYSTEM:WINDOWS` and may own no console. That part is measured, not
//      described: `GUI_DESCRIPTOR_SENTINEL` closes descriptors 1 and 2 before the runtime starts and
//      opens a file, and `check_descriptors.cmake` asserts that the file catches every write until
//      the host redirects them to NUL first.
#include <node.h>
#include <node_api.h>
#include <uv.h>
#include <v8.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#include <crtdbg.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

// binding.cpp: the N-API module this host publishes to its own JavaScript.
napi_value UiNativeInit(napi_env env, napi_value exports);

namespace {

constexpr unsigned kMaxIterations = 600;
constexpr unsigned kDefaultFrames = 3;

constexpr const char* kIterationGlobal = "__gui_iteration";
constexpr const char* kFramesGlobal = "__gui_frames";
constexpr const char* kDoneGlobal = "__gui_done";
constexpr const char* kErrorGlobal = "__gui_error";
constexpr const char* kEnvGlobal = "__gui_env";

// How long the host may wait after a pump before it has to poll again - `uv_backend_timeout` is the
// answer the section 10 recipe caps with the frame budget, and it is what
// `MsgWaitForMultipleObjectsEx` takes as its timeout. Stamped into the context after every pump and
// read by the script on the next iteration: asking for it *inside* a callback always answers 0,
// because that is where libuv has work in hand, so the value only means something from the host's
// side of the boundary.
constexpr const char* kTimeoutGlobal = "__gui_timeout";

v8::Local<v8::String> Name(v8::Isolate* isolate, const char* text) {
  return v8::String::NewFromUtf8(isolate, text).ToLocalChecked();
}

// Reads one of the globals the script writes back. Present so the call sites below stay readable:
// the host reports what the script saw, and never interprets it.
bool ReadGlobal(v8::Local<v8::Context> context, v8::Isolate* isolate, const char* name,
                v8::Local<v8::Value>* out) {
  return context->Global()->Get(context, Name(isolate, name)).ToLocal(out);
}

// --- the descriptor arrangement ---------------------------------------------------------------
//
// A GUI executable is /SUBSYSTEM:WINDOWS and may own no console, so descriptors 1 and 2 can be
// closed when the runtime starts. The section 10 recipe says to give them a definite sink first; the
// difference is exactly what this mode measures, because it cannot be observed in a process with a
// console attached:
//
//   GUI_DESCRIPTOR_SENTINEL=<path>            close 1 and 2, then open <path> - which takes
//                                             descriptor 1, so every write lands in that file
//   GUI_DESCRIPTOR_SENTINEL=<path> + REDIRECT point 1 and 2 at NUL first, which is the fix
//
// REDIRECT counts only when it has a value: `cmake -E env VAR=` keeps VAR as an empty string on
// Linux and drops it on Windows, so a presence test made the two runs identical on one platform and
// different on the other - which is how this case first failed, on the Linux leg only.
//
// Both runs are expected to exit 0 and finish their frames. Only the file differs, and the driver
// in `check_descriptors.cmake` is what asserts that.
constexpr const char* kSentinelEnv = "GUI_DESCRIPTOR_SENTINEL";
constexpr const char* kRedirectEnv = "GUI_DESCRIPTOR_REDIRECT";

#ifdef _WIN32
// A Debug process has to be told not to stop at its own assertion dialog. With descriptors 1 and 2
// closed the CRT's report file has nowhere to go, and the default report mode for an assertion is a
// modal box - which on a headless runner is not a dialog, it is a hang. Measured: gui.descriptor
// timed out at 180 s on the windows-static Debug leg and nowhere else, because only the debug CRT
// shows the box.
void SilentInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {}

void SilenceCrtReports() {
  _set_invalid_parameter_handler(&SilentInvalidParameter);
  _CrtSetReportMode(_CRT_ASSERT, _CRTDBG_MODE_DEBUG);
  _CrtSetReportMode(_CRT_ERROR, _CRTDBG_MODE_DEBUG);
  _CrtSetReportMode(_CRT_WARN, _CRTDBG_MODE_DEBUG);
}
#endif

void ApplyDescriptorArrangement() {
  const char* sentinel = std::getenv(kSentinelEnv);
  if (sentinel == nullptr) {
    return;
  }
#ifdef _WIN32
  SilenceCrtReports();
#endif
#ifdef _WIN32
  _close(1);
  _close(2);
  const char* redirect = std::getenv(kRedirectEnv);
  if (redirect != nullptr && redirect[0] != '\0') {
    std::freopen("NUL", "w", stdout);
    std::freopen("NUL", "w", stderr);
  }
  // With 1 closed, this open() gets it - that is the trap, not a deliberate choice.
  const int fd = _open(sentinel, _O_CREAT | _O_TRUNC | _O_WRONLY | _O_BINARY, 0644);
  (void)fd;
#else
  close(1);
  close(2);
  const char* redirect = std::getenv(kRedirectEnv);
  if (redirect != nullptr && redirect[0] != '\0') {
    std::freopen("/dev/null", "w", stdout);
    std::freopen("/dev/null", "w", stderr);
  }
  const int fd = open(sentinel, O_CREAT | O_TRUNC | O_WRONLY, 0644);
  (void)fd;
#endif
}

// One environment, from creation to teardown. `index` is what the script sees as `__gui_env`, so a
// reload case can tell the second environment from the first.
int RunEnvironment(unsigned index, unsigned expected_frames,
                   const std::shared_ptr<node::InitializationResult>& initialization,
                   node::MultiIsolatePlatform* platform) {
  std::vector<std::string> errors;
  std::unique_ptr<node::CommonEnvironmentSetup> setup = node::CommonEnvironmentSetup::Create(
      platform, &errors, initialization->args(), initialization->exec_args());
  if (!setup) {
    for (const std::string& error : errors) {
      std::fprintf(stderr, "gui: %s\n", error.c_str());
    }
    return 1;
  }

  // The framework's native surface, before any application code exists. Per environment: N-API
  // instance data means the second environment starts from its own tree, not the first one's.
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

    context->Global()
        ->Set(context, Name(isolate, kEnvGlobal), v8::Integer::NewFromUnsigned(isolate, index))
        .Check();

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

      // What the host would hand to its own wait, before it waits: 0 poll again, > 0 the next timer
      // is due in that many milliseconds.
      context->Global()
          ->Set(context, Name(isolate, kTimeoutGlobal),
                v8::Integer::New(isolate, uv_backend_timeout(loop)))
          .Check();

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
  std::printf("gui: env %u frames %d iterations %u\n", index, frames, iterations);
  if (!script_error.empty()) {
    std::printf("gui: assertion failed: %s\n", script_error.c_str());
    exit_code = 1;
  }
  if (!done) {
    std::printf("gui: the script never finished within %u frames\n", kMaxIterations);
    exit_code = 1;
  }
  if (expected_frames != 0 && static_cast<unsigned>(frames) != expected_frames) {
    std::printf("gui: expected %u frames in env %u, the script rendered %d\n", expected_frames,
                index, frames);
    exit_code = 1;
  }

  node::Stop(setup->env());
  setup.reset();
  return exit_code;
}

}  // namespace

int main(int argc, char* argv[]) {
  // Before anything is written: the case measures what happens to writes when there is no console.
  ApplyDescriptorArrangement();
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <script.js> [expected frames] [environments]\n", argv[0]);
    return 2;
  }

  // A case may render more frames than the shape needs, so the third argument is the count to expect
  // and 0 means "any count, as long as it finished". The fourth is how many environments to run in
  // sequence - two is a reload. Both optional, defaulting to the shape's three and one.
  unsigned expected_frames = kDefaultFrames;
  if (argc > 2) {
    const long parsed = std::strtol(argv[2], nullptr, 10);
    if (parsed >= 0) {
      expected_frames = static_cast<unsigned>(parsed);
    }
  }
  unsigned environments = 1;
  if (argc > 3) {
    const long parsed = std::strtol(argv[3], nullptr, 10);
    if (parsed > 0) {
      environments = static_cast<unsigned>(parsed);
    }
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

  int exit_code = 0;
  for (unsigned index = 0; index < environments && exit_code == 0; ++index) {
    exit_code = RunEnvironment(index, expected_frames, initialization, platform.get());
  }

  v8::V8::Dispose();
  v8::V8::DisposePlatform();
  platform.reset();
  node::TearDownOncePerProcess();
  return exit_code;
}
