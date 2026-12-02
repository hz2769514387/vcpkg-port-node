// The framework core: a retained node tree in C++, driven from JavaScript by a binary op stream.
//
// `cases/gui` proves the *host* shape - one main thread, one frame clock, a layout engine and the
// runtime in one process. This file is the layer a product builds on top of it, and it is the part
// the earlier design notes call the real asset: the boundary.
//
// Three decisions, each of them load-bearing:
//
//   1. JavaScript talks to native in **operations**, not properties. A frame is one call carrying
//      a buffer of ops (`ui.apply(bytes)`), so a hundred style changes cost one boundary crossing
//      rather than a hundred. The encoding is deliberately small and fixed-width; `framework.js`
//      writes it, this file reads it, and `op` is the ABI between them.
//   2. Every node is addressed by a **handle** (u32), never a pointer. Handles are what JavaScript
//      holds, and an unknown handle is an error rather than a crash.
//   3. The tree is **retained**: a prop change is applied to the node that already exists, so the
//      next layout pass is incremental in the only sense that matters here - the nodes nobody
//      touched keep their identity, and `ui.stats()` says how many ops the frame cost.
//
// Node state lives in the environment's instance data, so a reload starts from an empty tree.
#include <node_api.h>
#include <yoga/YGNode.h>
#include <yoga/YGNodeLayout.h>
#include <yoga/YGNodeStyle.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

// --- the wire format ---------------------------------------------------------------------------
//
//   u8 op, then fixed-width fields, little endian. Strings are u16 length + bytes.
//
//   1 CREATE  id:u32 tag:u8
//   2 DELETE  id:u32
//   3 APPEND  parent:u32 child:u32
//   4 INSERT  parent:u32 index:u16 child:u32
//   5 REMOVE  parent:u32 child:u32
//   6 PROP    id:u32 prop:u8 value:f32
//   7 TEXT    id:u32 length:u16 bytes
//   8 COLOR   id:u32 value:u32   (0xAARRGGBB)
enum Op : uint8_t {
  kCreate = 1,
  kDelete = 2,
  kAppend = 3,
  kInsert = 4,
  kRemove = 5,
  kProp = 6,
  kText = 7,
  kSetColor = 8,
};

// Props are interned by id, not by name: a name lookup per property per frame is exactly the cost
// the op stream exists to remove.
enum Prop : uint8_t {
  kWidth = 1,
  kHeight = 2,
  kFlexGrow = 3,
  kPadding = 4,
  kGap = 5,
  kColor = 6,
  kDirection = 7,
  kMaxLines = 8,
  kScrollY = 9,
  kClip = 10,
  kMinHeight = 11,
};

// The COLOR op carries which colour it sets: the base one, the one for a pointer over the node, or
// the one for a node held down. Three colours, one op, u32 throughout - a float32 property rounded
// 0xFF40A060 to 0xFF40A000 and that is not a colour anyone chose.
enum ColourSlot : uint8_t {
  kColourBase = 0,
  kColourHover = 1,
  kColourPress = 2,
  kColourFocus = 3,
};

struct Reader {
  const uint8_t* data;
  size_t size;
  size_t at = 0;

  bool Take(size_t count, const uint8_t** out) {
    if (at + count > size) {
      return false;
    }
    *out = data + at;
    at += count;
    return true;
  }

  template <typename T>
  bool Value(T* out) {
    const uint8_t* bytes = nullptr;
    if (!Take(sizeof(T), &bytes)) {
      return false;
    }
    std::memcpy(out, bytes, sizeof(T));
    return true;
  }
};

struct Node {
  uint32_t id = 0;
  uint8_t tag = 0;  // 0 view, 1 text
  uint32_t parent = 0;
  uint32_t color = 0xFF202020;
  // States, not events: a pointer that is over a node, or a node that is held down, changes the
  // colour it paints without JavaScript re-rendering anything. That is what a pseudo-class is, and
  // it is the difference between a UI that reacts at frame rate and one that reacts at IPC rate.
  uint32_t hover_color = 0;
  uint32_t press_color = 0;
  uint32_t focus_color = 0;
  uint32_t max_lines = 0;  // 0 = as many as it takes, 1 = truncate with an ellipsis
  // Scrolling is a paint-time offset, not a layout input: the children keep the positions the
  // layout engine gave them, and the viewport moves over them. `clip` is what makes the part
  // outside the box disappear - in the display list, in the hit test and in both painters.
  float scroll_y = 0;
  bool clip = false;
  std::string text;
  std::vector<uint32_t> children;
  YGNodeRef yoga = nullptr;
};

struct Core {
  std::unordered_map<uint32_t, Node> nodes;
  uint32_t root = 1;
  uint32_t next_id = 2;
  uint64_t ops = 0;
  uint64_t layouts = 0;
  uint32_t frames = 0;
  // The two states the pointer owns, and the reason a repaint can happen with zero ops.
  uint32_t hover_id = 0;
  uint32_t pressed_id = 0;
  uint32_t focus_id = 0;
};

// The colour a node paints right now: pressed wins over hover, and a node that set neither is
// unaffected by the pointer.
uint32_t PaintedColour(const Core& core, const Node& node) {
  if (node.press_color != 0 && core.pressed_id == node.id) {
    return node.press_color;
  }
  if (node.hover_color != 0 && core.hover_id == node.id) {
    return node.hover_color;
  }
  if (node.focus_color != 0 && core.focus_id == node.id) {
    return node.focus_color;
  }
  return node.color;
}

