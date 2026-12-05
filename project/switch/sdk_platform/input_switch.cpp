// Controllers on the Nintendo Switch (WORK_LOG 166): Joy-Cons (handheld or detached as one pad) or a
// Pro Controller through libnx, as the game's Xbox 360 controller 1.
//
// Face buttons (the user's choice, WORK_LOG 167): in the menus by letter, the Switch's own way
// (A on the right = confirm, B at the bottom = back); in gameplay (menu 0x24) by position, the Xbox
// 360's layout: bottom = A, right = B, left = X, top = Y. A face button held while the layout
// changes (Resume pressed in the pause menu, say) counts as up until it is let go.
// L / R = LB / RB, ZL / ZR = LT / RT (fully pressed), + = Start, - = Back, stick clicks = L3 / R3.
// The game's menus also read keystroke events (XInputGetKeystroke): they are made here from the
// changes in the pad, one per call, like the Xbox does.
// Controller 1 always reads as connected (no "reconnect the controller" stop while Joy-Cons are
// being attached).
#include <rex/input/input_driver.h>

#include <switch.h>

#include <cstring>
#include <memory>
#include <mutex>

namespace spyro {
int CurrentMenuId();  // spyro_hooks.cpp: 0x24 = in the level, no menu open
}

namespace rex::input {
namespace {

constexpr DeviceId kSwitchPad = static_cast<DeviceId>(0x4E585031);  // "NXP1"

// Xbox button bits (X_INPUT_GAMEPAD_*) for the Switch buttons other than A / B / X / Y.
struct ButtonMap {
  u64 nx;
  uint16_t xbox;
};
constexpr ButtonMap kButtons[] = {
    {HidNpadButton_Up, 0x0001},    {HidNpadButton_Down, 0x0002},   {HidNpadButton_Left, 0x0004},
    {HidNpadButton_Right, 0x0008}, {HidNpadButton_Plus, 0x0010},   {HidNpadButton_Minus, 0x0020},
    {HidNpadButton_StickL, 0x0040}, {HidNpadButton_StickR, 0x0080}, {HidNpadButton_L, 0x0100},
    {HidNpadButton_R, 0x0200},
};
constexpr u64 kFaceButtons = HidNpadButton_A | HidNpadButton_B | HidNpadButton_X | HidNpadButton_Y;
// Face buttons: [0] menus, by letter; [1] gameplay, by position (Xbox A is the bottom button).
constexpr ButtonMap kFaces[2][4] = {
    {{HidNpadButton_A, 0x1000}, {HidNpadButton_B, 0x2000}, {HidNpadButton_X, 0x4000}, {HidNpadButton_Y, 0x8000}},
    {{HidNpadButton_B, 0x1000}, {HidNpadButton_A, 0x2000}, {HidNpadButton_Y, 0x4000}, {HidNpadButton_X, 0x8000}},
};

// Keystroke events: one bit per key of the "digital" pad (buttons, triggers, left stick directions)
// and its Xbox virtual key (VK_PAD_*).
struct KeyMap {
  uint32_t bit;
  uint16_t vk;
};
constexpr uint32_t kBitLT = 1u << 16, kBitRT = 1u << 17, kBitLSUp = 1u << 18, kBitLSDown = 1u << 19,
                   kBitLSRight = 1u << 20, kBitLSLeft = 1u << 21;
constexpr KeyMap kKeys[] = {
    {0x1000, 0x5800}, {0x2000, 0x5801}, {0x4000, 0x5802}, {0x8000, 0x5803}, {0x0200, 0x5804},
    {0x0100, 0x5805}, {kBitLT, 0x5806}, {kBitRT, 0x5807}, {0x0001, 0x5810}, {0x0002, 0x5811},
    {0x0004, 0x5812}, {0x0008, 0x5813}, {0x0010, 0x5814}, {0x0020, 0x5815}, {0x0040, 0x5816},
    {0x0080, 0x5817}, {kBitLSUp, 0x5820}, {kBitLSDown, 0x5821}, {kBitLSRight, 0x5822}, {kBitLSLeft, 0x5823},
};

struct PadNow {
  uint16_t buttons = 0;
  uint8_t lt = 0, rt = 0;
  int16_t lx = 0, ly = 0, rx = 0, ry = 0;
  bool operator==(const PadNow& o) const {
    return buttons == o.buttons && lt == o.lt && rt == o.rt && lx == o.lx && ly == o.ly && rx == o.rx && ry == o.ry;
  }
};

int16_t Axis(s32 v) { return static_cast<int16_t>(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }

class SwitchInputDriver : public InputDriver {
 public:
  SwitchInputDriver() : InputDriver(nullptr, 0) {}

  X_STATUS Setup() override {
    padInitializeDefault(&pad_);  // handheld Joy-Cons + controller 1 (padConfigureInput: main_switch.cpp)
    return X_STATUS_SUCCESS;
  }

  void EnumerateDevices(std::vector<DeviceInfo>& out) override {
    DeviceInfo info;
    info.id = kSwitchPad;
    info.name = "Switch controller";
    info.subtype = 0x01;  // gamepad
    out.push_back(info);
  }

  X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE* out_state) override {
    if (id != kSwitchPad) return X_ERROR_DEVICE_NOT_CONNECTED;
    std::lock_guard<std::mutex> lock(mutex_);
    PadNow p = Read();
    if (!(p == last_)) {
      last_ = p;
      ++packet_;
    }
    if (out_state) {
      out_state->packet_number = packet_;
      out_state->gamepad.buttons = p.buttons;
      out_state->gamepad.left_trigger = p.lt;
      out_state->gamepad.right_trigger = p.rt;
      out_state->gamepad.thumb_lx = p.lx;
      out_state->gamepad.thumb_ly = p.ly;
      out_state->gamepad.thumb_rx = p.rx;
      out_state->gamepad.thumb_ry = p.ry;
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT GetDeviceCapabilities(DeviceId id, uint32_t flags, X_INPUT_CAPABILITIES* out_caps) override {
    (void)flags;
    if (id != kSwitchPad) return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out_caps) {
      std::memset(out_caps, 0, sizeof(*out_caps));
      out_caps->type = 0x01;      // gamepad
      out_caps->sub_type = 0x01;  // standard controller
      out_caps->gamepad.buttons = 0xF3FF;
      out_caps->gamepad.left_trigger = 0xFF;
      out_caps->gamepad.right_trigger = 0xFF;
      out_caps->gamepad.thumb_lx = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_ly = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_rx = static_cast<int16_t>(0x7FFF);
      out_caps->gamepad.thumb_ry = static_cast<int16_t>(0x7FFF);
    }
    return X_ERROR_SUCCESS;
  }

  X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION* vibration) override {
    (void)vibration;
    return id == kSwitchPad ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;  // rumble: phase 4
  }

  X_RESULT GetDeviceKeystroke(DeviceId id, uint32_t flags, X_INPUT_KEYSTROKE* out_keystroke) override {
    (void)flags;
    if (id != kSwitchPad) return X_ERROR_DEVICE_NOT_CONNECTED;
    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t now = Digital(Read());
    uint32_t changed = now ^ reported_;
    for (const KeyMap& k : kKeys) {
      if (!(changed & k.bit)) continue;
      bool down = (now & k.bit) != 0;
      reported_ = down ? reported_ | k.bit : reported_ & ~k.bit;
      if (out_keystroke) {
        std::memset(out_keystroke, 0, sizeof(*out_keystroke));
        out_keystroke->virtual_key = k.vk;
        out_keystroke->flags = down ? 0x0001 : 0x0002;  // key down / key up
        out_keystroke->user_index = 0;
      }
      return X_ERROR_SUCCESS;
    }
    return X_ERROR_EMPTY;
  }

 private:
  PadNow Read() {
    padUpdate(&pad_);
    u64 held = padGetButtons(&pad_);
    PadNow p;
    for (const ButtonMap& b : kButtons)
      if (held & b.nx) p.buttons |= b.xbox;
    const int layout = spyro::CurrentMenuId() == 0x24 ? 1 : 0;
    if (layout != layout_) {
      layout_ = layout;
      ignored_ = held & kFaceButtons;  // still down from the other layout: up until let go
    }
    ignored_ &= held;
    for (const ButtonMap& b : kFaces[layout])
      if (held & ~ignored_ & b.nx) p.buttons |= b.xbox;
    p.lt = (held & HidNpadButton_ZL) ? 255 : 0;
    p.rt = (held & HidNpadButton_ZR) ? 255 : 0;
    HidAnalogStickState l = padGetStickPos(&pad_, 0), r = padGetStickPos(&pad_, 1);
    p.lx = Axis(l.x);
    p.ly = Axis(l.y);
    p.rx = Axis(r.x);
    p.ry = Axis(r.y);
    return p;
  }

  // Buttons + triggers + left stick pushed past half way, as keystroke bits.
  static uint32_t Digital(const PadNow& p) {
    uint32_t d = p.buttons;
    if (p.lt > 128) d |= kBitLT;
    if (p.rt > 128) d |= kBitRT;
    if (p.ly > 16384) d |= kBitLSUp;
    if (p.ly < -16384) d |= kBitLSDown;
    if (p.lx > 16384) d |= kBitLSRight;
    if (p.lx < -16384) d |= kBitLSLeft;
    return d;
  }

  std::mutex mutex_;
  PadState pad_{};
  PadNow last_;
  uint32_t packet_ = 1;
  uint32_t reported_ = 0;
  int layout_ = 0;   // index into kFaces
  u64 ignored_ = 0;  // face buttons held across a layout change
};

}  // namespace

std::unique_ptr<InputDriver> CreateSwitchInputDriver(uint8_t index) {
  (void)index;
  return std::make_unique<SwitchInputDriver>();
}

}  // namespace rex::input
