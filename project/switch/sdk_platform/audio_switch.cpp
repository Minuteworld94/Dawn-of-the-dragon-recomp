// Sound for the reXglue runtime on the Nintendo Switch (WORK_LOG 166). Phase 2: silent.
//   - SwitchAudioSystem: the SDK's audio system with a driver that plays nothing but takes the
//     game's audio frames at the pace of a real device (256 samples at 48 kHz: one frame every
//     5.33 ms). The game's sound engine therefore runs - and costs CPU - as it will once there is
//     sound (phase 4: audren output).
//   - XmaContext: the XMA decoder's contexts without FFmpeg (not built for the Switch yet). Enabled
//     contexts are accepted and produce no samples; the SDK's XmaDecoder (register file, context
//     allocation) runs unchanged on top of them.
#include <rex/audio/audio_driver.h>
#include <rex/audio/audio_system.h>
#include <rex/audio/xma/context.h>
#include <rex/logging.h>
#include <rex/thread.h>

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <memory>
#include <thread>

namespace rex::audio {
namespace {

class SilentDriver : public AudioDriver {
 public:
  SilentDriver(memory::Memory* memory, rex::thread::Semaphore* semaphore)
      : AudioDriver(memory), semaphore_(semaphore), thread_([this] { Run(); }) {}
  ~SilentDriver() override {
    running_ = false;
    if (thread_.joinable()) thread_.join();
  }
  void SubmitFrame(uint32_t samples_ptr) override {
    (void)samples_ptr;
    queued_.fetch_add(1, std::memory_order_acq_rel);
  }

 private:
  // One frame "played" per device period: its slot is handed back to the game's audio callback.
  void Run() {
    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::nanoseconds(1000000000ll * 256 / 48000);
    auto next = Clock::now() + period;
    while (running_) {
      std::this_thread::sleep_until(next);
      next += period;
      if (Clock::now() - next > std::chrono::milliseconds(100)) next = Clock::now() + period;  // after a stall
      uint32_t q = queued_.load(std::memory_order_acquire);
      while (q && !queued_.compare_exchange_weak(q, q - 1, std::memory_order_acq_rel)) {
      }
      if (q) semaphore_->Release(1, nullptr);
    }
  }

  rex::thread::Semaphore* semaphore_;
  std::atomic<uint32_t> queued_{0};
  std::atomic<bool> running_{true};
  std::thread thread_;
};

class SwitchAudioSystem : public AudioSystem {
 public:
  explicit SwitchAudioSystem(runtime::FunctionDispatcher* function_dispatcher) : AudioSystem(function_dispatcher) {}

 protected:
  X_STATUS CreateDriver(size_t index, rex::thread::Semaphore* semaphore, AudioDriver** out_driver) override {
    (void)index;
    *out_driver = new SilentDriver(memory(), semaphore);
    return X_STATUS_SUCCESS;
  }
  void DestroyDriver(AudioDriver* driver) override { delete driver; }
};

}  // namespace

std::unique_ptr<AudioSystem> CreateSwitchAudioSystem(runtime::FunctionDispatcher* function_dispatcher) {
  return std::make_unique<SwitchAudioSystem>(function_dispatcher);
}

// ---- XMA contexts without a decoder ----
XmaContext::XmaContext() : work_completion_event_(rex::thread::Event::CreateAutoResetEvent(false)) {}

XmaContext::~XmaContext() = default;

int XmaContext::Setup(uint32_t id, memory::Memory* memory, uint32_t guest_ptr) {
  id_ = id;
  memory_ = memory;
  guest_ptr_ = guest_ptr;
  return 0;
}

bool XmaContext::Work() {
  if (!is_allocated() || !is_enabled()) return false;
  std::lock_guard<std::mutex> lock(lock_);
  set_is_enabled(false);
  return true;  // nothing decoded: the context stays as the game set it up
}

void XmaContext::Enable() {
  std::lock_guard<std::mutex> lock(lock_);
  set_is_enabled(true);
}

bool XmaContext::Block(bool poll) {
  if (poll) {
    if (!lock_.try_lock()) return false;
  } else {
    lock_.lock();
  }
  lock_.unlock();
  return true;
}

// A reset context: no valid buffers, offsets back at the start.
void XmaContext::Clear() {
  std::lock_guard<std::mutex> lock(lock_);
  uint8_t* context_ptr = memory()->TranslateVirtual(guest_ptr());
  XMA_CONTEXT_DATA data(context_ptr);
  data.input_buffer_0_valid = 0;
  data.input_buffer_1_valid = 0;
  data.output_buffer_valid = 0;
  data.input_buffer_read_offset = kBitsPerPacketHeader;
  data.output_buffer_read_offset = 0;
  data.output_buffer_write_offset = 0;
  data.Store(context_ptr);
}

void XmaContext::Disable() {
  std::lock_guard<std::mutex> lock(lock_);
  set_is_enabled(false);
}

void XmaContext::Release() {
  std::lock_guard<std::mutex> lock(lock_);
  set_is_enabled(false);
  set_is_allocated(false);
}

}  // namespace rex::audio

// The XMA decoder hands FFmpeg its log callback at start-up (ffmpeg_stub/libavutil/log.h).
extern "C" void av_log_set_callback(void (*callback)(void*, int, const char*, va_list)) { (void)callback; }