// Text without a shaping engine: a leaf whose size is derived from its advance, so layout has
// something to measure. The graphics half (issue #158) replaces this with a real text stack.
//
// The advance is measured in terminal cells, not in UTF-8 bytes: an East Asian character is two
// cells wide and a combining mark is none. The first version of this file counted bytes, which made
// a three-character Chinese label 9 cells instead of 6 - the kind of bug that only shows up when the
// first non-ASCII string arrives, and that `framework.i18n` now pins down.
constexpr float kTextCellWidth = 8.0f;
constexpr float kTextLineHeight = 16.0f;

// The wcwidth table, in the form this case needs: zero-width for combining marks and joiners, two
// for the East Asian wide and fullwidth blocks, one for everything else. Derived from Unicode's
// EastAsianWidth property; a real text stack would ask the font.
int AdvanceUnits(uint32_t code_point) {
  if (code_point == 0) {
    return 0;
  }
  // Combining marks, variation selectors, zero-width spaces and joiners.
  if ((code_point >= 0x0300 && code_point <= 0x036F) || (code_point >= 0x1AB0 && code_point <= 0x1AFF) ||
      (code_point >= 0x1DC0 && code_point <= 0x1DFF) || (code_point >= 0x20D0 && code_point <= 0x20F0) ||
      (code_point >= 0xFE00 && code_point <= 0xFE0F) || (code_point >= 0xFE20 && code_point <= 0xFE2F) ||
      (code_point >= 0x200B && code_point <= 0x200F) || (code_point >= 0x2060 && code_point <= 0x2064)) {
    return 0;
  }
  // East Asian wide and fullwidth.
  if ((code_point >= 0x1100 && code_point <= 0x115F) || (code_point >= 0x2E80 && code_point <= 0x303E) ||
      (code_point >= 0x3041 && code_point <= 0x33FF) || (code_point >= 0x3400 && code_point <= 0x4DBF) ||
      (code_point >= 0x4E00 && code_point <= 0x9FFF) || (code_point >= 0xA000 && code_point <= 0xA4CF) ||
      (code_point >= 0xA960 && code_point <= 0xA97F) || (code_point >= 0xAC00 && code_point <= 0xD7A3) ||
      (code_point >= 0xF900 && code_point <= 0xFAFF) || (code_point >= 0xFE10 && code_point <= 0xFE19) ||
      (code_point >= 0xFE30 && code_point <= 0xFE6F) || (code_point >= 0xFF00 && code_point <= 0xFF60) ||
      (code_point >= 0xFFE0 && code_point <= 0xFFE6) || (code_point >= 0x1B000 && code_point <= 0x1B16F) ||
      (code_point >= 0x1F300 && code_point <= 0x1F64F) || (code_point >= 0x1F900 && code_point <= 0x1F9FF) ||
      (code_point >= 0x20000 && code_point <= 0x3FFFD)) {
    return 2;
  }
  return 1;
}

// Decodes one UTF-8 sequence. A malformed byte becomes U+FFFD and costs one cell, which is what a
// damaged string should do: show something, do not crash the frame.
uint32_t DecodeUtf8(const std::string& text, size_t* at) {
  const unsigned char lead = static_cast<unsigned char>(text[*at]);
  size_t length = 1;
  uint32_t code_point = lead;
  if (lead >= 0xF0) {
    length = 4;
    code_point = lead & 0x07;
  } else if (lead >= 0xE0) {
    length = 3;
    code_point = lead & 0x0F;
  } else if (lead >= 0xC0) {
    length = 2;
    code_point = lead & 0x1F;
  } else if (lead >= 0x80) {
    // A continuation byte where a lead belongs.
    *at += 1;
    return 0xFFFD;
  }
  if (*at + length > text.size()) {
    *at = text.size();
    return 0xFFFD;
  }
  for (size_t i = 1; i < length; ++i) {
    const unsigned char next = static_cast<unsigned char>(text[*at + i]);
    if ((next & 0xC0) != 0x80) {
      *at += 1;
      return 0xFFFD;
    }
    code_point = (code_point << 6) | (next & 0x3F);
  }
  *at += length;
  return code_point;
}

// A line of text after wrapping: the string to draw, and the width it measured.
struct Line {
  std::string text;
  float width = 0;
};

// One unit of breaking: a word, a single wide character, or a run of spaces. Chinese has no spaces,
// so a break opportunity between any two CJK characters is what makes a paragraph wrap at all; a
// word stays unbroken until it does not fit, and then it is split by cells because a word that is
// wider than the line must still be drawn.
struct Token {
  std::string text;
  float width = 0;
  bool wide = false;      // a single East Asian character: breakable on both sides
  bool spaces = false;    // breakable after, and dropped at the start of a line
  bool breakable = true;  // a word: breakable before, not inside
};

// Characters that may not start a line: a closing punctuation that ends up at the head of a line is
// the visible symptom of a wrapper that only knows about cells. Merging it into the token before it
// is what every East Asian layout engine does, and it is a two-line rule compared to the full
// Unicode line-breaking algorithm.
bool IsClosingPunctuation(uint32_t code_point) {
  switch (code_point) {
    case 0x3001:  // ideographic comma
    case 0x3002:  // ideographic full stop
    case 0xFF0C:  // fullwidth comma
    case 0xFF0E:  // fullwidth full stop
    case 0xFF01:  // fullwidth exclamation
    case 0xFF1F:  // fullwidth question mark
    case 0xFF1B:  // fullwidth semicolon
    case 0xFF1A:  // fullwidth colon
    case 0x300D:  // right corner bracket
    case 0x300F:  // right white corner bracket
    case 0x3011:  // right black lenticular bracket
    case 0x300B:  // right double angle bracket
    case 0x201D:  // right double quotation mark
    case 0x2019:  // right single quotation mark
    case 0x2026:  // horizontal ellipsis
      return true;
    default:
      return false;
  }
}

