// StackLinux daemon - keymapping engine (pure host-side logic, no I/O).
//
// Translates host key / mouse / gamepad events into touch / key actions for the
// Android instance according to a JSON keymap profile. All functions are
// synchronous, allocation-light and deterministic (no sleeps, no I/O) so input
// translation stays in the microsecond range.
//
// Binding modes:
//   tap         - key press -> tap at (x,y)
//   repeat_tap  - key hold  -> tap at (x,y) every interval_ms
//   dpad        - key is "Up"/"Down"/"Left"/"Right" -> hold-tap at (x,y) +- radius
//   aim         - FPS mouse-look: key toggles/holds aim mode, mouse motion moves
//                 the aim cursor (sensitivity = fraction of screen per pixel),
//                 left mouse button taps at the aim cursor
//   cast        - MOBA skill-shot: key down anchors at (x,y), mouse motion aims,
//                 key up drags from (x,y) to the aimed point
//   macro       - key press runs the step list (tap / swipe / key / wait)
//   gamepad     - key is a gamepad button id (GpA, GpB, GpX, GpY, GpL1, GpR1,
//                 GpL2, GpR2, GpSelect, GpStart, GpL3, GpR3); behaves like tap
#pragma once
#include "util.hpp"

namespace sl {

struct Action {
  std::string kind;  // tap | swipe | hold | release | key | text
  double x = 0, y = 0;     // normalized 0..1 (tap/hold: position; swipe: start; release: move-to)
  double x2 = 0, y2 = 0;   // swipe end
  int duration_ms = 30;
  std::string key;   // android key name for kind=key
  std::string text;  // kind=text
  std::string cursor; // pointer id: "0" (default), "aim", "cast", "dpad"
};

struct Binding {
  std::string key;        // trigger: "W", "Space", "F1", "Mouse1", "MouseRight", "GpA" ...
  std::string mode = "tap";
  double x = 0.5, y = 0.5;        // normalized anchor
  double radius = 0.07;           // dpad radius (fraction of min(w,h))
  int interval_ms = 60;           // repeat_tap / dpad hold repeat
  int duration_ms = 30;           // tap hold time
  double sensitivity = 0.0025;    // aim / cast: normalized screen per mouse pixel
  double max_offset = 0.35;       // cast: max drag distance (normalized)
  std::vector<Action> steps;      // macro
};

struct Keymap {
  std::string name = "default";
  std::string game;
  std::vector<Binding> bindings;
};

class KeymapEngine {
 public:
  void set_keymap(const Keymap& km) { km_ = km; t0_ = now_ms(); held_.clear(); macros_.clear(); }
  const Keymap& keymap() const { return km_; }
  void set_screen(int w, int h) { w_ = w; h_ = h; }
  int screen_w() const { return w_; }
  int screen_h() const { return h_; }
  void reset() { held_.clear(); macros_.clear(); aim_active_ = false; aim_x_ = 0.5; aim_y_ = 0.5; }

  // key: key id; returns actions appended to out.
  void key_down(const std::string& key, std::vector<Action>& out) {
    for (const auto& b : km_.bindings) {
      if (b.key != key) continue;
      if (held_.count(key)) {
        if (b.mode == "aim" && b.interval_ms == 0 && aim_toggle_) { aim_active_ = !aim_active_; }
        continue;
      }
      if (b.mode == "tap" || b.mode == "gamepad") {
        out.push_back(make_tap(b.x, b.y, b.duration_ms));
      } else if (b.mode == "repeat_tap") {
        Held h; h.binding = &b; h.last_ms = now_ms(); h.next_ms = h.last_ms + b.interval_ms;
        held_[key] = h;
        out.push_back(make_tap(b.x, b.y, b.duration_ms));
      } else if (b.mode == "dpad") {
        Held h; h.binding = &b; h.last_ms = now_ms(); h.next_ms = h.last_ms + b.interval_ms;
        held_[key] = h;
        out.push_back(dpad_tap(b, key));
      } else if (b.mode == "aim") {
        Held h; h.binding = &b;
        h.aim_toggle = (b.interval_ms == 0);  // interval_ms==0 => toggle mode
        held_[key] = h;
        if (h.aim_toggle) {
          aim_toggle_ = true;
          aim_active_ = !aim_active_;
          if (aim_active_) { aim_x_ = b.x; aim_y_ = b.y; }
        } else {
          aim_active_ = true;
          aim_x_ = b.x; aim_y_ = b.y;
        }
      } else if (b.mode == "cast") {
        Held h; h.binding = &b; h.last_ms = now_ms();
        held_[key] = h;
        Action a; a.kind = "hold"; a.x = b.x; a.y = b.y; a.duration_ms = 0; a.cursor = "cast";
        out.push_back(a);
      } else if (b.mode == "macro") {
        schedule_macro(b);
      }
    }
  }

  void key_up(const std::string& key, std::vector<Action>& out) {
    auto it = held_.find(key);
    if (it == held_.end()) return;
    Held h = it->second;
    held_.erase(it);
    const Binding& b = *h.binding;
    if (b.mode == "cast") {
      double dx = clampd(h.dx, -b.max_offset, b.max_offset);
      double dy = clampd(h.dy, -b.max_offset, b.max_offset);
      Action a; a.kind = "release"; a.x = clamp01(b.x + dx); a.y = clamp01(b.y + dy);
      a.x2 = a.x; a.y2 = a.y; a.duration_ms = 20; a.cursor = "cast";
      out.push_back(a);
    } else if (b.mode == "aim" && !h.aim_toggle) {
      aim_active_ = false;
    }
  }

