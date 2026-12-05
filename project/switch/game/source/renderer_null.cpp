// Phase 2 of the Switch port (WORK_LOG 166): the plume renderer's interface with nothing drawn.
// The game runs as it does with plume on PC - no GPU emulation, its GPU fences retired by
// plume_hooks.cpp - and every Present counts a frame for the speed display (switch_stats).
// Phase 3 replaces this file with plume on deko3d.
#include "plume_renderer.h"
#include "switch_stats.h"

namespace spyro::plume_renderer {

void SetWindow(void*) {}
void SetClearColor(uint32_t) {}
void RegisterShader(uint32_t, uint64_t, bool, std::vector<uint16_t>, const uint8_t*, uint32_t) {}
void Draw(const DrawCall&) { switch_stats::CountDraw(); }
bool FillBufferDraw(DrawCall&, bool, uint32_t) { return true; }  // counted in Draw; nothing is read
void Present(uint8_t*, uint32_t) { switch_stats::OnFrame(); }
void Resolve(uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, float, uint32_t) {}
void ClearF(uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t, float, uint32_t) {}
void SetPredication(uint8_t*, uint32_t, uint32_t) {}
void SetRequestedViewport(float, float, float, float) {}
bool LoggingFrame() { return false; }
void RequestLogFrame() {}
void AddFlushTime(double) {}
std::string HangState() { return "Switch: no renderer yet"; }

}  // namespace spyro::plume_renderer