std::vector<Token> Tokenize(const std::string& text) {
  std::vector<Token> tokens;
  std::string word;
  auto flush = [&tokens, &word]() {
    if (word.empty()) {
      return;
    }
    Token token;
    token.text = word;
    token.breakable = true;
    int units = 0;
    size_t at = 0;
    while (at < word.size()) {
      units += AdvanceUnits(DecodeUtf8(word, &at));
    }
    token.width = static_cast<float>(units) * kTextCellWidth;
    tokens.push_back(std::move(token));
    word.clear();
  };

  size_t at = 0;
  while (at < text.size()) {
    const size_t start = at;
    const uint32_t code_point = DecodeUtf8(text, &at);
    const int units = AdvanceUnits(code_point);
    const bool wide = units == 2;
    const bool space = code_point == ' ' || code_point == '\t';
    if (wide && !tokens.empty() && IsClosingPunctuation(code_point) &&
        tokens.back().wide) {
      // Attach it to the character it belongs to, so a break can never put it first on a line.
      Token& previous = tokens.back();
      previous.text.append(text, start, at - start);
      previous.width += static_cast<float>(units) * kTextCellWidth;
      continue;
    }
    if (wide || space) {
      flush();
      Token token;
      token.text = text.substr(start, at - start);
      token.width = static_cast<float>(units) * kTextCellWidth;
      token.wide = wide;
      token.spaces = space;
      token.breakable = !space;
      tokens.push_back(std::move(token));
      continue;
    }
    word.append(text, start, at - start);
  }
  flush();
  return tokens;
}

// Greedy wrap at `max_width`. `max_lines` of 0 means "as many as it takes"; 1 (or more) truncates
// the last line with an ellipsis, which is what a single-line label needs when the window shrinks.
std::vector<Line> Wrap(const std::string& text, float max_width, uint32_t max_lines) {
  std::vector<Line> lines;
  std::string current;
  float current_width = 0;

  auto push = [&lines, &current, &current_width]() {
    Line line;
    line.text = current;
    line.width = current_width;
    lines.push_back(std::move(line));
    current.clear();
    current_width = 0;
  };

  for (const Token& token : Tokenize(text)) {
    if (current.empty() && token.spaces) {
      continue;  // a line never starts with the spaces that broke the previous one
    }
    if (current_width + token.width <= max_width) {
      current += token.text;
      current_width += token.width;
      continue;
    }
    if (!current.empty()) {
      push();
      if (token.spaces) {
        continue;
      }
    }
    if (token.width <= max_width) {
      current = token.text;
      current_width = token.width;
      continue;
    }
    // Wider than a whole line: split it by cells, which is the only thing left for a long run.
    for (const char byte : token.text) {
      (void)byte;
    }
    size_t at = 0;
    const std::string& raw = token.text;
    std::string piece;
    float piece_width = 0;
    while (at < raw.size()) {
      const size_t start = at;
      const int units = AdvanceUnits(DecodeUtf8(raw, &at));
      const float width = static_cast<float>(units) * kTextCellWidth;
      if (piece_width + width > max_width && !piece.empty()) {
        current = piece;
        current_width = piece_width;
        push();
        piece.clear();
        piece_width = 0;
      }
      piece.append(raw, start, at - start);
      piece_width += width;
    }
    current = piece;
    current_width = piece_width;
  }
  if (!current.empty() || lines.empty()) {
    push();
  }

  if (max_lines > 0 && lines.size() > max_lines) {
    lines.resize(max_lines);
    Line& last = lines.back();
    const std::string ellipsis = "\u2026";
    const float ellipsis_width = kTextCellWidth;
    // Rebuild the last line from its tokens until the ellipsis fits: truncation is a re-wrap, not
    // a string slice, because a slice can cut a multi-byte character in half.
    std::string kept;
    float kept_width = 0;
    size_t at = 0;
    while (at < last.text.size()) {
      const size_t start = at;
      const int units = AdvanceUnits(DecodeUtf8(last.text, &at));
      const float width = static_cast<float>(units) * kTextCellWidth;
      if (kept_width + width + ellipsis_width > max_width) {
        break;
      }
      kept.append(last.text, start, at - start);
      kept_width += width;
    }
    last.text = kept + ellipsis;
    last.width = kept_width + ellipsis_width;
  }
  return lines;
}

// The measure callback: Yoga asks how big the text is for the width it has been given. Wrapping is
// therefore the layout engine's decision, not the renderer's - which is the whole point of a measure
// function: a wrapped paragraph reserves the height it needs before anything is painted.
YGSize MeasureText(YGNodeConstRef node, float width, YGMeasureMode width_mode, float,
                   YGMeasureMode) {
  const Node* state = static_cast<const Node*>(YGNodeGetContext(node));
  if (state == nullptr) {
    return {0, kTextLineHeight};
  }
  const float limit = (width_mode == YGMeasureModeUndefined) ? 1e9f : width;
  const std::vector<Line> lines = Wrap(state->text, limit, state->max_lines);
  float widest = 0;
  for (const Line& line : lines) {
    widest = line.width > widest ? line.width : widest;
  }
  return {widest, static_cast<float>(lines.size()) * kTextLineHeight};
}


void FreeNode(Node& node) {
  if (node.yoga != nullptr) {
    YGNodeFree(node.yoga);
    node.yoga = nullptr;
  }
}

