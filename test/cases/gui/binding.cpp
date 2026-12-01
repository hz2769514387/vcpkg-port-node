// The framework's own native surface, compiled into the host and registered as a linked binding.
//
// A product that embeds Node.js as its UI runtime has one hard problem at this boundary: the
// application author should not need a compiler, node-gyp or an SDK to use the framework. Node.js
// answers that with linked bindings - a module that lives inside the executable and is reachable
// from JavaScript - and `node::AddLinkedBinding` is the supported way to register one (`node.h`;
// there is no `NODE_MODULE_REGISTER`).
//
// The module below is deliberately plain N-API rather than a raw V8 binding. N-API carries an ABI
// stability promise, so this file survives a Node.js upgrade without being rewritten, which is the
// whole reason a framework should own this boundary instead of handing V8 to its users.
#include <node_api.h>
#include <yoga/YGNode.h>
#include <yoga/YGNodeLayout.h>
#include <yoga/YGNodeStyle.h>

namespace {

// One box of the layout result.
struct Box {
  const char* id;
  YGNodeRef node;
};

napi_value Number(napi_env env, double value) {
  napi_value result;
  napi_create_double(env, value, &result);
  return result;
}

napi_value SetNumber(napi_env env, napi_value object, const char* key, double value) {
  napi_set_named_property(env, object, key, Number(env, value));
  return object;
}

// ui.layout(width, height) -> [{ id, x, y, width, height }, ...]
//
// One call per frame, one array back. A framework that crossed the boundary once per property
// would pay the cost N times and would need an isolate scope per property; the shape here is the
// one to copy. (`cases/gui/gui.js` calls it once per frame and asserts the numbers.)
napi_value Layout(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);

  double width = 800;
  double height = 600;
  if (argc > 0) {
    napi_get_value_double(env, argv[0], &width);
  }
  if (argc > 1) {
    napi_get_value_double(env, argv[1], &height);
  }

  // A fixed tree, so the expected numbers are arithmetic rather than a recording:
  //
  //   row     width W, height H, padding 10, gap 8, direction row
  //   header  120 x 40
  //   body    flex 1, height 100%
  //   sidebar 100 x 60
  YGNodeRef row = YGNodeNew();
  YGNodeStyleSetFlexDirection(row, YGFlexDirectionRow);
  YGNodeStyleSetPadding(row, YGEdgeAll, 10);
  YGNodeStyleSetGap(row, YGGutterAll, 8);
  YGNodeStyleSetWidth(row, static_cast<float>(width));
  YGNodeStyleSetHeight(row, static_cast<float>(height));

  YGNodeRef header = YGNodeNew();
  YGNodeStyleSetWidth(header, 120);
  YGNodeStyleSetHeight(header, 40);

  YGNodeRef body = YGNodeNew();
  YGNodeStyleSetFlexGrow(body, 1);
  YGNodeStyleSetHeightPercent(body, 100);

  YGNodeRef sidebar = YGNodeNew();
  YGNodeStyleSetWidth(sidebar, 100);
  YGNodeStyleSetHeight(sidebar, 60);

  YGNodeInsertChild(row, header, 0);
  YGNodeInsertChild(row, body, 1);
  YGNodeInsertChild(row, sidebar, 2);

  YGNodeCalculateLayout(row, static_cast<float>(width), static_cast<float>(height),
                        YGDirectionLTR);

  const Box boxes[] = {{"header", header}, {"body", body}, {"sidebar", sidebar}};
  napi_value result;
  napi_create_array_with_length(env, 3, &result);
  for (uint32_t i = 0; i < 3; ++i) {
    napi_value box;
    napi_create_object(env, &box);
    napi_value id;
    napi_create_string_utf8(env, boxes[i].id, NAPI_AUTO_LENGTH, &id);
    napi_set_named_property(env, box, "id", id);
    SetNumber(env, box, "x", YGNodeLayoutGetLeft(boxes[i].node));
    SetNumber(env, box, "y", YGNodeLayoutGetTop(boxes[i].node));
    SetNumber(env, box, "width", YGNodeLayoutGetWidth(boxes[i].node));
    SetNumber(env, box, "height", YGNodeLayoutGetHeight(boxes[i].node));
    napi_set_element(env, result, i, box);
  }

  YGNodeFreeRecursive(row);
  return result;
}

napi_value Init(napi_env env, napi_value exports) {
  napi_value layout;
  napi_create_function(env, "layout", NAPI_AUTO_LENGTH, Layout, nullptr, &layout);
  napi_set_named_property(env, exports, "layout", layout);

  napi_value api;
  napi_create_int32(env, 1, &api);
  napi_set_named_property(env, exports, "api", api);
  return exports;
}

}  // namespace

// Referenced from main.cpp, which registers this with AddLinkedBinding before any script runs.
napi_value UiNativeInit(napi_env env, napi_value exports) { return Init(env, exports); }
