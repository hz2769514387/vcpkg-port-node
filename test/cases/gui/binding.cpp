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
//
// The tree is *state*, not a value computed per call: a UI framework keeps its node tree in C++ and
// lets JavaScript mutate it, so that a frame is "apply what changed, lay out, draw". `setWidth` and
// `reset` exist so `cases/gui` can prove a mutation survives to the next frame - a framework that
// rebuilt the tree per call would pass a smoke test and fail every real application.
//
// The state belongs to the *environment*, not to the process. N-API has the mechanism for exactly
// that: instance data, with a finalizer that runs when the environment goes away. A process global
// would work until the first reload, at which point a fresh environment would inherit the previous
// one's tree - which is why `gui.reload` runs two environments and asserts the second one starts
// from the default.
#include <node_api.h>
#include <yoga/YGNode.h>
#include <yoga/YGNodeLayout.h>
#include <yoga/YGNodeStyle.h>

#include <cstring>

namespace {

struct Box {
  const char* id;
  YGNodeRef node;
};

struct Tree {
  YGNodeRef row = nullptr;
  bool ready = false;
  Box boxes[3]{};
};

// The layout the case asserts on: 800x600, padding 10, gap 8, header 120x40, sidebar 100x60.
// body takes what is left (flex 1) at 100% height - 544x580 at the default size.
void Build(Tree& tree) {
  tree.row = YGNodeNew();
  YGNodeStyleSetFlexDirection(tree.row, YGFlexDirectionRow);
  YGNodeStyleSetPadding(tree.row, YGEdgeAll, 10);
  YGNodeStyleSetGap(tree.row, YGGutterAll, 8);

  YGNodeRef header = YGNodeNew();
  YGNodeStyleSetWidth(header, 120);
  YGNodeStyleSetHeight(header, 40);

  YGNodeRef body = YGNodeNew();
  YGNodeStyleSetFlexGrow(body, 1);
  YGNodeStyleSetHeightPercent(body, 100);

  YGNodeRef sidebar = YGNodeNew();
  YGNodeStyleSetWidth(sidebar, 100);
  YGNodeStyleSetHeight(sidebar, 60);

  YGNodeInsertChild(tree.row, header, 0);
  YGNodeInsertChild(tree.row, body, 1);
  YGNodeInsertChild(tree.row, sidebar, 2);

  tree.boxes[0] = {"header", header};
  tree.boxes[1] = {"body", body};
  tree.boxes[2] = {"sidebar", sidebar};
}

void Reset(Tree& tree) {
  if (tree.ready) {
    YGNodeFreeRecursive(tree.row);
    tree.row = nullptr;
  }
  Build(tree);
  tree.ready = true;
}

// The finalizer N-API runs when this environment is torn down.
void FreeTree(napi_env, void* data, void*) {
  Tree* tree = static_cast<Tree*>(data);
  if (tree->ready) {
    YGNodeFreeRecursive(tree->row);
  }
  delete tree;
}

Tree* GetTree(napi_env env) {
  void* data = nullptr;
  if (napi_get_instance_data(env, &data) != napi_ok) {
    return nullptr;
  }
  return static_cast<Tree*>(data);
}

YGNodeRef Find(const Tree& tree, const char* id) {
  for (const Box& box : tree.boxes) {
    if (std::strcmp(box.id, id) == 0) {
      return box.node;
    }
  }
  return nullptr;
}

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
// One call per frame, one array back. A framework that crossed the boundary once per property would
// pay the cost N times; the shape here is the one to copy.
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
  Tree* tree = GetTree(env);
  if (tree == nullptr) {
    napi_throw_error(env, nullptr, "no layout tree for this environment");
    return nullptr;
  }

  YGNodeStyleSetWidth(tree->row, static_cast<float>(width));
  YGNodeStyleSetHeight(tree->row, static_cast<float>(height));
  YGNodeCalculateLayout(tree->row, static_cast<float>(width), static_cast<float>(height),
                        YGDirectionLTR);

  napi_value result;
  napi_create_array_with_length(env, 3, &result);
  for (uint32_t i = 0; i < 3; ++i) {
    napi_value box;
    napi_create_object(env, &box);
    napi_value id;
    napi_create_string_utf8(env, tree->boxes[i].id, NAPI_AUTO_LENGTH, &id);
    napi_set_named_property(env, box, "id", id);
    SetNumber(env, box, "x", YGNodeLayoutGetLeft(tree->boxes[i].node));
    SetNumber(env, box, "y", YGNodeLayoutGetTop(tree->boxes[i].node));
    SetNumber(env, box, "width", YGNodeLayoutGetWidth(tree->boxes[i].node));
    SetNumber(env, box, "height", YGNodeLayoutGetHeight(tree->boxes[i].node));
    napi_set_element(env, result, i, box);
  }
  return result;
}

// ui.setWidth('header', 200) - what a component's prop update turns into. Applied at the next layout
// pass, not immediately, which is what "the frame owns the layout" means.
napi_value SetWidth(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Tree* tree = GetTree(env);
  if (tree == nullptr) {
    napi_throw_error(env, nullptr, "no layout tree for this environment");
    return nullptr;
  }
  if (argc < 2) {
    napi_throw_type_error(env, nullptr, "setWidth(id, width)");
    return nullptr;
  }
  char id[32] = {0};
  size_t id_length = 0;
  napi_get_value_string_utf8(env, argv[0], id, sizeof(id) - 1, &id_length);
  double width = 0;
  napi_get_value_double(env, argv[1], &width);

  YGNodeRef node = Find(*tree, id);
  if (node == nullptr) {
    napi_throw_range_error(env, nullptr, id);
    return nullptr;
  }
  YGNodeStyleSetWidth(node, static_cast<float>(width));
  return nullptr;
}

// ui.reset() - back to the default tree, so a script does not depend on what ran before it.
napi_value ResetTree(napi_env env, napi_callback_info) {
  Tree* tree = GetTree(env);
  if (tree != nullptr) {
    Reset(*tree);
  }
  return nullptr;
}

napi_value Init(napi_env env, napi_value exports) {
  // The whole of this environment's framework state, with its own lifetime.
  Tree* tree = new Tree();
  Reset(*tree);
  napi_set_instance_data(env, tree, FreeTree, nullptr);

  napi_value layout;
  napi_create_function(env, "layout", NAPI_AUTO_LENGTH, Layout, nullptr, &layout);
  napi_set_named_property(env, exports, "layout", layout);

  napi_value set_width;
  napi_create_function(env, "setWidth", NAPI_AUTO_LENGTH, SetWidth, nullptr, &set_width);
  napi_set_named_property(env, exports, "setWidth", set_width);

  napi_value reset;
  napi_create_function(env, "reset", NAPI_AUTO_LENGTH, ResetTree, nullptr, &reset);
  napi_set_named_property(env, exports, "reset", reset);

  napi_value api;
  napi_create_int32(env, 2, &api);
  napi_set_named_property(env, exports, "api", api);
  return exports;
}

}  // namespace

// Referenced from main.cpp, which registers this with AddLinkedBinding before any script runs.
napi_value UiNativeInit(napi_env env, napi_value exports) { return Init(env, exports); }