void DestroyRecursive(Core& core, uint32_t id) {
  auto it = core.nodes.find(id);
  if (it == core.nodes.end() || id == core.root) {
    return;
  }
  const std::vector<uint32_t> children = it->second.children;
  for (uint32_t child : children) {
    DestroyRecursive(core, child);
  }
  FreeNode(it->second);
  core.nodes.erase(it);
}

void Detach(Core& core, uint32_t parent, uint32_t child) {
  auto it = core.nodes.find(parent);
  if (it == core.nodes.end()) {
    return;
  }
  auto& children = it->second.children;
  for (size_t i = 0; i < children.size(); ++i) {
    if (children[i] != child) {
      continue;
    }
    children.erase(children.begin() + static_cast<long>(i));
    // Both trees have to let go. Removing from our own vector is not enough: Yoga refuses to insert
    // a node that still has an owner ("Child already has a owner"), which is what a move is.
    auto cit = core.nodes.find(child);
    if (it->second.yoga != nullptr && cit != core.nodes.end() && cit->second.yoga != nullptr) {
      YGNodeRemoveChild(it->second.yoga, cit->second.yoga);
    }
    return;
  }
}

void Attach(Core& core, uint32_t parent, uint32_t child, int64_t index) {
  auto pit = core.nodes.find(parent);
  auto cit = core.nodes.find(child);
  if (pit == core.nodes.end() || cit == core.nodes.end()) {
    return;
  }
  auto& children = pit->second.children;
  const int64_t at = (index < 0 || static_cast<size_t>(index) > children.size())
                         ? static_cast<int64_t>(children.size())
                         : index;
  children.insert(children.begin() + static_cast<long>(at), child);
  cit->second.parent = parent;
  if (pit->second.yoga != nullptr && cit->second.yoga != nullptr) {
    YGNodeInsertChild(pit->second.yoga, cit->second.yoga, static_cast<size_t>(at));
  }
}

void ApplyProp(Node& node, Prop prop, float value) {
  switch (prop) {
    case kWidth:
      YGNodeStyleSetWidth(node.yoga, value);
      break;
    case kHeight:
      YGNodeStyleSetHeight(node.yoga, value);
      break;
    case kFlexGrow:
      YGNodeStyleSetFlexGrow(node.yoga, value);
      break;
    case kPadding:
      YGNodeStyleSetPadding(node.yoga, YGEdgeAll, value);
      break;
    case kGap:
      YGNodeStyleSetGap(node.yoga, YGGutterAll, value);
      break;
    case kColor:
      node.color = static_cast<uint32_t>(value);
      break;
    case kDirection:
      YGNodeStyleSetFlexDirection(node.yoga, value == 1.0f ? YGFlexDirectionRow
                                                           : YGFlexDirectionColumn);
      break;
    case kMaxLines:
      node.max_lines = static_cast<uint32_t>(value);
      // The number of lines changes the measured size, not just the paint.
      YGNodeMarkDirty(node.yoga);
      break;
    case kScrollY:
      node.scroll_y = value;
      break;
    case kClip:
      node.clip = value != 0.0f;
      break;
    case kMinHeight:
      // The flexbox escape hatch: a flex child's default minimum is its content, so a scrolling
      // panel inside a column refuses to be shorter than what it scrolls. `minHeight: 0` is what
      // lets the viewport win, and every real UI needs it.
      YGNodeStyleSetMinHeight(node.yoga, value);
      break;
  }
}

Core* GetCore(napi_env env) {
  void* data = nullptr;
  if (napi_get_instance_data(env, &data) != napi_ok) {
    return nullptr;
  }
  return static_cast<Core*>(data);
}

void FreeCore(napi_env, void* data, void*) {
  Core* core = static_cast<Core*>(data);
  for (auto& entry : core->nodes) {
    FreeNode(entry.second);
  }
  delete core;
}

void InitCore(napi_env env) {
  Core* core = new Core();
  Node root;
  root.id = core->root;
  root.tag = 0;
  root.yoga = YGNodeNew();
  YGNodeStyleSetFlexDirection(root.yoga, YGFlexDirectionColumn);
  core->nodes.emplace(root.id, std::move(root));
  napi_set_instance_data(env, core, FreeCore, nullptr);
}

napi_value Throw(napi_env env, const char* code, const char* message) {
  napi_throw_error(env, code, message);
  return nullptr;
}