  // Mouse motion in host pixels. Returns true when the aim cursor moved.
  bool mouse_move(double dx, double dy, std::vector<Action>& out) {
    (void)out;
    if (held_casts_.empty() && !aim_active_) return false;
    bool moved = false;
    if (aim_active_) {
      double s = aim_sensitivity();
      aim_x_ = clamp01(aim_x_ + dx * s);
      aim_y_ = clamp01(aim_y_ + dy * s);
      moved = true;
    }
    for (auto& kv : held_) {
      if (kv.second.binding->mode == "cast") {
        double s = kv.second.binding->sensitivity * 2.0;
        kv.second.dx += dx * s;
        kv.second.dy += dy * s;
        moved = true;
      }
    }
    return moved;
  }

  // Mouse button ("Mouse1" = left, "Mouse2" = right).
  void mouse_button(const std::string& btn, bool down, std::vector<Action>& out) {
    const Binding* b = nullptr;
    for (const auto& kb : km_.bindings)
      if (kb.key == btn) { b = &kb; break; }
    if (b) {
      if (down) key_down(btn, out); else key_up(btn, out);
      return;
    }
    if (btn == "Mouse1" && down && aim_active_) {
      out.push_back(make_tap(aim_x_, aim_y_, 30));
    }
  }

  // Call periodically (e.g. every 4 ms) to emit repeat taps and macro steps.
  void tick(std::vector<Action>& out) {
    int64_t t = now_ms();
    for (auto& kv : held_) {
      Held& h = kv.second;
      const Binding& b = *h.binding;
      if ((b.mode == "repeat_tap" || b.mode == "dpad") && b.interval_ms > 0 && t >= h.next_ms) {
        h.next_ms = t + b.interval_ms;
        out.push_back(b.mode == "dpad" ? dpad_tap(b, kv.first) : make_tap(b.x, b.y, b.duration_ms));
      }
    }
    // macro steps whose due time has passed
    for (size_t i = 0; i < macros_.size();) {
      if (t >= macros_[i].due_ms) {
        if (macros_[i].index < macros_[i].steps.size()) {
          const Action& a = macros_[i].steps[macros_[i].index];
          out.push_back(a);
          int wait = a.kind == "swipe" ? a.duration_ms + 10 : (a.kind == "wait" ? 0 : (a.kind == "tap" ? a.duration_ms + 10 : 15));
          macros_[i].index++;
          macros_[i].due_ms = t + std::max(0, std::max(wait, a.duration_ms > 0 && a.kind == "wait" ? a.duration_ms : wait));
        } else {
          macros_.erase(macros_.begin() + (long)i);
          continue;
        }
      }
      i++;
    }
  }

  // Overlay state.
  bool aim_active() const { return aim_active_; }
  double aim_x() const { return aim_x_; }
  double aim_y() const { return aim_y_; }

 private:
  struct Held {
    const Binding* binding = nullptr;
    int64_t last_ms = 0, next_ms = 0;
    double dx = 0, dy = 0;
    bool aim_toggle = false;
  };
  struct MacroRun {
    std::vector<Action> steps;
    size_t index = 0;
    int64_t due_ms = 0;
  };
  Keymap km_;
  std::map<std::string, Held> held_;
  std::map<std::string, int> held_casts_;  // unused cache kept for ABI simplicity
  std::vector<MacroRun> macros_;
  int w_ = 1024, h_ = 768;
  int64_t t0_ = 0;
  bool aim_active_ = false, aim_toggle_ = false;
  double aim_x_ = 0.5, aim_y_ = 0.5;

  static double clampd(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
  static double clamp01(double v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

  double aim_sensitivity() const {
    for (const auto& b : km_.bindings)
      if (b.mode == "aim") return b.sensitivity;
    return 0.0025;
  }
  static Action make_tap(double x, double y, int dur) {
    Action a; a.kind = "tap"; a.x = x; a.y = y; a.duration_ms = dur; a.cursor = "0"; return a;
  }
  Action dpad_tap(const Binding& b, const std::string& key) const {
    double r = b.radius * (w_ > 0 && h_ > 0 ? (double)std::min(w_, h_) / std::max(w_, h_) : 1.0);
    double dx = 0, dy = 0;
    if (key == "Up" || key == "DpadUp") dy = -b.radius;
    else if (key == "Down" || key == "DpadDown") dy = b.radius;
    else if (key == "Left" || key == "DpadLeft") dx = -r;
    else if (key == "Right" || key == "DpadRight") dx = r;
    return make_tap(clamp01(b.x + dx), clamp01(b.y + dy), b.duration_ms);
  }
  void schedule_macro(const Binding& b) {
    MacroRun m;
    m.steps = b.steps;
    m.index = 0;
    m.due_ms = now_ms();
    macros_.push_back(std::move(m));
  }
};

// JSON <-> keymap helpers.
inline Binding binding_from_json(const std::string& key, const std::string& mode, const void* obj);
}  // namespace sl
