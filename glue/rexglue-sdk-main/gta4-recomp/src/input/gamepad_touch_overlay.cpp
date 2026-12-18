#include "input/gamepad_touch_overlay.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_touch.h>

#include <rex/cvar.h>
#include <rex/input/absolute_pointer.h>
#include <rex/input/input.h>

#include "input/context_touch_context.h"

REXCVAR_DEFINE_STRING(gta4_touch_layout, "gamepad", "GTA IV/Input/Touch",
                      "On-screen touch controls: gamepad (a fixed Xbox 360 controller) or context "
                      "(the context-sensitive layout)")
    .allowed({"gamepad", "context"});

namespace gta4::input {
namespace {

enum class Kind : uint8_t { kStick, kButton, kTrigger, kArrow };

struct Control {
  Kind kind = Kind::kButton;
  float x = 0.0f, y = 0.0f, r = 0.0f;  // display pixels; a stick's resting position
  float capture_r = 0.0f;              // invisible hit-test radius in display pixels
  uint16_t button = 0;                 // buttons, arrows
  uint8_t index = 0;                   // stick 0/1, trigger 0/1, arrow 0..3 (up, down, left, right)
  const char* label = "";
  ImU32 label_color = 0;               // 0: the common label colour
};

constexpr size_t kControlCount = 20;
constexpr size_t kLeftStick = 0;
constexpr size_t kRightStick = 1;
constexpr size_t kDpadFirst = 2;
constexpr size_t kDpadCount = 4;
constexpr size_t kFaceFirst = 9;
constexpr size_t kFaceCount = 4;
constexpr float kDeadZone = 0.12f;
constexpr float kStickRadiusScale = 1.10f;
constexpr float kLeftStickCaptureScale = 1.25f;
constexpr float kDefaultButtonCaptureScale = 1.25f;
constexpr float kDpadCaptureScale = 1.65f;
constexpr float kFaceCaptureScale = 1.50f;
// Predefined normalized spawn bounds for the right stick: right half of the
// screen and strictly above Y's padded hitbox (Y center 0.703 - 0.078 = 0.625).
constexpr float kRightStickMinSpawnX = 0.50f;
constexpr float kRightStickMaxSpawnY = 0.62f;
constexpr float kRightStickDefaultSensitivity = 0.70f;
constexpr float kRightStickAimSensitivity = 1.00f;
constexpr uint8_t kAimTriggerThreshold = 30;

// Grey and see-through, so the overlay does not hide the game.
constexpr ImU32 kFill = IM_COL32(90, 90, 90, 55);
constexpr ImU32 kFillHeld = IM_COL32(200, 200, 200, 105);
constexpr ImU32 kRing = IM_COL32(215, 215, 215, 105);
constexpr ImU32 kLabel = IM_COL32(230, 230, 230, 150);
constexpr ImU32 kKnob = IM_COL32(225, 225, 225, 130);

struct Finger {
  int control = -1;
};

struct State {
  std::mutex mutex;
  bool visible = false;
  std::array<Control, kControlCount> controls{};
  std::array<bool, kControlCount> held{};
  // Left stick stays fixed at its default resting position; right stick spawns
  // under the finger inside the restricted upper-right spawn zone.
  ImVec2 stick_origin[2] = {{0, 0}, {0, 0}};
  float stick_x[2] = {0, 0};  // -1..1, screen space (y down)
  float stick_y[2] = {0, 0};
  std::unordered_map<uint64_t, Finger> fingers;
};

State& state() {
  static State s;
  return s;
}

// Sized from the screen height so the controls keep their physical size on
// 16:9 and 20:9 panels. The left stick is fixed at its resting position; the
// right stick spawns where a camera finger lands inside the predefined
// upper-right spawn zone. The radar moves to the top-left corner while the
// overlay is up (ContextTouchHudLayoutActive).
std::array<Control, kControlCount> BuildLayout(float w, float h) {
  std::array<Control, kControlCount> c{};
  size_t n = 0;
  const auto add = [&](Kind kind, float x, float y, float r, float capture_scale, uint16_t button,
                       uint8_t index, const char* label, ImU32 color = 0) {
    c[n++] = Control{kind, x, y, r, r * capture_scale, button, index, label, color};
  };
  const float lx = 0.12f * w;
  // Sticks first: kLeftStick, kRightStick. Both stick radii are +10% larger.
  // The right stick has no resting place; it appears where the camera finger
  // lands in the restricted upper-right spawn zone.
  add(Kind::kStick, lx, 0.72f * h, 0.105f * kStickRadiusScale * h, kLeftStickCaptureScale, 0, 0,
      "L");
  add(Kind::kStick, w * 0.75f, 0.60f * h, 0.095f * kStickRadiusScale * h, 0.0f, 0, 1, "R");
  // D-pad, right of the left stick (indices kDpadFirst .. kDpadFirst + kDpadCount - 1).
  const float dx = lx + 0.26f * h, dy = 0.86f * h, arm = 0.078f * h, dr = 0.042f * h;
  add(Kind::kArrow, dx, dy - arm, dr, kDpadCaptureScale, rex::input::X_INPUT_GAMEPAD_DPAD_UP, 0,
      "");
  add(Kind::kArrow, dx, dy + arm, dr, kDpadCaptureScale, rex::input::X_INPUT_GAMEPAD_DPAD_DOWN, 1,
      "");
  add(Kind::kArrow, dx - arm, dy, dr, kDpadCaptureScale, rex::input::X_INPUT_GAMEPAD_DPAD_LEFT, 2,
      "");
  add(Kind::kArrow, dx + arm, dy, dr, kDpadCaptureScale, rex::input::X_INPUT_GAMEPAD_DPAD_RIGHT, 3,
      "");
  // LT over LB above the left stick, L3 beside LB.
  const float br = 0.048f * h, small = 0.036f * h;
  add(Kind::kTrigger, lx, 0.355f * h, br, kDefaultButtonCaptureScale, 0, 0, "LT");
  add(Kind::kButton, lx, 0.475f * h, br, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_LEFT_SHOULDER, 0, "LB");
  add(Kind::kButton, lx + 0.115f * h, 0.475f * h, small, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_LEFT_THUMB, 0, "L3");
  // A/B/X/Y diamond in the lower right (indices kFaceFirst .. kFaceFirst + kFaceCount - 1),
  // with the Xbox 360 letter colours and expanded phone-keyboard-style hit padding.
  const float fx = w - 0.52f * h, fy = 0.80f * h, fs = 0.097f * h, fr = 0.052f * h;
  add(Kind::kButton, fx, fy + fs, fr, kFaceCaptureScale, rex::input::X_INPUT_GAMEPAD_A, 0, "A",
      IM_COL32(110, 205, 80, 170));
  add(Kind::kButton, fx + fs, fy, fr, kFaceCaptureScale, rex::input::X_INPUT_GAMEPAD_B, 0, "B",
      IM_COL32(235, 75, 70, 170));
  add(Kind::kButton, fx - fs, fy, fr, kFaceCaptureScale, rex::input::X_INPUT_GAMEPAD_X, 0, "X",
      IM_COL32(75, 145, 240, 170));
  add(Kind::kButton, fx, fy - fs, fr, kFaceCaptureScale, rex::input::X_INPUT_GAMEPAD_Y, 0, "Y",
      IM_COL32(245, 205, 50, 170));
  // RT over RB at the right edge, R3 beside RB.
  const float rx = w - 0.17f * h;
  add(Kind::kTrigger, rx, 0.47f * h, br, kDefaultButtonCaptureScale, 0, 1, "RT");
  add(Kind::kButton, rx, 0.59f * h, br, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_RIGHT_SHOULDER, 0, "RB");
  add(Kind::kButton, rx - 0.115f * h, 0.59f * h, small, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_RIGHT_THUMB, 0, "R3");
  // Back and Start in the middle of the top edge.
  const float sr = 0.036f * h;
  add(Kind::kButton, 0.44f * w, 0.075f * h, sr, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_BACK, 0, "BACK");
  add(Kind::kButton, 0.56f * w, 0.075f * h, sr, kDefaultButtonCaptureScale,
      rex::input::X_INPUT_GAMEPAD_START, 0, "START");
  return c;
}

int SnapToClusterInterior(const std::array<Control, kControlCount>& controls, size_t first,
                          size_t count, float px, float py, float cx, float cy, float arm) {
  if (std::abs(px - cx) + std::abs(py - cy) > arm) return -1;
  int best = -1;
  float best_distance = FLT_MAX;
  for (size_t i = first; i < first + count; ++i) {
    const auto& control = controls[i];
    const float distance = std::hypot(px - control.x, py - control.y);
    if (distance < best_distance) {
      best_distance = distance;
      best = int(i);
    }
  }
  return best;
}

// Hit-tests buttons (including padded gaps inside the A/B/X/Y and D-pad
// clusters) first, then the fixed Left Stick capture circle, then the
// restricted upper-right Right Stick spawn zone.
int HitTest(const std::array<Control, kControlCount>& controls, float px, float py, float w,
            float h) {
  int best = -1;
  float best_distance = FLT_MAX;
  for (size_t i = 0; i < controls.size(); ++i) {
    const auto& control = controls[i];
    if (control.capture_r <= 0.0f || control.kind == Kind::kStick) continue;
    const float distance = std::hypot(px - control.x, py - control.y);
    if (distance <= control.capture_r && distance / control.capture_r < best_distance) {
      best_distance = distance / control.capture_r;
      best = int(i);
    }
  }
  if (best >= 0) return best;

  // Snap fingers landing in the central diamond gap between A/B/X/Y or D-pad buttons.
  const float fx = controls[kFaceFirst].x;
  const float fy = controls[kFaceFirst + 1].y;
  const float fs = controls[kFaceFirst].y - fy;
  if (const int face =
          SnapToClusterInterior(controls, kFaceFirst, kFaceCount, px, py, fx, fy, fs);
      face >= 0) {
    return face;
  }
  const float dx = controls[kDpadFirst].x;
  const float dy = controls[kDpadFirst + 2].y;
  const float arm = dy - controls[kDpadFirst].y;
  if (const int dpad =
          SnapToClusterInterior(controls, kDpadFirst, kDpadCount, px, py, dx, dy, arm);
      dpad >= 0) {
    return dpad;
  }

  const auto& left_stick = controls[kLeftStick];
  if (left_stick.capture_r > 0.0f &&
      std::hypot(px - left_stick.x, py - left_stick.y) <= left_stick.capture_r) {
    return int(kLeftStick);
  }
  if (px >= kRightStickMinSpawnX * w && py <= kRightStickMaxSpawnY * h) {
    return int(kRightStick);
  }
  return -1;
}

// The origin that draws a label's ink centred on `center`: horizontally by its
// advance, vertically by the glyph box of its first letter (labels are capitals),
// not by the line height, which leaves letters sitting high.
ImVec2 LabelOrigin(ImFont* font, float size, const char* label, ImVec2 center) {
  const ImVec2 text = font->CalcTextSizeA(size, FLT_MAX, 0.0f, label);
  float y = center.y - text.y * 0.5f;
  float x = center.x - text.x * 0.5f;
  if (ImFontBaked* baked = font->GetFontBaked(size)) {
    if (const ImFontGlyph* glyph = baked->FindGlyphNoFallback(ImWchar(label[0]))) {
      const float scale = baked->Size > 0.0f ? size / baked->Size : 1.0f;
      y = center.y - (glyph->Y0 + glyph->Y1) * 0.5f * scale;
      if (label[1] == 0) x = center.x - (glyph->X0 + glyph->X1) * 0.5f * scale;
    }
  }
  return ImVec2(x, y);
}

void Draw(ImDrawList* draw, ImFont* font, float font_size, const State& s) {
  for (size_t i = 0; i < s.controls.size(); ++i) {
    const auto& control = s.controls[i];
    if (control.r <= 0.0f) continue;
    const bool active = s.held[i];
    const float radius = control.r;
    if (control.kind == Kind::kStick) {
      // The camera stick shows only while it is being used; the left stick is
      // locked at its resting position.
      if (control.index == 1 && !active) continue;
      const ImVec2 center =
          (control.index == 1 && active) ? s.stick_origin[1] : ImVec2(control.x, control.y);
      draw->AddCircleFilled(center, radius, kFill, 48);
      draw->AddCircle(center, radius, kRing, 48, std::max(1.0f, radius * 0.025f));
      const ImVec2 knob(center.x + s.stick_x[control.index] * radius * 0.55f,
                        center.y + s.stick_y[control.index] * radius * 0.55f);
      draw->AddCircleFilled(knob, radius * 0.34f, kKnob, 32);
      continue;
    }
    const ImVec2 center(control.x, control.y);
    draw->AddCircleFilled(center, radius, active ? kFillHeld : kFill, 48);
    draw->AddCircle(center, radius, kRing, 48, std::max(1.0f, radius * 0.025f));
    if (control.kind == Kind::kArrow) {
      const float t = radius * 0.42f;
      ImVec2 a, b, c;
      switch (control.index) {
        case 0: a = {center.x, center.y - t}; b = {center.x - t, center.y + t * 0.6f}; c = {center.x + t, center.y + t * 0.6f}; break;
        case 1: a = {center.x, center.y + t}; b = {center.x + t, center.y - t * 0.6f}; c = {center.x - t, center.y - t * 0.6f}; break;
        case 2: a = {center.x - t, center.y}; b = {center.x + t * 0.6f, center.y + t}; c = {center.x + t * 0.6f, center.y - t}; break;
        default: a = {center.x + t, center.y}; b = {center.x - t * 0.6f, center.y - t}; c = {center.x - t * 0.6f, center.y + t}; break;
      }
      draw->AddTriangleFilled(a, b, c, kLabel);
      continue;
    }
    // Letters fill most of the circle; longer labels are fitted to its width.
    const ImVec2 natural = font->CalcTextSizeA(font_size, FLT_MAX, 0.0f, control.label);
    const float size = control.label[1] == 0 ? radius * 0.95f
        : natural.x > 0.0f ? std::min(radius * 0.62f, font_size * radius * 1.35f / natural.x)
                           : font_size;
    draw->AddText(font, size, LabelOrigin(font, size, control.label, center),
                  control.label_color ? control.label_color : kLabel, control.label);
  }
}

}  // namespace

bool GamepadTouchLayoutSelected() noexcept {
  return REXCVAR_GET(gta4_touch_layout) == "gamepad";
}

bool GamepadTouchOverlayVisible() noexcept {
  if (!GamepadTouchLayoutSelected()) return false;
  std::lock_guard lock(state().mutex);
  return state().visible;
}

bool UpdateAndDrawGamepadTouchOverlay(ImDrawList* draw, ImFont* font, float font_size,
                                      float width, float height) noexcept {
  auto& s = state();
  const bool visible = GamepadTouchLayoutSelected() && rex::input::TouchControlsVisible() &&
                       width > 0.0f && height > 0.0f;
  std::lock_guard lock(s.mutex);
  if (!visible) {
    s.visible = false;
    s.fingers.clear();
    s.held.fill(false);
    s.stick_x[0] = s.stick_x[1] = s.stick_y[0] = s.stick_y[1] = 0.0f;
    return false;
  }
  s.visible = true;
  s.controls = BuildLayout(width, height);

  // Every finger currently on the screen, from every touch device.
  std::unordered_map<uint64_t, ImVec2> touches;
  int device_count = 0;
  if (SDL_TouchID* devices = SDL_GetTouchDevices(&device_count)) {
    for (int d = 0; d < device_count; ++d) {
      int finger_count = 0;
      if (SDL_Finger** fingers = SDL_GetTouchFingers(devices[d], &finger_count)) {
        for (int f = 0; f < finger_count; ++f) {
          const uint64_t key = (uint64_t(devices[d]) << 32) ^ uint64_t(fingers[f]->id);
          touches[key] = ImVec2(fingers[f]->x * width, fingers[f]->y * height);
        }
        SDL_free(fingers);
      }
    }
    SDL_free(devices);
  }

  for (auto it = s.fingers.begin(); it != s.fingers.end();) {
    it = touches.count(it->first) ? std::next(it) : s.fingers.erase(it);
  }
  bool stick_taken[2] = {false, false};
  for (const auto& [key, finger] : s.fingers) {
    if (finger.control >= 0 && s.controls[finger.control].kind == Kind::kStick) {
      stick_taken[s.controls[finger.control].index] = true;
    }
  }

  s.held.fill(false);
  bool stick_owned[2] = {false, false};
  for (const auto& [key, position] : touches) {
    auto found = s.fingers.find(key);
    if (found == s.fingers.end()) {
      // A finger belongs to what it first landed on until it lifts. Left stick
      // stays fixed at its default resting position; right stick spawns under
      // the finger (kept on screen) within its restricted upper-right zone.
      int control = HitTest(s.controls, position.x, position.y, width, height);
      if (control >= 0 && s.controls[control].kind == Kind::kStick) {
        const auto& stick = s.controls[control];
        if (stick_taken[stick.index]) {
          control = -1;
        } else {
          stick_taken[stick.index] = true;
          s.stick_origin[stick.index] = stick.index == 0
              ? ImVec2(stick.x, stick.y)
              : ImVec2(std::clamp(position.x, stick.r, width - stick.r),
                       std::clamp(position.y, stick.r, height - stick.r));
        }
      }
      found = s.fingers.emplace(key, Finger{control}).first;
    }
    const int control_index = found->second.control;
    if (control_index < 0) continue;
    const Control& control = s.controls[control_index];
    s.held[control_index] = true;
    if (control.kind != Kind::kStick) continue;
    const ImVec2 origin =
        control.index == 0 ? ImVec2(control.x, control.y) : s.stick_origin[1];
    float x = (position.x - origin.x) / (control.r * 0.85f);
    float y = (position.y - origin.y) / (control.r * 0.85f);
    const float length = std::hypot(x, y);
    if (length > 1.0f) {
      x /= length;
      y /= length;
    }
    s.stick_x[control.index] = x;
    s.stick_y[control.index] = y;
    stick_owned[control.index] = true;
  }
  for (int i = 0; i < 2; ++i) {
    if (!stick_owned[i]) s.stick_x[i] = s.stick_y[i] = 0.0f;
  }

  if (draw && font && font_size > 0.0f) Draw(draw, font, font_size, s);
  return true;
}

bool ReadGamepadTouchOverlay(uint32_t user, rex::input::X_INPUT_GAMEPAD* output) noexcept {
  if (!output || user != 0) return false;
  const TouchContextSnapshot context = GetTouchContextSnapshot();
  uint16_t buttons = 0;
  uint8_t triggers[2] = {0, 0};
  float stick_x[2] = {0.0f, 0.0f};
  float stick_y[2] = {0.0f, 0.0f};
  {
    auto& s = state();
    std::lock_guard lock(s.mutex);
    if (!s.visible) return false;
    for (size_t i = 0; i < s.controls.size(); ++i) {
      const auto& control = s.controls[i];
      if (!s.held[i]) continue;
      if (control.kind == Kind::kTrigger) {
        triggers[control.index] = 255;
      } else if (control.kind != Kind::kStick) {
        buttons |= control.button;
      }
    }
    stick_x[0] = s.stick_x[0];
    stick_x[1] = s.stick_x[1];
    stick_y[0] = s.stick_y[0];
    stick_y[1] = s.stick_y[1];
  }
  const bool on_foot_gameplay =
      context.valid && context.gameplay_allowed &&
      context.base_mode == ContextTouchMode::kOnFoot;
  const bool aiming_on_foot =
      on_foot_gameplay && (triggers[0] > kAimTriggerThreshold || context.aiming);
  const float right_sensitivity =
      aiming_on_foot ? kRightStickAimSensitivity : kRightStickDefaultSensitivity;
  // Radial dead zone per stick; screen Y points down, the pad's up.
  const auto stick = [&](int i, int16_t* x_out, int16_t* y_out, float sensitivity) {
    const float x = stick_x[i], y = stick_y[i];
    const float length = std::hypot(x, y);
    if (length < kDeadZone) {
      *x_out = *y_out = 0;
      return;
    }
    const float scale =
        std::min((length - kDeadZone) / (1.0f - kDeadZone), 1.0f) / length * sensitivity;
    *x_out = int16_t(std::clamp(x * scale, -1.0f, 1.0f) * 32767.0f);
    *y_out = int16_t(std::clamp(-y * scale, -1.0f, 1.0f) * 32767.0f);
  };
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
  stick(0, &lx, &ly, 1.0f);
  stick(1, &rx, &ry, right_sensitivity);
  *output = {};
  output->buttons = buttons;
  output->left_trigger = triggers[0];
  output->right_trigger = triggers[1];
  output->thumb_lx = lx;
  output->thumb_ly = ly;
  output->thumb_rx = rx;
  output->thumb_ry = ry;
  return true;
}

}  // namespace gta4::input