// ui.apply(ops: Uint8Array) -> ops applied
//
// One crossing per frame. The buffer is read once, front to back; an unknown op stops the parse and
// throws, because a half-applied frame is worse than a loud failure.
napi_value Apply(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  if (argc < 1) {
    return Throw(env, "E_ARGS", "apply(ops)");
  }

  bool is_typed = false;
  napi_is_typedarray(env, argv[0], &is_typed);
  if (!is_typed) {
    return Throw(env, "E_ARGS", "apply expects a Uint8Array");
  }
  napi_typedarray_type type;
  size_t length = 0;
  void* data = nullptr;
  napi_value arraybuffer;
  size_t byte_offset = 0;
  if (napi_get_typedarray_info(env, argv[0], &type, &length, &data, &arraybuffer, &byte_offset) !=
          napi_ok ||
      type != napi_uint8_array) {
    return Throw(env, "E_ARGS", "apply expects a Uint8Array");
  }

  Reader reader{static_cast<const uint8_t*>(data), length};
  uint64_t applied = 0;
  while (reader.at < reader.size) {
    uint8_t op = 0;
    if (!reader.Value(&op)) {
      return Throw(env, "E_OPS", "truncated opcode");
    }
    switch (op) {
      case kCreate: {
        uint32_t id = 0;
        uint8_t tag = 0;
        if (!reader.Value(&id) || !reader.Value(&tag)) {
          return Throw(env, "E_OPS", "truncated CREATE");
        }
        if (core->nodes.count(id) != 0) {
          return Throw(env, "E_OPS", "CREATE of an existing handle");
        }
        Node node;
        node.id = id;
        node.tag = tag;
        node.yoga = YGNodeNew();
        YGNodeStyleSetFlexDirection(node.yoga, YGFlexDirectionColumn);
        auto inserted = core->nodes.emplace(id, std::move(node));
        if (tag == 1) {
          // A text node is sized by its content, and only a measure callback can do that: the
          // number of lines depends on the width the layout engine gives it.
          Node& stored = inserted.first->second;
          YGNodeSetContext(stored.yoga, &stored);
          YGNodeSetMeasureFunc(stored.yoga, MeasureText);
        }
        break;
      }
      case kDelete: {
        uint32_t id = 0;
        if (!reader.Value(&id)) {
          return Throw(env, "E_OPS", "truncated DELETE");
        }
        auto it = core->nodes.find(id);
        if (it == core->nodes.end()) {
          return Throw(env, "E_OPS", "DELETE of an unknown handle");
        }
        Detach(*core, it->second.parent, id);
        if (it->second.parent != 0) {
          auto pit = core->nodes.find(it->second.parent);
          if (pit != core->nodes.end() && pit->second.yoga != nullptr && it->second.yoga != nullptr) {
            YGNodeRemoveChild(pit->second.yoga, it->second.yoga);
          }
        }
        DestroyRecursive(*core, id);
        break;
      }
      case kAppend: {
        uint32_t parent = 0;
        uint32_t child = 0;
        if (!reader.Value(&parent) || !reader.Value(&child)) {
          return Throw(env, "E_OPS", "truncated APPEND");
        }
        Detach(*core, core->nodes[child].parent, child);
        Attach(*core, parent, child, -1);
        break;
      }
      case kInsert: {
        uint32_t parent = 0;
        uint16_t index = 0;
        uint32_t child = 0;
        if (!reader.Value(&parent) || !reader.Value(&index) || !reader.Value(&child)) {
          return Throw(env, "E_OPS", "truncated INSERT");
        }
        Detach(*core, core->nodes[child].parent, child);
        Attach(*core, parent, child, index);
        break;
      }
      case kRemove: {
        uint32_t parent = 0;
        uint32_t child = 0;
        if (!reader.Value(&parent) || !reader.Value(&child)) {
          return Throw(env, "E_OPS", "truncated REMOVE");
        }
        Detach(*core, parent, child);
        auto pit = core->nodes.find(parent);
        auto cit = core->nodes.find(child);
        if (pit != core->nodes.end() && cit != core->nodes.end() && pit->second.yoga != nullptr &&
            cit->second.yoga != nullptr) {
          YGNodeRemoveChild(pit->second.yoga, cit->second.yoga);
        }
        break;
      }
      case kProp: {
        uint32_t id = 0;
        uint8_t prop = 0;
        float value = 0;
        if (!reader.Value(&id) || !reader.Value(&prop) || !reader.Value(&value)) {
          return Throw(env, "E_OPS", "truncated PROP");
        }
        auto it = core->nodes.find(id);
        if (it == core->nodes.end()) {
          return Throw(env, "E_OPS", "PROP on an unknown handle");
        }
        ApplyProp(it->second, static_cast<Prop>(prop), value);
        break;
      }
      case kText: {
        uint32_t id = 0;
        uint16_t count = 0;
        if (!reader.Value(&id) || !reader.Value(&count)) {
          return Throw(env, "E_OPS", "truncated TEXT");
        }
        const uint8_t* bytes = nullptr;
        if (!reader.Take(count, &bytes)) {
          return Throw(env, "E_OPS", "truncated TEXT payload");
        }
        auto it = core->nodes.find(id);
        if (it == core->nodes.end()) {
          return Throw(env, "E_OPS", "TEXT on an unknown handle");
        }
        it->second.text.assign(reinterpret_cast<const char*>(bytes), count);
        YGNodeMarkDirty(it->second.yoga);
        break;
      }
      case kSetColor: {
        uint32_t id = 0;
        uint8_t slot = 0;
        uint32_t value = 0;
        if (!reader.Value(&id) || !reader.Value(&slot) || !reader.Value(&value)) {
          return Throw(env, "E_OPS", "truncated COLOR");
        }
        auto it = core->nodes.find(id);
        if (it == core->nodes.end()) {
          return Throw(env, "E_OPS", "COLOR on an unknown handle");
        }
        switch (static_cast<ColourSlot>(slot)) {
          case kColourHover:
            it->second.hover_color = value;
            break;
          case kColourPress:
            it->second.press_color = value;
            break;
          case kColourFocus:
            it->second.focus_color = value;
            break;
          default:
            it->second.color = value;
            break;
        }
        break;
      }
      default:
        return Throw(env, "E_OPS", "unknown op");
    }
    ++applied;
  }

  core->ops += applied;
  napi_value result;
  napi_create_double(env, static_cast<double>(applied), &result);
  return result;
}

// Walks the tree in draw order, appending one object per node that has a layout box.
//
// Yoga's layout values are relative to the parent's border box, so the walk carries the parent's
// absolute origin down with it. Everything JavaScript sees - and everything the hit test compares
// against - is in one coordinate space, the window's.
// A region the paint may not leave. Empty (`active == false`) for everything that is not inside a
// clipping container, which is what the display list carries as "no clip at all".
struct ClipRect {
  bool active = false;
  float left = 0;
  float top = 0;
  float right = 0;
  float bottom = 0;
};

ClipRect Intersect(const ClipRect& outer, float left, float top, float right, float bottom) {
  if (!outer.active) {
    return ClipRect{true, left, top, right, bottom};
  }
  ClipRect result;
  result.active = true;
  result.left = outer.left > left ? outer.left : left;
  result.top = outer.top > top ? outer.top : top;
  result.right = outer.right < right ? outer.right : right;
  result.bottom = outer.bottom < bottom ? outer.bottom : bottom;
  return result;
}

bool Visible(const ClipRect& clip, float left, float top, float right, float bottom) {
  if (!clip.active) {
    return true;
  }
  return left < clip.right && right > clip.left && top < clip.bottom && bottom > clip.top;
}

napi_value ClipObject(napi_env env, const ClipRect& clip) {
  napi_value object;
  napi_create_object(env, &object);
  const char* keys[] = {"x", "y", "width", "height"};
  const double values[] = {clip.left, clip.top, clip.right - clip.left, clip.bottom - clip.top};
  for (int i = 0; i < 4; ++i) {
    napi_value number;
    napi_create_double(env, values[i], &number);
    napi_set_named_property(env, object, keys[i], number);
  }
  return object;
}

// Walks the tree in draw order, appending one object per node that has a layout box.
//
// Yoga's layout values are relative to the parent's border box, so the walk carries the parent's
// absolute origin down with it; a scrolling node subtracts its offset from that origin for its
// children only, and a clipping node narrows the rectangle everything under it is confined to.
// Entries whose box misses the clip are not emitted at all: a renderer should not have to discover
// that a row is off-screen.
void Collect(napi_env env, Core& core, uint32_t id, napi_value out, uint32_t* index, float origin_x,
             float origin_y, const ClipRect& clip) {
  auto it = core.nodes.find(id);
  if (it == core.nodes.end()) {
    return;
  }
  Node& node = it->second;
  if (node.yoga != nullptr && id != core.root) {
    const float x = origin_x + YGNodeLayoutGetLeft(node.yoga);
    const float y = origin_y + YGNodeLayoutGetTop(node.yoga);
    const float width = YGNodeLayoutGetWidth(node.yoga);
    const float height = YGNodeLayoutGetHeight(node.yoga);
    if (!Visible(clip, x, y, x + width, y + height)) {
      return;
    }
    napi_value box;
    napi_create_object(env, &box);
    napi_value handle;
    napi_create_uint32(env, id, &handle);
    napi_set_named_property(env, box, "id", handle);
    napi_value color;
    napi_create_uint32(env, PaintedColour(core, node), &color);
    napi_set_named_property(env, box, "color", color);
    napi_value focused;
    napi_get_boolean(env, core.focus_id == node.id, &focused);
    napi_set_named_property(env, box, "focused", focused);
    // Text nodes carry their string and the lines they broke into at their final width: the display
    // list is what a renderer draws, and a renderer that had to wrap again would disagree with the
    // height the layout engine reserved.
    if (node.tag == 1) {
      napi_value text;
      napi_create_string_utf8(env, node.text.c_str(), node.text.size(), &text);
      napi_set_named_property(env, box, "text", text);
      const std::vector<Line> lines =
          Wrap(node.text, YGNodeLayoutGetWidth(node.yoga), node.max_lines);
      // The layout box a stretched text node gets is the container's width; the width its glyphs
      // actually occupy is a different number, and a renderer that wants to centre or ellipsise
      // needs the second one.
      float text_width = 0;
      for (const Line& line : lines) {
        text_width = line.width > text_width ? line.width : text_width;
      }
      napi_value measured;
      napi_create_double(env, text_width, &measured);
      napi_set_named_property(env, box, "textWidth", measured);
      napi_value array;
      napi_create_array_with_length(env, lines.size(), &array);
      for (uint32_t i = 0; i < lines.size(); ++i) {
        napi_value line;
        napi_create_string_utf8(env, lines[i].text.c_str(), lines[i].text.size(), &line);
        napi_set_element(env, array, i, line);
      }
      napi_set_named_property(env, box, "lines", array);
    }
    const char* keys[] = {"x", "y", "width", "height"};
    const float values[] = {x, y, width, height};
    for (int i = 0; i < 4; ++i) {
      napi_value number;
      napi_create_double(env, values[i], &number);
      napi_set_named_property(env, box, keys[i], number);
    }
    if (clip.active) {
      napi_set_named_property(env, box, "clip", ClipObject(env, clip));
    }
    napi_set_element(env, out, (*index)++, box);
  }

  const float box_x = origin_x + YGNodeLayoutGetLeft(node.yoga);
  const float box_y = origin_y + YGNodeLayoutGetTop(node.yoga);
  ClipRect child_clip = clip;
  if (node.clip) {
    child_clip = Intersect(clip, box_x, box_y, box_x + YGNodeLayoutGetWidth(node.yoga),
                           box_y + YGNodeLayoutGetHeight(node.yoga));
  }
  const float child_x = box_x;
  const float child_y = box_y - node.scroll_y;
  for (uint32_t child : node.children) {
    Collect(env, core, child, out, index, child_x, child_y, child_clip);
  }
}


// ui.render(width, height) -> [{ id, x, y, width, height, color }, ...] in draw order
napi_value Render(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  double width = 800;
  double height = 600;
  if (argc > 0) {
    napi_get_value_double(env, argv[0], &width);
  }
  if (argc > 1) {
    napi_get_value_double(env, argv[1], &height);
  }

  auto root_it = core->nodes.find(core->root);
  if (root_it == core->nodes.end() || root_it->second.yoga == nullptr) {
    return Throw(env, "E_CORE", "the root has no layout node");
  }
  YGNodeStyleSetWidth(root_it->second.yoga, static_cast<float>(width));
  YGNodeStyleSetHeight(root_it->second.yoga, static_cast<float>(height));
  YGNodeCalculateLayout(root_it->second.yoga, static_cast<float>(width),
                        static_cast<float>(height), YGDirectionLTR);
  core->layouts += 1;
  core->frames += 1;

  napi_value out;
  napi_create_array(env, &out);
  uint32_t index = 0;
  Collect(env, *core, core->root, out, &index, 0.0f, 0.0f, ClipRect{});
  return out;
}

// Hit testing walks the same tree the display list does, with the same two adjustments: a clipping
// node confines what can be hit below it, and a scrolling node shifts its children up. A point
// outside a viewport hits nothing inside it, which is the difference between a scroll container and
// a very tall stack of rows that happen to be invisible.
uint32_t HitTest(Core& core, uint32_t id, float origin_x, float origin_y, const ClipRect& clip,
                 float x, float y) {
  auto it = core.nodes.find(id);
  if (it == core.nodes.end() || it->second.yoga == nullptr) {
    return 0;
  }
  Node& node = it->second;
  const float box_x = origin_x + YGNodeLayoutGetLeft(node.yoga);
  const float box_y = origin_y + YGNodeLayoutGetTop(node.yoga);
  const float width = YGNodeLayoutGetWidth(node.yoga);
  const float height = YGNodeLayoutGetHeight(node.yoga);
  if (!Visible(clip, box_x, box_y, box_x + width, box_y + height)) {
    return 0;
  }

  const ClipRect child_clip =
      node.clip ? Intersect(clip, box_x, box_y, box_x + width, box_y + height) : clip;
  const float child_y = box_y - node.scroll_y;

  // Last child first: the tree is drawn in order, so the topmost hit is the one a user expects.
  for (auto child = node.children.rbegin(); child != node.children.rend(); ++child) {
    const uint32_t hit = HitTest(core, *child, box_x, child_y, child_clip, x, y);
    if (hit != 0) {
      return hit;
    }
  }
  const bool inside = x >= box_x && x < box_x + width && y >= box_y && y < box_y + height;
  if (!inside) {
    return 0;
  }
  if (clip.active &&
      (x < clip.left || x >= clip.right || y < clip.top || y >= clip.bottom)) {
    return 0;
  }
  return id;
}

// How tall the content of a scrolling node is, measured from the layout it already has: the bottom
// edge of the lowest child. The viewport is the node's own height, so the scroll range is the
// difference - and it is the only place that arithmetic has to live.
float ContentHeight(Core& core, uint32_t id) {
  auto it = core.nodes.find(id);
  if (it == core.nodes.end()) {
    return 0;
  }
  float bottom = 0;
  for (uint32_t child_id : it->second.children) {
    auto child = core.nodes.find(child_id);
    if (child == core.nodes.end() || child->second.yoga == nullptr) {
      continue;
    }
    const float edge =
        YGNodeLayoutGetTop(child->second.yoga) + YGNodeLayoutGetHeight(child->second.yoga);
    bottom = edge > bottom ? edge : bottom;
  }
  return bottom;
}

// ui.hitTest(x, y) -> handle of the deepest node under the point, 0 for none
napi_value HitTestFn(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  double x = 0;
  double y = 0;
  if (argc > 0) {
    napi_get_value_double(env, argv[0], &x);
  }
  if (argc > 1) {
    napi_get_value_double(env, argv[1], &y);
  }
  napi_value result;
  napi_create_uint32(env,
                     HitTest(*core, core->root, 0.0f, 0.0f, ClipRect{}, static_cast<float>(x),
                             static_cast<float>(y)),
                     &result);
  return result;
}

// ui.stats() -> { nodes, ops, layouts } - what the frame actually cost
napi_value Stats(napi_env env, napi_callback_info) {
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  napi_value result;
  napi_create_object(env, &result);
  napi_value nodes;
  napi_create_uint32(env, static_cast<uint32_t>(core->nodes.size()), &nodes);
  napi_set_named_property(env, result, "nodes", nodes);
  napi_value ops;
  napi_create_double(env, static_cast<double>(core->ops), &ops);
  napi_set_named_property(env, result, "ops", ops);
  napi_value layouts;
  napi_create_double(env, static_cast<double>(core->layouts), &layouts);
  napi_set_named_property(env, result, "layouts", layouts);
  napi_value hover;
  napi_create_uint32(env, core->hover_id, &hover);
  napi_set_named_property(env, result, "hover", hover);
  napi_value pressed;
  napi_create_uint32(env, core->pressed_id, &pressed);
  napi_set_named_property(env, result, "pressed", pressed);
  napi_value focus;
  napi_create_uint32(env, core->focus_id, &focus);
  napi_set_named_property(env, result, "focus", focus);
  return result;
}

// ui.parent(id) -> handle of the parent, 0 for the root - the edge an event bubbles along
napi_value ParentFn(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  uint32_t id = 0;
  if (argc < 1 || napi_get_value_uint32(env, argv[0], &id) != napi_ok) {
    return Throw(env, "E_ARGS", "parent(id)");
  }
  auto it = core->nodes.find(id);
  napi_value result;
  napi_create_uint32(env, it == core->nodes.end() ? 0 : it->second.parent, &result);
  return result;
}

// The pointer, as three state changes rather than three events: `pointerMove` returns whether the
// hovered node changed, so the host knows whether a repaint is needed without asking JavaScript.
napi_value PointerMove(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  double x = 0;
  double y = 0;
  if (argc > 0) {
    napi_get_value_double(env, argv[0], &x);
  }
  if (argc > 1) {
    napi_get_value_double(env, argv[1], &y);
  }
  const uint32_t hit = HitTest(*core, core->root, 0.0f, 0.0f, ClipRect{}, static_cast<float>(x),
                               static_cast<float>(y));
  const bool changed = hit != core->hover_id;
  core->hover_id = hit;
  napi_value result;
  napi_get_boolean(env, changed, &result);
  return result;
}

napi_value PointerDown(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  double x = 0;
  double y = 0;
  if (argc > 0) {
    napi_get_value_double(env, argv[0], &x);
  }
  if (argc > 1) {
    napi_get_value_double(env, argv[1], &y);
  }
  const uint32_t hit = HitTest(*core, core->root, 0.0f, 0.0f, ClipRect{}, static_cast<float>(x),
                               static_cast<float>(y));
  core->pressed_id = hit;
  core->hover_id = hit;
  napi_value result;
  napi_create_uint32(env, hit, &result);
  return result;
}

// -> the handle that was held down, 0 if none. The caller decides whether that is a click: a press
// that started on one node and ended on another is not one.
napi_value PointerUp(napi_env env, napi_callback_info) {
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  const uint32_t released = core->pressed_id;
  core->pressed_id = 0;
  napi_value result;
  napi_create_uint32(env, released, &result);
  return result;
}

// ui.setFocus(id) -> 0 clears it. Focus is a state in the core, so painting a focus ring costs no
// ops and no re-render; the caller only asks for a repaint when the focused node changed.
napi_value SetFocus(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  uint32_t id = 0;
  if (argc > 0) {
    napi_get_value_uint32(env, argv[0], &id);
  }
  if (id != 0 && core->nodes.find(id) == core->nodes.end()) {
    return Throw(env, "E_OPS", "focus on an unknown handle");
  }
  const bool changed = id != core->focus_id;
  core->focus_id = id;
  napi_value result;
  napi_get_boolean(env, changed, &result);
  return result;
}

// ui.contentHeight(id) -> the bottom edge of the lowest child, in the node's own coordinates.
napi_value ContentHeightFn(napi_env env, napi_callback_info info) {
  size_t argc = 1;
  napi_value argv[1];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  uint32_t id = 0;
  if (argc < 1 || napi_get_value_uint32(env, argv[0], &id) != napi_ok) {
    return Throw(env, "E_ARGS", "contentHeight(id)");
  }
  napi_value result;
  napi_create_double(env, ContentHeight(*core, id), &result);
  return result;
}

// ui.setScroll(id, value) -> the value that was applied, clamped to [0, content - viewport].
//
// A wheel is a gesture, not a frame: it does not go through the op stream, because there is nothing
// to diff - one number changes and the next paint uses it. Clamping lives here because this is where
// the layout that decides the range already is.
napi_value SetScrollFn(napi_env env, napi_callback_info info) {
  size_t argc = 2;
  napi_value argv[2];
  napi_get_cb_info(env, info, &argc, argv, nullptr, nullptr);
  Core* core = GetCore(env);
  if (core == nullptr) {
    return Throw(env, "E_CORE", "no framework core for this environment");
  }
  uint32_t id = 0;
  double requested = 0;
  if (argc < 2 || napi_get_value_uint32(env, argv[0], &id) != napi_ok ||
      napi_get_value_double(env, argv[1], &requested) != napi_ok) {
    return Throw(env, "E_ARGS", "setScroll(id, value)");
  }
  auto it = core->nodes.find(id);
  if (it == core->nodes.end() || it->second.yoga == nullptr) {
    return Throw(env, "E_OPS", "setScroll on an unknown handle");
  }
  const float viewport = YGNodeLayoutGetHeight(it->second.yoga);
  const float content = ContentHeight(*core, id);
  const float maximum = content > viewport ? content - viewport : 0.0f;
  float value = static_cast<float>(requested);
  value = value < 0.0f ? 0.0f : value;
  value = value > maximum ? maximum : value;
  it->second.scroll_y = value;
  napi_value result;
  napi_create_double(env, value, &result);
  return result;
}

napi_value Init(napi_env env, napi_value exports) {
  InitCore(env);
  struct {
    const char* name;
    napi_callback callback;
  } functions[] = {
      {"apply", Apply},           {"render", Render},
      {"hitTest", HitTestFn},     {"stats", Stats},
      {"parent", ParentFn},       {"pointerMove", PointerMove},
      {"pointerDown", PointerDown}, {"pointerUp", PointerUp},
      {"contentHeight", ContentHeightFn}, {"setScroll", SetScrollFn},
      {"setFocus", SetFocus},
  };
  for (const auto& entry : functions) {
    napi_value fn;
    napi_create_function(env, entry.name, NAPI_AUTO_LENGTH, entry.callback, nullptr, &fn);
    napi_set_named_property(env, exports, entry.name, fn);
  }
  napi_value api;
  napi_create_int32(env, 1, &api);
  napi_set_named_property(env, exports, "api", api);
  return exports;
}

}  // namespace

// main.cpp registers this as the linked binding `ui-native` for the framework executable.
napi_value UiNativeInit(napi_env env, napi_value exports) { return Init(env, exports); }
