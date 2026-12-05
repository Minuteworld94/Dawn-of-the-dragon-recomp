// plume on deko3d: the Nintendo Switch backend of our renderer (WORK_LOG 167).
//
// plume_renderer.cpp talks to the GPU only through plume's RenderInterface (TOOLS\src\plume
// plume_render_interface.h). This file implements the part of it the renderer uses, on deko3d
// (devkitPro's Switch GPU library), in the renderer's D3D12-style model:
//   - textures: one table of image descriptors and one of sampler descriptors, bound once per
//     frame; the shaders (project\switch\shaders\build_switch_shaders.py) read a texture through a
//     bindless handle = texture index | sampler index << 20, so the renderer's descriptor indices
//     are used unchanged.
//   - constants: the root descriptors 0-2 (vertex / pixel / shared constants) are uniform buffers
//     0-2 of both stages; the push constants are uniform buffer 3, updated inline in the command
//     list (dkCmdBufPushConstants), ordered with the draws.
//   - pipelines: deko3d has no pipeline objects - a pipeline is a set of state blocks bound
//     together (only those that differ from the last one).
//   - barriers: texture layout changes become deko3d barriers (full barrier + texture cache
//     invalidate) where a write must finish before a read / overwrite.
//   - the screen: a 1280x720 BGRA8 swapchain on the default window (the Switch port is 720p only).
// Not implemented (the renderer does not use them): compute, ray tracing, queries, formatted views.
//
// Verified so far: compiles. Behaviour on the console: see WORK_LOG 167.

#include <switch.h>
#include <deko3d.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging.h>

#include "plume_render_interface.h"

namespace plume {
namespace {

uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

// Test switches (env.txt on the SD card), in case the first runs on the console show the picture
// upside down (SPYRO_NX_FLIPY=1: viewports flipped) or inside out (SPYRO_NX_FLIPFACE=1: front
// faces swapped). Both are expected to be unneeded: deko3d's default origin and winding are
// Vulkan's, which the shaders and plume's Vulkan backend already follow. Read at first use (after
// main_switch.cpp has loaded env.txt).
bool FlipY() {
  static const bool v = std::getenv("SPYRO_NX_FLIPY") != nullptr;
  return v;
}
bool FlipFace() {
  static const bool v = std::getenv("SPYRO_NX_FLIPFACE") != nullptr;
  return v;
}

void DebugCallback(void*, const char* context, DkResult result, const char* message) {
  static std::atomic<int> s_count{0};
  if (s_count.fetch_add(1) < 200)
    REXLOG_ERROR("[deko3d] {}: {} (result {})", context ? context : "?", message ? message : "", int(result));
}

// ---- GPU memory ---------------------------------------------------------------------------------
// Memory blocks are carved up first-fit (offset -> size free lists); big requests get a block of
// their own. Used from the render thread only, locked anyway.
class MemPool {
 public:
  struct Alloc {
    DkMemBlock block = nullptr;
    uint32_t offset = 0, size = 0;
    int32_t chunk = -1;  // -1 = a block of its own
  };

  void Init(DkDevice device, uint32_t flags, uint32_t chunk_size, const char* name) {
    device_ = device;
    flags_ = flags;
    chunk_size_ = chunk_size;
    name_ = name;
  }

  bool Allocate(uint32_t size, uint32_t align, Alloc& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    size = std::max<uint32_t>(size, 1);
    if (size >= chunk_size_ / 2) {
      DkMemBlock block = Create(AlignUp(size, DK_MEMBLOCK_ALIGNMENT));
      if (!block) return false;
      out = {block, 0, size, -1};
      return true;
    }
    for (size_t i = 0; i < chunks_.size(); ++i)
      if (TryChunk(int32_t(i), size, align, out)) return true;
    Chunk c;
    c.block = Create(chunk_size_);
    if (!c.block) return false;
    c.free[0] = chunk_size_;
    chunks_.push_back(std::move(c));
    return TryChunk(int32_t(chunks_.size() - 1), size, align, out);
  }

  void Free(const Alloc& a) {
    if (!a.block) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (a.chunk < 0) {
      dkMemBlockDestroy(a.block);
      return;
    }
    auto& free = chunks_[a.chunk].free;
    auto it = free.emplace(a.offset, a.size).first;
    auto next = std::next(it);
    if (next != free.end() && it->first + it->second == next->first) {
      it->second += next->second;
      free.erase(next);
    }
    if (it != free.begin()) {
      auto prev = std::prev(it);
      if (prev->first + prev->second == it->first) {
        prev->second += it->second;
        free.erase(it);
      }
    }
  }

 private:
  struct Chunk {
    DkMemBlock block = nullptr;
    std::map<uint32_t, uint32_t> free;
  };

  DkMemBlock Create(uint32_t size) {
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, device_, size);
    maker.flags = flags_;
    DkMemBlock block = dkMemBlockCreate(&maker);
    if (!block) REXLOG_ERROR("[deko3d] out of GPU memory: {} KB for {}", size / 1024, name_);
    return block;
  }

  bool TryChunk(int32_t index, uint32_t size, uint32_t align, Alloc& out) {
    Chunk& c = chunks_[index];
    for (auto it = c.free.begin(); it != c.free.end(); ++it) {
      uint32_t start = AlignUp(it->first, align);
      uint32_t off = it->first, len = it->second;
      if (uint64_t(start) + size > uint64_t(off) + len) continue;
      c.free.erase(it);
      if (start > off) c.free[off] = start - off;
      if (start + size < off + len) c.free[start + size] = off + len - (start + size);
      out = {c.block, start, size, index};
      return true;
    }
    return false;
  }

  DkDevice device_ = nullptr;
  uint32_t flags_ = 0, chunk_size_ = 0;
  const char* name_ = "";
  std::vector<Chunk> chunks_;
  std::mutex mutex_;
};

uint8_t* CpuAddr(const MemPool::Alloc& a) { return static_cast<uint8_t*>(dkMemBlockGetCpuAddr(a.block)) + a.offset; }
DkGpuAddr GpuAddr(const MemPool::Alloc& a) { return dkMemBlockGetGpuAddr(a.block) + a.offset; }

// ---- formats ------------------------------------------------------------------------------------
DkImageFormat ToDkFormat(RenderFormat f) {
  switch (f) {
    case RenderFormat::R8_UNORM: return DkImageFormat_R8_Unorm;
    case RenderFormat::R8G8_UNORM: return DkImageFormat_RG8_Unorm;
    case RenderFormat::R8G8B8A8_UNORM: return DkImageFormat_RGBA8_Unorm;
    case RenderFormat::B8G8R8A8_UNORM: return DkImageFormat_BGRA8_Unorm;
    case RenderFormat::R16_UNORM: return DkImageFormat_R16_Unorm;
    case RenderFormat::R16G16_UNORM: return DkImageFormat_RG16_Unorm;
    case RenderFormat::R16G16_FLOAT: return DkImageFormat_RG16_Float;
    case RenderFormat::R16G16B16A16_UNORM: return DkImageFormat_RGBA16_Unorm;
    case RenderFormat::R16G16B16A16_FLOAT: return DkImageFormat_RGBA16_Float;
    case RenderFormat::R32_FLOAT: return DkImageFormat_R32_Float;
    case RenderFormat::R32G32_FLOAT: return DkImageFormat_RG32_Float;
    case RenderFormat::D32_FLOAT: return DkImageFormat_ZF32;
    case RenderFormat::BC1_UNORM: return DkImageFormat_RGBA_BC1;
    case RenderFormat::BC2_UNORM: return DkImageFormat_RGBA_BC2;
    case RenderFormat::BC3_UNORM: return DkImageFormat_RGBA_BC3;
    case RenderFormat::BC4_UNORM: return DkImageFormat_R_BC4_Unorm;
    case RenderFormat::BC5_UNORM: return DkImageFormat_RG_BC5_Unorm;
    default: {
      static std::atomic<int> s_logged{0};
      if (s_logged.fetch_add(1) < 16) REXLOG_ERROR("[deko3d] texture format {} not mapped - RGBA8 used", int(f));
      return DkImageFormat_RGBA8_Unorm;
    }
  }
}

// Bytes per row of a buffer footprint, worked out as plume's D3D12 backend does (rowWidth in
// pixels; compressed formats in whole 4x4 blocks).
uint32_t FootprintRowBytes(RenderFormat f, uint32_t row_width) {
  uint32_t block = RenderFormatBlockWidth(f);
  return (row_width + block - 1) / block * RenderFormatSize(f);
}

DkCompareOp ToDkCompare(RenderComparisonFunction f) {
  switch (f) {
    case RenderComparisonFunction::NEVER: return DkCompareOp_Never;
    case RenderComparisonFunction::LESS: return DkCompareOp_Less;
    case RenderComparisonFunction::EQUAL: return DkCompareOp_Equal;
    case RenderComparisonFunction::LESS_EQUAL: return DkCompareOp_Lequal;
    case RenderComparisonFunction::GREATER: return DkCompareOp_Greater;
    case RenderComparisonFunction::NOT_EQUAL: return DkCompareOp_NotEqual;
    case RenderComparisonFunction::GREATER_EQUAL: return DkCompareOp_Gequal;
    default: return DkCompareOp_Always;
  }
}

DkBlendFactor ToDkBlend(RenderBlend b) {
  switch (b) {
    case RenderBlend::ZERO: return DkBlendFactor_Zero;
    case RenderBlend::ONE: return DkBlendFactor_One;
    case RenderBlend::SRC_COLOR: return DkBlendFactor_SrcColor;
    case RenderBlend::INV_SRC_COLOR: return DkBlendFactor_InvSrcColor;
    case RenderBlend::SRC_ALPHA: return DkBlendFactor_SrcAlpha;
    case RenderBlend::INV_SRC_ALPHA: return DkBlendFactor_InvSrcAlpha;
    case RenderBlend::DEST_ALPHA: return DkBlendFactor_DstAlpha;
    case RenderBlend::INV_DEST_ALPHA: return DkBlendFactor_InvDstAlpha;
    case RenderBlend::DEST_COLOR: return DkBlendFactor_DstColor;
    case RenderBlend::INV_DEST_COLOR: return DkBlendFactor_InvDstColor;
    case RenderBlend::SRC_ALPHA_SAT: return DkBlendFactor_SrcAlphaSaturate;
    case RenderBlend::BLEND_FACTOR: return DkBlendFactor_ConstColor;
    case RenderBlend::INV_BLEND_FACTOR: return DkBlendFactor_InvConstColor;
    case RenderBlend::SRC1_COLOR: return DkBlendFactor_Src1Color;
    case RenderBlend::INV_SRC1_COLOR: return DkBlendFactor_InvSrc1Color;
    case RenderBlend::SRC1_ALPHA: return DkBlendFactor_Src1Alpha;
    case RenderBlend::INV_SRC1_ALPHA: return DkBlendFactor_InvSrc1Alpha;
    default: return DkBlendFactor_One;
  }
}

DkBlendOp ToDkBlendOp(RenderBlendOperation op) {
  switch (op) {
    case RenderBlendOperation::SUBTRACT: return DkBlendOp_Sub;
    case RenderBlendOperation::REV_SUBTRACT: return DkBlendOp_RevSub;
    case RenderBlendOperation::MIN: return DkBlendOp_Min;
    case RenderBlendOperation::MAX: return DkBlendOp_Max;
    default: return DkBlendOp_Add;
  }
}

DkWrapMode ToDkWrap(RenderTextureAddressMode m) {
  switch (m) {
    case RenderTextureAddressMode::MIRROR: return DkWrapMode_MirroredRepeat;
    case RenderTextureAddressMode::CLAMP: return DkWrapMode_ClampToEdge;
    case RenderTextureAddressMode::BORDER: return DkWrapMode_ClampToBorder;
    case RenderTextureAddressMode::MIRROR_ONCE: return DkWrapMode_MirrorClampToEdge;
    default: return DkWrapMode_Repeat;
  }
}

DkImageSwizzle ToDkSwizzle(RenderSwizzle s, DkImageSwizzle identity) {
  switch (s) {
    case RenderSwizzle::ZERO: return DkImageSwizzle_Zero;
    case RenderSwizzle::ONE: return DkImageSwizzle_One;
    case RenderSwizzle::R: return DkImageSwizzle_Red;
    case RenderSwizzle::G: return DkImageSwizzle_Green;
    case RenderSwizzle::B: return DkImageSwizzle_Blue;
    case RenderSwizzle::A: return DkImageSwizzle_Alpha;
    default: return identity;
  }
}

// Vertex element format -> deko3d attribute size / type.
bool ToDkVertexFormat(RenderFormat f, DkVtxAttribState& a) {
  a.isBgra = 0;
  switch (f) {
    case RenderFormat::R32_FLOAT: a.size = DkVtxAttribSize_1x32; a.type = DkVtxAttribType_Float; return true;
    case RenderFormat::R32G32_FLOAT: a.size = DkVtxAttribSize_2x32; a.type = DkVtxAttribType_Float; return true;
    case RenderFormat::R32G32B32_FLOAT: a.size = DkVtxAttribSize_3x32; a.type = DkVtxAttribType_Float; return true;
    case RenderFormat::R32G32B32A32_FLOAT: a.size = DkVtxAttribSize_4x32; a.type = DkVtxAttribType_Float; return true;
    case RenderFormat::R32_UINT: a.size = DkVtxAttribSize_1x32; a.type = DkVtxAttribType_Uint; return true;
    case RenderFormat::R32G32_UINT: a.size = DkVtxAttribSize_2x32; a.type = DkVtxAttribType_Uint; return true;
    case RenderFormat::R32G32B32_UINT: a.size = DkVtxAttribSize_3x32; a.type = DkVtxAttribType_Uint; return true;
    case RenderFormat::R32G32B32A32_UINT: a.size = DkVtxAttribSize_4x32; a.type = DkVtxAttribType_Uint; return true;
    case RenderFormat::R8G8B8A8_UNORM: a.size = DkVtxAttribSize_4x8; a.type = DkVtxAttribType_Unorm; return true;
    case RenderFormat::R8G8B8A8_UINT: a.size = DkVtxAttribSize_4x8; a.type = DkVtxAttribType_Uint; return true;
    case RenderFormat::B8G8R8A8_UNORM:
      a.size = DkVtxAttribSize_4x8;
      a.type = DkVtxAttribType_Unorm;
      a.isBgra = 1;
      return true;
    default: return false;
  }
}

DkPrimitive ToDkPrimitive(RenderPrimitiveTopology t) {
  switch (t) {
    case RenderPrimitiveTopology::POINT_LIST: return DkPrimitive_Points;
    case RenderPrimitiveTopology::LINE_LIST: return DkPrimitive_Lines;
    case RenderPrimitiveTopology::LINE_STRIP: return DkPrimitive_LineStrip;
    case RenderPrimitiveTopology::TRIANGLE_STRIP: return DkPrimitive_TriangleStrip;
    case RenderPrimitiveTopology::TRIANGLE_FAN: return DkPrimitive_TriangleFan;
    default: return DkPrimitive_Triangles;
  }
}

DkMsMode ToDkMsMode(uint32_t samples) {
  return samples >= 8 ? DkMsMode_8x : samples >= 4 ? DkMsMode_4x : samples >= 2 ? DkMsMode_2x : DkMsMode_1x;
}

// ---- objects ------------------------------------------------------------------------------------
struct DkoDevice;

struct DkoBuffer : RenderBuffer {
  DkoDevice* device = nullptr;
  MemPool::Alloc mem;
  uint64_t size = 0;
  uint8_t* cpu = nullptr;
  DkGpuAddr gpu = 0;
  ~DkoBuffer() override;
  void* map(uint32_t, const RenderRange*) override { return cpu; }
  void unmap(uint32_t, const RenderRange*) override {}
  std::unique_ptr<RenderBufferFormattedView> createBufferFormattedView(RenderFormat) override { return nullptr; }
  void setName(const std::string&) override {}
  uint64_t getDeviceAddress() const override { return gpu; }
};

struct DkoTextureView : RenderTextureView {
  DkImageView view{};
};

struct DkoTexture : RenderTexture {
  DkoDevice* device = nullptr;
  MemPool::Alloc mem;
  DkImageLayout layout{};
  DkImage image{};
  RenderTextureDesc desc;
  uint32_t samples = 1;
  RenderTextureLayout state = RenderTextureLayout::UNKNOWN;  // last layout the renderer asked for
  ~DkoTexture() override;

  DkImageView DefaultView() const {
    DkImageView v;
    dkImageViewDefaults(&v, &image);
    return v;
  }

  DkImageView MipView(uint32_t mip) const {
    DkImageView v = DefaultView();
    v.mipLevelOffset = uint8_t(mip);
    v.mipLevelCount = 1;
    return v;
  }

  uint32_t MipWidth(uint32_t mip) const { return std::max(1u, desc.width >> mip); }
  uint32_t MipHeight(uint32_t mip) const { return std::max(1u, desc.height >> mip); }

  std::unique_ptr<RenderTextureView> createTextureView(const RenderTextureViewDesc& d) const override {
    auto v = std::make_unique<DkoTextureView>();
    v->view = DefaultView();
    switch (d.dimension) {
      case RenderTextureViewDimension::TEXTURE_1D: v->view.type = DkImageType_1D; break;
      case RenderTextureViewDimension::TEXTURE_2D: v->view.type = samples > 1 ? DkImageType_2DMS : DkImageType_2D; break;
      case RenderTextureViewDimension::TEXTURE_3D: v->view.type = DkImageType_3D; break;
      case RenderTextureViewDimension::TEXTURE_CUBE: v->view.type = DkImageType_Cubemap; break;
      default: break;
    }
    // A depth buffer read as R32_FLOAT (depth Resolve) keeps its depth format: Z32F samples as a
    // float in .r anyway.
    bool depth_as_float = desc.format == RenderFormat::D32_FLOAT && d.format == RenderFormat::R32_FLOAT;
    if (d.format != RenderFormat::UNKNOWN && d.format != desc.format && !depth_as_float) v->view.format = ToDkFormat(d.format);
    v->view.mipLevelOffset = uint8_t(d.mipSlice);
    v->view.mipLevelCount = d.mipLevels == UINT32_MAX ? 0 : uint8_t(d.mipLevels);
    v->view.swizzle[0] = ToDkSwizzle(d.componentMapping.r, DkImageSwizzle_Red);
    v->view.swizzle[1] = ToDkSwizzle(d.componentMapping.g, DkImageSwizzle_Green);
    v->view.swizzle[2] = ToDkSwizzle(d.componentMapping.b, DkImageSwizzle_Blue);
    v->view.swizzle[3] = ToDkSwizzle(d.componentMapping.a, DkImageSwizzle_Alpha);
    return v;
  }

  void setName(const std::string&) override {}
};

struct DkoSampler : RenderSampler {
  DkSampler sampler{};
};

struct DkoShader : RenderShader {
  DkShader shader{};
  void setName(const std::string&) override {}
};

struct DkoPipeline : RenderPipeline {
  // Copies of the shaders (plain values; their code memory is never freed): the renderer frees
  // shader objects once their pipeline is built, as Vulkan / D3D12 allow. Pointers to the
  // freed objects bound garbage shader programs and faulted the GPU in test 4 (WORK_LOG 167).
  DkShader shader_data[2] = {};
  DkRasterizerState rasterizer{};
  DkMultisampleState multisample{};
  DkColorState color{};
  DkColorWriteState color_write{};
  DkBlendState blend{};
  DkDepthStencilState depth{};
  DkVtxAttribState attribs[DK_MAX_VERTEX_ATTRIBS] = {};
  uint32_t attrib_count = 0;
  DkVtxBufferState buffers[DK_MAX_VERTEX_BUFFERS] = {};
  uint32_t buffer_count = 0;
  DkPrimitive primitive = DkPrimitive_Triangles;
  void setName(const std::string&) override {}
  RenderPipelineProgram getProgram(const std::string&) const override { return {}; }
};

struct DkoPipelineLayout : RenderPipelineLayout {};

struct DkoFence : RenderCommandFence {
  DkFence fence{};
};

struct DkoSemaphore : RenderCommandSemaphore {};

struct DkoDescriptorSet : RenderDescriptorSet {
  DkoDevice* device = nullptr;
  MemPool::Alloc mem;
  uint8_t* cpu = nullptr;
  DkGpuAddr gpu = 0;
  uint32_t count = 0;
  bool samplers = false;
  ~DkoDescriptorSet() override;

  void setBuffer(uint32_t, const RenderBuffer*, uint64_t, const RenderBufferStructuredView*,
                 const RenderBufferFormattedView*) override {}

  void setTexture(uint32_t index, const RenderTexture* texture, RenderTextureLayout,
                  const RenderTextureView* view) override {
    if (samplers || index >= count || !texture) return;
    DkImageView v = view ? static_cast<const DkoTextureView*>(view)->view : static_cast<const DkoTexture*>(texture)->DefaultView();
    DkImageDescriptor d;
    dkImageDescriptorInitialize(&d, &v, false, false);
    std::memcpy(cpu + size_t(index) * sizeof(DkImageDescriptor), &d, sizeof(d));
  }

  void setSampler(uint32_t index, const RenderSampler* sampler) override {
    if (!samplers || index >= count || !sampler) return;
    DkSamplerDescriptor d;
    dkSamplerDescriptorInitialize(&d, &static_cast<const DkoSampler*>(sampler)->sampler);
    std::memcpy(cpu + size_t(index) * sizeof(DkSamplerDescriptor), &d, sizeof(d));
  }

  void setAccelerationStructure(uint32_t, const RenderAccelerationStructure*) override {}
};

struct DkoFramebuffer : RenderFramebuffer {
  DkImageView colors[DK_MAX_RENDER_TARGETS] = {};
  uint32_t color_count = 0;
  DkImageView depth{};
  bool has_depth = false;
  uint32_t width = 0, height = 0;
  uint32_t getWidth() const override { return width; }
  uint32_t getHeight() const override { return height; }
};

constexpr uint32_t kPushUboSize = 0x100;      // uniform buffer 3 (setGraphicsPushConstants)
constexpr uint32_t kCmdChunkSize = 4u << 20;  // command memory per chunk

struct DkoDevice : RenderDevice {
  DkDevice dev = nullptr;
  MemPool images, buffers;
  std::vector<DkMemBlock> code_blocks;
  uint32_t code_used = 0, code_size = 0;
  MemPool::Alloc push_ubo;
  DkGpuAddr push_ubo_gpu = 0;
  std::vector<std::unique_ptr<DkoTexture>> resolve_scratch;  // MSAA resolves go through these
  RenderDeviceCapabilities caps;
  RenderDeviceDescription description;

  bool Init() {
    DkDeviceMaker maker;
    dkDeviceMakerDefaults(&maker);  // depth 0..1, origin upper left: as Vulkan / D3D12
    maker.cbDebug = DebugCallback;
    dev = dkDeviceCreate(&maker);
    if (!dev) return false;
    images.Init(dev, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, 64u << 20, "textures");
    buffers.Init(dev, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, 16u << 20, "buffers");
    if (!buffers.Allocate(kPushUboSize, DK_UNIFORM_BUF_ALIGNMENT, push_ubo)) return false;
    push_ubo_gpu = GpuAddr(push_ubo);
    std::memset(CpuAddr(push_ubo), 0, kPushUboSize);
    caps.maxTextureSize = 16384;
    caps.triangleFan = true;
    caps.dynamicDepthBias = true;
    caps.uma = true;
    description.name = "NVIDIA Tegra X1 (deko3d)";
    description.type = RenderDeviceType::INTEGRATED;
    description.vendor = RenderDeviceVendor::NVIDIA;
    return true;
  }

  ~DkoDevice() override {
    resolve_scratch.clear();
    buffers.Free(push_ubo);
    for (DkMemBlock b : code_blocks) dkMemBlockDestroy(b);
    // The pools' blocks and the device are left to the process exit (the renderer never
    // destroys its device while running).
  }

  // Room for shader code (code memory must be 256-aligned; the last 1 KB of a block is unusable).
  bool AllocCode(uint32_t size, DkMemBlock& block, uint32_t& offset) {
    uint32_t need = AlignUp(size, DK_SHADER_CODE_ALIGNMENT);
    if (code_blocks.empty() || code_used + need + DK_SHADER_CODE_UNUSABLE_SIZE > code_size) {
      uint32_t bytes = AlignUp(std::max<uint32_t>(8u << 20, need + DK_SHADER_CODE_UNUSABLE_SIZE), DK_MEMBLOCK_ALIGNMENT);
      DkMemBlockMaker maker;
      dkMemBlockMakerDefaults(&maker, dev, bytes);
      maker.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
      DkMemBlock b = dkMemBlockCreate(&maker);
      if (!b) return false;
      code_blocks.push_back(b);
      code_used = 0;
      code_size = bytes;
    }
    block = code_blocks.back();
    offset = code_used;
    code_used += need;
    return true;
  }

  std::unique_ptr<DkoTexture> MakeTexture(const RenderTextureDesc& d, uint32_t extra_flags) {
    auto t = std::make_unique<DkoTexture>();
    t->device = this;
    t->desc = d;
    t->desc.mipLevels = std::max(1u, d.mipLevels);
    t->samples = std::max<uint32_t>(1, d.multisampling.sampleCount);
    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, dev);
    bool cube = (d.flags & RenderTextureFlag::CUBE) != 0;
    if (d.dimension == RenderTextureDimension::TEXTURE_3D) {
      maker.type = DkImageType_3D;
    } else if (d.dimension == RenderTextureDimension::TEXTURE_1D) {
      maker.type = DkImageType_1D;
    } else if (cube) {
      maker.type = DkImageType_Cubemap;
    } else {
      maker.type = t->samples > 1 ? DkImageType_2DMS : DkImageType_2D;
    }
    // No HwCompression: deko3d's copies (copy engine) don't decompress compressed surfaces.
    maker.flags = DkImageFlags_BlockLinear | extra_flags;
    if (d.flags & (RenderTextureFlag::RENDER_TARGET | RenderTextureFlag::DEPTH_TARGET)) maker.flags |= DkImageFlags_UsageRender;
    if (maker.type == DkImageType_2D || maker.type == DkImageType_2DMS) maker.flags |= DkImageFlags_Usage2DEngine;
    maker.format = ToDkFormat(d.format);
    maker.msMode = ToDkMsMode(t->samples);
    maker.dimensions[0] = std::max(1u, d.width);
    maker.dimensions[1] = std::max(1u, d.height);
    maker.dimensions[2] = maker.type == DkImageType_3D ? std::max(1u, d.depth) : 0;
    maker.mipLevels = t->desc.mipLevels;
    dkImageLayoutInitialize(&t->layout, &maker);
    uint64_t size = dkImageLayoutGetSize(&t->layout);
    uint32_t align = dkImageLayoutGetAlignment(&t->layout);
    if (size == 0 || size > 0xFFFFFFFFull || !images.Allocate(uint32_t(size), std::max<uint32_t>(align, 256), t->mem)) {
      REXLOG_ERROR("[deko3d] texture {}x{} format {} could not be placed ({} KB)", d.width, d.height, int(d.format),
                   size / 1024);
      return nullptr;
    }
    dkImageInitialize(&t->image, &t->layout, t->mem.block, t->mem.offset);
    return t;
  }

  // A single-sampled image the size / format of an MSAA target (dkCmdBufResolveImage resolves
  // whole images of equal size; the wanted part is copied on from here).
  DkoTexture* ResolveScratch(const DkoTexture& src) {
    for (auto& t : resolve_scratch)
      if (t->desc.width == src.desc.width && t->desc.height == src.desc.height && t->desc.format == src.desc.format)
        return t.get();
    RenderTextureDesc d = RenderTextureDesc::ColorTarget(src.desc.width, src.desc.height, src.desc.format);
    auto t = MakeTexture(d, 0);
    if (!t) return nullptr;
    resolve_scratch.push_back(std::move(t));
    return resolve_scratch.back().get();
  }

  // ---- RenderDevice ----
  std::unique_ptr<RenderDescriptorSet> createDescriptorSet(const RenderDescriptorSetDesc& desc) override {
    uint32_t count = 0;
    bool samplers = false;
    for (uint32_t i = 0; i < desc.descriptorRangesCount; ++i) {
      const RenderDescriptorRange& r = desc.descriptorRanges[i];
      bool last = i + 1 == desc.descriptorRangesCount;
      count += (last && desc.lastRangeIsBoundless) ? std::max(desc.boundlessRangeSize, r.count) : r.count;
      if (r.type == RenderDescriptorRangeType::SAMPLER) samplers = true;
    }
    auto s = std::make_unique<DkoDescriptorSet>();
    s->device = this;
    s->count = std::max(count, 1u);
    s->samplers = samplers;
    uint32_t bytes = s->count * uint32_t(samplers ? sizeof(DkSamplerDescriptor) : sizeof(DkImageDescriptor));
    if (!buffers.Allocate(bytes, 256, s->mem)) return nullptr;
    s->cpu = CpuAddr(s->mem);
    s->gpu = GpuAddr(s->mem);
    std::memset(s->cpu, 0, bytes);
    return s;
  }

  std::unique_ptr<RenderShader> createShader(const void* data, uint64_t size, const char*, RenderShaderFormat) override {
    struct DkshHeader {
      uint32_t magic, header_sz, control_sz, code_sz, programs_off, num_programs;
    } hdr;
    if (!data || size < sizeof(hdr)) return nullptr;
    std::memcpy(&hdr, data, sizeof(hdr));
    if (hdr.magic != 0x48534B44 || uint64_t(hdr.control_sz) + hdr.code_sz > size) {  // 'DKSH'
      REXLOG_ERROR("[deko3d] not a deko3d shader ({} bytes)", size);
      return nullptr;
    }
    DkMemBlock block;
    uint32_t offset;
    if (!AllocCode(hdr.code_sz, block, offset)) {
      REXLOG_ERROR("[deko3d] out of shader code memory");
      return nullptr;
    }
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    std::memcpy(static_cast<uint8_t*>(dkMemBlockGetCpuAddr(block)) + offset, bytes + hdr.control_sz, hdr.code_sz);
    std::vector<uint8_t> control(bytes, bytes + hdr.control_sz);  // read by dkShaderInitialize only
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, block, offset);
    maker.control = control.data();
    maker.programId = 0;
    auto s = std::make_unique<DkoShader>();
    dkShaderInitialize(&s->shader, &maker);
    if (!dkShaderIsValid(&s->shader)) return nullptr;
    return s;
  }

  std::unique_ptr<RenderSampler> createSampler(const RenderSamplerDesc& d) override {
    auto s = std::make_unique<DkoSampler>();
    dkSamplerDefaults(&s->sampler);
    s->sampler.minFilter = d.minFilter == RenderFilter::NEAREST ? DkFilter_Nearest : DkFilter_Linear;
    s->sampler.magFilter = d.magFilter == RenderFilter::NEAREST ? DkFilter_Nearest : DkFilter_Linear;
    s->sampler.mipFilter = d.mipmapMode == RenderMipmapMode::NEAREST ? DkMipFilter_Nearest : DkMipFilter_Linear;
    s->sampler.wrapMode[0] = ToDkWrap(d.addressU);
    s->sampler.wrapMode[1] = ToDkWrap(d.addressV);
    s->sampler.wrapMode[2] = ToDkWrap(d.addressW);
    s->sampler.lodClampMin = d.minLOD;
    s->sampler.lodClampMax = std::min(d.maxLOD, 1000.0f);
    s->sampler.lodBias = d.mipLODBias;
    s->sampler.maxAnisotropy = d.anisotropyEnabled ? float(std::clamp<uint32_t>(d.maxAnisotropy, 1, 16)) : 1.0f;
    if (d.borderColor != RenderBorderColor::TRANSPARENT_BLACK) {
      float v = d.borderColor == RenderBorderColor::OPAQUE_WHITE ? 1.0f : 0.0f;
      s->sampler.borderColor[0].value_f = s->sampler.borderColor[1].value_f = s->sampler.borderColor[2].value_f = v;
      s->sampler.borderColor[3].value_f = 1.0f;
    }
    return s;
  }

  std::unique_ptr<RenderPipeline> createComputePipeline(const RenderComputePipelineDesc&) override { return nullptr; }

  std::unique_ptr<RenderPipeline> createGraphicsPipeline(const RenderGraphicsPipelineDesc& d) override {
    auto* vs = static_cast<const DkoShader*>(d.vertexShader);
    auto* ps = static_cast<const DkoShader*>(d.pixelShader);
    if (!vs || !ps) return nullptr;
    auto p = std::make_unique<DkoPipeline>();
    p->shader_data[0] = vs->shader;
    p->shader_data[1] = ps->shader;
    dkRasterizerStateDefaults(&p->rasterizer);
    p->rasterizer.cullMode = d.cullMode == RenderCullMode::FRONT ? DkFace_Front
                           : d.cullMode == RenderCullMode::BACK  ? DkFace_Back
                                                                 : DkFace_None;
    p->rasterizer.frontFace = (d.frontFace == RenderFrontFace::CLOCKWISE) != FlipFace() ? DkFrontFace_CW : DkFrontFace_CCW;
    p->rasterizer.provokingVertex = DkProvokingVertex_First;  // as D3D / Vulkan (flat inputs)
    p->rasterizer.depthClampEnable = d.depthClipEnabled ? 0 : 1;  // as plume's D3D12 / Vulkan backends
    dkMultisampleStateDefaults(&p->multisample);
    p->multisample.mode = p->multisample.rasterizerMode = ToDkMsMode(d.multisampling.sampleCount);
    // deko3d's default puts every sample at the pixel centre (no smoothing at all): the standard
    // D3D / Vulkan positions instead (in pixels, 0..1).
    static const DkSampleLocation k2x[] = {{0.75f, 0.75f}, {0.25f, 0.25f}};
    static const DkSampleLocation k4x[] = {{0.375f, 0.125f}, {0.875f, 0.375f}, {0.125f, 0.625f}, {0.625f, 0.875f}};
    if (p->multisample.mode == DkMsMode_2x) dkMultisampleStateSetLocations(&p->multisample, k2x, 2);
    if (p->multisample.mode == DkMsMode_4x) dkMultisampleStateSetLocations(&p->multisample, k4x, 4);
    const RenderBlendDesc& b = d.renderTargetBlend[0];
    dkColorStateDefaults(&p->color);
    dkColorStateSetBlendEnable(&p->color, 0, b.blendEnabled);
    dkColorWriteStateDefaults(&p->color_write);
    dkColorWriteStateSetMask(&p->color_write, 0, b.renderTargetWriteMask & 0xF);
    dkBlendStateDefaults(&p->blend);
    if (b.blendEnabled) {
      dkBlendStateSetOps(&p->blend, ToDkBlendOp(b.blendOp), ToDkBlendOp(b.blendOpAlpha));
      dkBlendStateSetFactors(&p->blend, ToDkBlend(b.srcBlend), ToDkBlend(b.dstBlend), ToDkBlend(b.srcBlendAlpha),
                             ToDkBlend(b.dstBlendAlpha));
    }
    dkDepthStencilStateDefaults(&p->depth);
    p->depth.depthTestEnable = d.depthEnabled;
    p->depth.depthWriteEnable = d.depthEnabled && d.depthWriteEnabled;  // D3D: no test, no write
    p->depth.depthCompareOp = ToDkCompare(d.depthFunction);
    p->depth.stencilTestEnable = false;
    // Locations the pipeline doesn't feed read a fixed value.
    for (DkVtxAttribState& a : p->attribs) {
      a.isFixed = 1;
      a.size = DkVtxAttribSize_1x32;
      a.type = DkVtxAttribType_Float;
    }
    for (uint32_t i = 0; i < d.inputElementsCount; ++i) {
      const RenderInputElement& e = d.inputElements[i];
      if (e.location >= DK_MAX_VERTEX_ATTRIBS || e.slotIndex >= DK_MAX_VERTEX_BUFFERS) continue;
      DkVtxAttribState& a = p->attribs[e.location];
      a.isFixed = 0;
      a.bufferId = e.slotIndex;
      a.offset = e.alignedByteOffset;
      if (!ToDkVertexFormat(e.format, a)) {
        REXLOG_ERROR("[deko3d] vertex format {} not mapped", int(e.format));
        return nullptr;
      }
      p->attrib_count = std::max(p->attrib_count, e.location + 1);
    }
    for (uint32_t i = 0; i < d.inputSlotsCount; ++i) {
      const RenderInputSlot& s = d.inputSlots[i];
      if (s.index >= DK_MAX_VERTEX_BUFFERS) continue;
      p->buffers[s.index].stride = s.stride;
      p->buffers[s.index].divisor = s.classification == RenderInputSlotClassification::PER_INSTANCE_DATA ? 1 : 0;
      p->buffer_count = std::max(p->buffer_count, s.index + 1);
    }
    p->primitive = ToDkPrimitive(d.primitiveTopology);
    return p;
  }

  std::unique_ptr<RenderPipeline> createRaytracingPipeline(const RenderRaytracingPipelineDesc&, const RenderPipeline*) override {
    return nullptr;
  }
  std::unique_ptr<RenderCommandQueue> createCommandQueue(RenderCommandListType type) override;

  std::unique_ptr<RenderBuffer> createBuffer(const RenderBufferDesc& d) override {
    auto b = std::make_unique<DkoBuffer>();
    b->device = this;
    b->size = d.size;
    if (d.size == 0 || d.size > 0xFFFFF000ull || !buffers.Allocate(AlignUp(uint32_t(d.size), 256), 256, b->mem)) return nullptr;
    b->cpu = CpuAddr(b->mem);
    b->gpu = GpuAddr(b->mem);
    return b;
  }

  std::unique_ptr<RenderTexture> createTexture(const RenderTextureDesc& d) override { return MakeTexture(d, 0); }
  std::unique_ptr<RenderAccelerationStructure> createAccelerationStructure(const RenderAccelerationStructureDesc&) override {
    return nullptr;
  }
  std::unique_ptr<RenderPool> createPool(const RenderPoolDesc&) override { return nullptr; }
  std::unique_ptr<RenderPipelineLayout> createPipelineLayout(const RenderPipelineLayoutDesc&) override {
    return std::make_unique<DkoPipelineLayout>();
  }
  std::unique_ptr<RenderCommandFence> createCommandFence() override { return std::make_unique<DkoFence>(); }
  std::unique_ptr<RenderCommandSemaphore> createCommandSemaphore() override { return std::make_unique<DkoSemaphore>(); }

  std::unique_ptr<RenderFramebuffer> createFramebuffer(const RenderFramebufferDesc& d) override {
    auto f = std::make_unique<DkoFramebuffer>();
    f->color_count = std::min<uint32_t>(d.colorAttachmentsCount, DK_MAX_RENDER_TARGETS);
    for (uint32_t i = 0; i < f->color_count; ++i) {
      if (d.colorAttachmentViews && d.colorAttachmentViews[i])
        f->colors[i] = static_cast<const DkoTextureView*>(d.colorAttachmentViews[i])->view;
      else if (d.colorAttachments && d.colorAttachments[i])
        f->colors[i] = static_cast<const DkoTexture*>(d.colorAttachments[i])->DefaultView();
      if (i == 0 && d.colorAttachments && d.colorAttachments[0]) {
        f->width = static_cast<const DkoTexture*>(d.colorAttachments[0])->desc.width;
        f->height = static_cast<const DkoTexture*>(d.colorAttachments[0])->desc.height;
      }
    }
    if (d.depthAttachment) {
      auto* t = static_cast<const DkoTexture*>(d.depthAttachment);
      f->depth = d.depthAttachmentView ? static_cast<const DkoTextureView*>(d.depthAttachmentView)->view : t->DefaultView();
      f->has_depth = true;
      if (!f->width) {
        f->width = t->desc.width;
        f->height = t->desc.height;
      }
    }
    return f;
  }

  std::unique_ptr<RenderQueryPool> createQueryPool(uint32_t) override { return nullptr; }
  void setBottomLevelASBuildInfo(RenderBottomLevelASBuildInfo&, const RenderBottomLevelASMesh*, uint32_t, bool, bool) override {}
  void setTopLevelASBuildInfo(RenderTopLevelASBuildInfo&, const RenderTopLevelASInstance*, uint32_t, bool, bool) override {}
  void setShaderBindingTableInfo(RenderShaderBindingTableInfo&, const RenderShaderBindingGroups&, const RenderPipeline*,
                                 RenderDescriptorSet**, uint32_t) override {}
  const RenderDeviceCapabilities& getCapabilities() const override { return caps; }
  const RenderDeviceDescription& getDescription() const override { return description; }
  // MSAA: Off and 2x only on the Switch (the port's settings; the GPU itself could do more).
  RenderSampleCounts getSampleCountsSupported(RenderFormat) const override {
    return RenderSampleCount::COUNT_1;  // no MSAA on the Switch (the user's choice, WORK_LOG 167)
  }
  bool beginCapture() override { return false; }
  bool endCapture() override { return false; }
};

DkoBuffer::~DkoBuffer() {
  if (device) device->buffers.Free(mem);
}
DkoTexture::~DkoTexture() {
  if (device) device->images.Free(mem);
}
DkoDescriptorSet::~DkoDescriptorSet() {
  if (device) device->buffers.Free(mem);
}

// ---- command lists ------------------------------------------------------------------------------
struct DkoCommandList : RenderCommandList {
  DkoDevice* device = nullptr;
  DkCmdBuf cmd = nullptr;
  std::vector<MemPool::Alloc> chunks;
  size_t next_chunk = 0;
  DkCmdList list = 0;
  // State as last set on this list (the GPU keeps state across lists: everything is set again
  // after begin()).
  const DkoPipeline* pipeline = nullptr;
  const DkoFramebuffer* framebuffer = nullptr;
  DkScissor scissor{0, 0, 16384, 16384};
  DkGpuAddr bound_images = 0, bound_samplers = 0;
  // Barriers waiting for the next command that needs them: `need_any` before anything that
  // touches memory (a 3D-engine write then a read / copy, a read then an overwrite); `need_draw`
  // only before draws / clears / resolves (a copy-engine write then a texture read - copies
  // among themselves run in order).
  bool need_any = false, need_draw = false;

  explicit DkoCommandList(DkoDevice* d) : device(d) {
    DkCmdBufMaker maker;
    dkCmdBufMakerDefaults(&maker, d->dev);
    maker.userData = this;
    maker.cbAddMem = &DkoCommandList::AddMem;
    cmd = dkCmdBufCreate(&maker);
  }

  ~DkoCommandList() override {
    if (cmd) dkCmdBufDestroy(cmd);
    for (auto& c : chunks) device->buffers.Free(c);
  }

  static void AddMem(void* user, DkCmdBuf, size_t min_size) { static_cast<DkoCommandList*>(user)->AddChunk(min_size); }

  void AddChunk(size_t min_size) {
    if (next_chunk >= chunks.size() || chunks[next_chunk].size < min_size) {
      MemPool::Alloc a;
      uint32_t size = AlignUp(std::max<uint32_t>(kCmdChunkSize, uint32_t(min_size)), DK_MEMBLOCK_ALIGNMENT);
      if (!device->buffers.Allocate(size, DK_MEMBLOCK_ALIGNMENT, a)) return;  // deko3d reports it
      chunks.insert(chunks.begin() + std::min(next_chunk, chunks.size()), a);
    }
    const MemPool::Alloc& c = chunks[next_chunk++];
    dkCmdBufAddMemory(cmd, c.block, c.offset, c.size);
  }

  void Sync(bool draw) {
    if (need_any || (draw && need_draw)) {
      dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
      need_any = need_draw = false;
    }
  }

  void WithScissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h, void (*fn)(DkoCommandList*, const void*), const void* arg) {
    DkScissor s{x, y, w, h};
    dkCmdBufSetScissors(cmd, 0, &s, 1);
    fn(this, arg);
    dkCmdBufSetScissors(cmd, 0, &scissor, 1);
  }

  // ---- RenderCommandList ----
  void begin() override {
    dkCmdBufClear(cmd);
    next_chunk = 0;
    AddChunk(kCmdChunkSize);
    list = 0;
    pipeline = nullptr;
    framebuffer = nullptr;
    bound_images = bound_samplers = 0;
    need_any = need_draw = false;
    // Descriptors / textures / constants / vertices the CPU wrote since the last frame (queue
    // flushes also invalidate these; once more per frame is cheap).
    dkCmdBufBarrier(cmd, DkBarrier_None,
                    DkInvalidateFlags_Image | DkInvalidateFlags_Shader | DkInvalidateFlags_Descriptors | DkInvalidateFlags_L2Cache);
    scissor = DkScissor{0, 0, 16384, 16384};
    dkCmdBufSetScissors(cmd, 0, &scissor, 1);
    DkBufExtents push{device->push_ubo_gpu, kPushUboSize};
    dkCmdBufBindUniformBuffers(cmd, DkStage_Vertex, 3, &push, 1);
    dkCmdBufBindUniformBuffers(cmd, DkStage_Fragment, 3, &push, 1);
    dkCmdBufSetBlendConst(cmd, 0.0f, 0.0f, 0.0f, 0.0f);
  }

  void end() override { list = dkCmdBufFinishList(cmd); }

  void barriers(RenderBarrierStages, const RenderBufferBarrier*, uint32_t, const RenderTextureBarrier* textureBarriers,
                uint32_t textureBarriersCount) override {
    for (uint32_t i = 0; i < textureBarriersCount; ++i) {
      auto* t = static_cast<DkoTexture*>(textureBarriers[i].texture);
      if (!t) continue;
      RenderTextureLayout old = t->state, now = textureBarriers[i].layout;
      t->state = now;
      // A new texture has nothing to wait for; presenting orders itself (queue fence).
      if (old == now || old == RenderTextureLayout::UNKNOWN || old == RenderTextureLayout::PRESENT ||
          now == RenderTextureLayout::PRESENT)
        continue;
      bool now_read = now == RenderTextureLayout::SHADER_READ || now == RenderTextureLayout::COPY_SOURCE ||
                      now == RenderTextureLayout::RESOLVE_SOURCE || now == RenderTextureLayout::DEPTH_READ;
      if (old == RenderTextureLayout::COPY_DEST && now_read)
        need_draw = true;
      else
        need_any = true;
    }
  }

  void dispatch(uint32_t, uint32_t, uint32_t) override {}
  void traceRays(uint32_t, uint32_t, uint32_t, RenderBufferReference, const RenderShaderBindingGroupsInfo&) override {}

  void drawInstanced(uint32_t vertexCount, uint32_t instanceCount, uint32_t startVertex, uint32_t startInstance) override {
    if (!pipeline) return;
    Sync(true);
    dkCmdBufDraw(cmd, pipeline->primitive, vertexCount, instanceCount, startVertex, startInstance);
  }

  void drawIndexedInstanced(uint32_t indexCount, uint32_t instanceCount, uint32_t startIndex, int32_t baseVertex,
                            uint32_t startInstance) override {
    if (!pipeline) return;
    Sync(true);
    dkCmdBufDrawIndexed(cmd, pipeline->primitive, indexCount, instanceCount, startIndex, baseVertex, startInstance);
  }

  void setPipeline(const RenderPipeline* p) override {
    auto* pl = static_cast<const DkoPipeline*>(p);
    if (!pl || pl == pipeline) return;
    const DkoPipeline* old = pipeline;
    pipeline = pl;
    auto differs = [&](const auto& a, const auto& b) { return !old || std::memcmp(&a, &b, sizeof(a)) != 0; };
    if (!old || std::memcmp(old->shader_data, pl->shader_data, sizeof(pl->shader_data)) != 0) {
      DkShader const* shaders[2] = {&pl->shader_data[0], &pl->shader_data[1]};
      dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
    }
    if (differs(pl->rasterizer, old ? old->rasterizer : pl->rasterizer)) dkCmdBufBindRasterizerState(cmd, &pl->rasterizer);
    if (differs(pl->multisample, old ? old->multisample : pl->multisample)) dkCmdBufBindMultisampleState(cmd, &pl->multisample);
    if (differs(pl->color, old ? old->color : pl->color)) dkCmdBufBindColorState(cmd, &pl->color);
    if (differs(pl->color_write, old ? old->color_write : pl->color_write)) dkCmdBufBindColorWriteState(cmd, &pl->color_write);
    if (differs(pl->blend, old ? old->blend : pl->blend)) dkCmdBufBindBlendStates(cmd, 0, &pl->blend, 1);
    if (differs(pl->depth, old ? old->depth : pl->depth)) dkCmdBufBindDepthStencilState(cmd, &pl->depth);
    if (!old || old->attrib_count != pl->attrib_count ||
        std::memcmp(old->attribs, pl->attribs, sizeof(DkVtxAttribState) * pl->attrib_count) != 0)
      dkCmdBufBindVtxAttribState(cmd, pl->attribs, pl->attrib_count);
    if (!old || old->buffer_count != pl->buffer_count ||
        std::memcmp(old->buffers, pl->buffers, sizeof(DkVtxBufferState) * pl->buffer_count) != 0)
      dkCmdBufBindVtxBufferState(cmd, pl->buffers, pl->buffer_count);
  }

  void setComputePipelineLayout(const RenderPipelineLayout*) override {}
  void setComputePushConstants(uint32_t, const void*, uint32_t, uint32_t) override {}
  void setComputeDescriptorSet(RenderDescriptorSet*, uint32_t) override {}
  void setGraphicsPipelineLayout(const RenderPipelineLayout*) override {}

  void setGraphicsPushConstants(uint32_t, const void* data, uint32_t offset, uint32_t size) override {
    if (!data || !size || offset + size > kPushUboSize) return;
    dkCmdBufPushConstants(cmd, device->push_ubo_gpu, kPushUboSize, offset, AlignUp(size, 4), data);
  }

  void setGraphicsDescriptorSet(RenderDescriptorSet* set, uint32_t) override {
    auto* s = static_cast<DkoDescriptorSet*>(set);
    if (!s) return;
    if (s->samplers) {
      if (bound_samplers == s->gpu) return;
      dkCmdBufBindSamplerDescriptorSet(cmd, s->gpu, s->count);
      bound_samplers = s->gpu;
    } else {
      if (bound_images == s->gpu) return;
      dkCmdBufBindImageDescriptorSet(cmd, s->gpu, s->count);
      bound_images = s->gpu;
    }
  }

  // Root descriptor i -> uniform buffer i of the vertex and fragment stages.
  void setGraphicsRootDescriptor(RenderBufferReference ref, uint32_t index) override {
    auto* b = static_cast<const DkoBuffer*>(ref.ref);
    if (!b || ref.offset >= b->size || index >= DK_NUM_UNIFORM_BUFS) return;
    uint32_t size = uint32_t(std::min<uint64_t>(b->size - ref.offset, DK_UNIFORM_BUF_MAX_SIZE)) & ~0xFFu;
    DkBufExtents e{b->gpu + ref.offset, std::max<uint32_t>(size, 0x100)};
    dkCmdBufBindUniformBuffers(cmd, DkStage_Vertex, index, &e, 1);
    dkCmdBufBindUniformBuffers(cmd, DkStage_Fragment, index, &e, 1);
  }

  void setRaytracingPipelineLayout(const RenderPipelineLayout*) override {}
  void setRaytracingPushConstants(uint32_t, const void*, uint32_t, uint32_t) override {}
  void setRaytracingDescriptorSet(RenderDescriptorSet*, uint32_t) override {}

  void setIndexBuffer(const RenderIndexBufferView* view) override {
    if (!view || !view->buffer.ref) return;
    auto* b = static_cast<const DkoBuffer*>(view->buffer.ref);
    DkIdxFormat f = view->format == RenderFormat::R16_UINT ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32;
    dkCmdBufBindIdxBuffer(cmd, f, b->gpu + view->buffer.offset);
  }

  void setVertexBuffers(uint32_t startSlot, const RenderVertexBufferView* views, uint32_t viewCount,
                        const RenderInputSlot*) override {
    DkBufExtents e[DK_MAX_VERTEX_BUFFERS];
    uint32_t n = std::min<uint32_t>(viewCount, DK_MAX_VERTEX_BUFFERS - std::min<uint32_t>(startSlot, DK_MAX_VERTEX_BUFFERS));
    for (uint32_t i = 0; i < n; ++i) {
      auto* b = static_cast<const DkoBuffer*>(views[i].buffer.ref);
      e[i].addr = b ? b->gpu + views[i].buffer.offset : 0;
      e[i].size = std::max<uint32_t>(views[i].size, 16);
    }
    if (n) dkCmdBufBindVtxBuffers(cmd, startSlot, e, n);
  }

  void setViewports(const RenderViewport* viewports, uint32_t count) override {
    DkViewport v[DK_NUM_VIEWPORTS];
    count = std::min<uint32_t>(count, DK_NUM_VIEWPORTS);
    for (uint32_t i = 0; i < count; ++i) {
      v[i] = {viewports[i].x, viewports[i].y, viewports[i].width, viewports[i].height, viewports[i].minDepth,
              viewports[i].maxDepth};
      if (FlipY()) {
        v[i].y += v[i].height;
        v[i].height = -v[i].height;
      }
    }
    if (count) dkCmdBufSetViewports(cmd, 0, v, count);
  }

  void setScissors(const RenderRect* rects, uint32_t count) override {
    DkScissor s[DK_NUM_SCISSORS];
    count = std::min<uint32_t>(count, DK_NUM_SCISSORS);
    for (uint32_t i = 0; i < count; ++i) {
      int32_t l = std::max(rects[i].left, 0), t = std::max(rects[i].top, 0);
      s[i] = {uint32_t(l), uint32_t(t), uint32_t(std::max(rects[i].right - l, 0)), uint32_t(std::max(rects[i].bottom - t, 0))};
    }
    if (!count) return;
    scissor = s[0];
    dkCmdBufSetScissors(cmd, 0, s, count);
  }

  void setFramebuffer(const RenderFramebuffer* fb) override {
    auto* f = static_cast<const DkoFramebuffer*>(fb);
    framebuffer = f;
    if (!f) return;
    DkImageView const* colors[DK_MAX_RENDER_TARGETS];
    for (uint32_t i = 0; i < f->color_count; ++i) colors[i] = &f->colors[i];
    dkCmdBufBindRenderTargets(cmd, colors, f->color_count, f->has_depth ? &f->depth : nullptr);
  }

  void setDepthBias(float depthBias, float depthBiasClamp, float slopeScaledDepthBias) override {
    dkCmdBufSetDepthBias(cmd, depthBias, depthBiasClamp, slopeScaledDepthBias);
  }

  // Clears cover the scissor rectangle: set to each rect (or the whole target), then put back.
  void clearColor(uint32_t attachmentIndex, RenderColor colorValue, const RenderRect* clearRects, uint32_t clearRectsCount) override {
    if (!framebuffer || attachmentIndex >= framebuffer->color_count) return;
    Sync(true);
    struct Arg {
      uint32_t target;
      float rgba[4];
    } arg{attachmentIndex, {colorValue.r, colorValue.g, colorValue.b, colorValue.a}};
    auto fn = [](DkoCommandList* l, const void* p) {
      auto* a = static_cast<const Arg*>(p);
      dkCmdBufClearColor(l->cmd, a->target, DkColorMask_RGBA, a->rgba);
    };
    ClearRects(clearRects, clearRectsCount, fn, &arg);
  }

  void clearDepthStencil(bool clearDepth, bool clearStencil, float depthValue, uint32_t stencilValue,
                         const RenderRect* clearRects, uint32_t clearRectsCount) override {
    if (!framebuffer || !framebuffer->has_depth) return;
    Sync(true);
    struct Arg {
      bool depth, stencil;
      float z;
      uint32_t s;
    } arg{clearDepth, clearStencil, depthValue, stencilValue};
    auto fn = [](DkoCommandList* l, const void* p) {
      auto* a = static_cast<const Arg*>(p);
      dkCmdBufClearDepthStencil(l->cmd, a->depth, a->z, a->stencil ? 0xFF : 0, uint8_t(a->s));
    };
    ClearRects(clearRects, clearRectsCount, fn, &arg);
  }

  void ClearRects(const RenderRect* rects, uint32_t count, void (*fn)(DkoCommandList*, const void*), const void* arg) {
    if (!count) {
      WithScissor(0, 0, framebuffer->width, framebuffer->height, fn, arg);
      return;
    }
    for (uint32_t i = 0; i < count; ++i) {
      int32_t l = std::max(rects[i].left, 0), t = std::max(rects[i].top, 0);
      int32_t r = std::min<int32_t>(rects[i].right, int32_t(framebuffer->width));
      int32_t b = std::min<int32_t>(rects[i].bottom, int32_t(framebuffer->height));
      if (r > l && b > t) WithScissor(uint32_t(l), uint32_t(t), uint32_t(r - l), uint32_t(b - t), fn, arg);
    }
  }

  void copyBufferRegion(RenderBufferReference dst, RenderBufferReference src, uint64_t size) override {
    auto* d = static_cast<const DkoBuffer*>(dst.ref);
    auto* s = static_cast<const DkoBuffer*>(src.ref);
    if (!d || !s || !size) return;
    Sync(false);
    dkCmdBufCopyBuffer(cmd, s->gpu + src.offset, d->gpu + dst.offset, uint32_t(size));
  }

  void copyTextureRegion(const RenderTextureCopyLocation& dstLocation, const RenderTextureCopyLocation& srcLocation,
                         uint32_t dstX, uint32_t dstY, uint32_t dstZ, const RenderBox* srcBox) override {
    using T = RenderTextureCopyType;
    if (dstLocation.type == T::SUBRESOURCE && srcLocation.type == T::PLACED_FOOTPRINT) {
      // Upload: buffer rows -> a mip level. Row pitch in bytes; rectangle in pixels (also for
      // compressed formats), clipped to the level (a 4x4-block footprint of a 2x2 level).
      auto* t = static_cast<const DkoTexture*>(dstLocation.texture);
      auto* b = static_cast<const DkoBuffer*>(srcLocation.buffer);
      if (!t || !b) return;
      const auto& fp = srcLocation.placedFootprint;
      uint32_t mip = dstLocation.subresource.mipLevel;
      DkCopyBuf src{b->gpu + fp.offset, FootprintRowBytes(fp.format, fp.rowWidth), 0};
      DkImageView view = t->MipView(mip);
      uint32_t w = std::min(fp.width, t->MipWidth(mip) - std::min(dstX, t->MipWidth(mip)));
      uint32_t h = std::min(fp.height, t->MipHeight(mip) - std::min(dstY, t->MipHeight(mip)));
      if (!w || !h) return;
      // z: the slice of a 3D texture, or the layer (cube face) of the subresource.
      DkImageRect rect{dstX, dstY, dstZ + dstLocation.subresource.arrayIndex, w, h, std::max(1u, fp.depth)};
      Sync(false);
      dkCmdBufCopyBufferToImage(cmd, &src, &view, &rect, 0);
    } else if (dstLocation.type == T::PLACED_FOOTPRINT && srcLocation.type == T::SUBRESOURCE) {
      // Readback: a mip level -> buffer rows.
      auto* t = static_cast<const DkoTexture*>(srcLocation.texture);
      auto* b = static_cast<const DkoBuffer*>(dstLocation.buffer);
      if (!t || !b) return;
      const auto& fp = dstLocation.placedFootprint;
      uint32_t mip = srcLocation.subresource.mipLevel;
      DkCopyBuf dst{b->gpu + fp.offset, FootprintRowBytes(fp.format, fp.rowWidth), 0};
      DkImageView view = t->MipView(mip);
      DkImageRect rect{0, 0, 0, std::min(fp.width, t->MipWidth(mip)), std::min(fp.height, t->MipHeight(mip)), 1};
      Sync(false);
      dkCmdBufCopyImageToBuffer(cmd, &view, &rect, &dst, 0);
    } else if (dstLocation.type == T::SUBRESOURCE && srcLocation.type == T::SUBRESOURCE) {
      auto* d = static_cast<const DkoTexture*>(dstLocation.texture);
      auto* s = static_cast<const DkoTexture*>(srcLocation.texture);
      if (!d || !s) return;
      uint32_t smip = srcLocation.subresource.mipLevel, dmip = dstLocation.subresource.mipLevel;
      int32_t l = 0, t = 0, r = int32_t(s->MipWidth(smip)), btm = int32_t(s->MipHeight(smip));
      if (srcBox) {
        l = srcBox->left;
        t = srcBox->top;
        r = srcBox->right;
        btm = srcBox->bottom;
      }
      if (r <= l || btm <= t) return;
      DkImageView sv = s->MipView(smip), dv = d->MipView(dmip);
      DkImageRect sr{uint32_t(l), uint32_t(t), 0, uint32_t(r - l), uint32_t(btm - t), 1};
      DkImageRect dr{dstX, dstY, dstZ, uint32_t(r - l), uint32_t(btm - t), 1};
      Sync(false);
      dkCmdBufCopyImage(cmd, &sv, &sr, &dv, &dr, 0);
    }
  }

  void copyBuffer(const RenderBuffer* dstBuffer, const RenderBuffer* srcBuffer) override {
    auto* d = static_cast<const DkoBuffer*>(dstBuffer);
    auto* s = static_cast<const DkoBuffer*>(srcBuffer);
    if (d && s) copyBufferRegion(RenderBufferReference(d), RenderBufferReference(s), std::min(d->size, s->size));
  }

  void copyTexture(const RenderTexture* dstTexture, const RenderTexture* srcTexture) override {
    copyTextureRegion(RenderTextureCopyLocation::Subresource(dstTexture), RenderTextureCopyLocation::Subresource(srcTexture), 0,
                      0, 0, nullptr);
  }

  void resolveTexture(const RenderTexture* dstTexture, const RenderTexture* srcTexture) override {
    resolveTextureRegion(dstTexture, 0, 0, srcTexture, nullptr, RenderResolveMode::AVERAGE);
  }

  // MSAA -> single sample: the whole image into a same-size scratch image (deko3d resolves whole
  // images only), then the wanted part copied on.
  void resolveTextureRegion(const RenderTexture* dstTexture, uint32_t dstX, uint32_t dstY, const RenderTexture* srcTexture,
                            const RenderRect* srcRect, RenderResolveMode) override {
    auto* d = static_cast<const DkoTexture*>(dstTexture);
    auto* s = static_cast<const DkoTexture*>(srcTexture);
    if (!d || !s) return;
    DkoTexture* scratch = device->ResolveScratch(*s);
    if (!scratch) return;
    Sync(true);
    DkImageView sv = s->DefaultView(), tv = scratch->DefaultView(), dv = d->DefaultView();
    dkCmdBufResolveImage(cmd, &sv, &tv);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
    int32_t l = 0, t = 0, r = int32_t(s->desc.width), b = int32_t(s->desc.height);
    if (srcRect) {
      l = srcRect->left;
      t = srcRect->top;
      r = srcRect->right;
      b = srcRect->bottom;
    }
    if (r <= l || b <= t) return;
    DkImageRect sr{uint32_t(l), uint32_t(t), 0, uint32_t(r - l), uint32_t(b - t), 1};
    DkImageRect dr{dstX, dstY, 0, uint32_t(r - l), uint32_t(b - t), 1};
    dkCmdBufCopyImage(cmd, &tv, &sr, &dv, &dr, 0);
  }

  void buildBottomLevelAS(const RenderAccelerationStructure*, RenderBufferReference, const RenderBottomLevelASBuildInfo&) override {}
  void buildTopLevelAS(const RenderAccelerationStructure*, RenderBufferReference, RenderBufferReference,
                       const RenderTopLevelASBuildInfo&) override {}
  void discardTexture(const RenderTexture*) override {}
  void resetQueryPool(const RenderQueryPool*, uint32_t, uint32_t) override {}
  void writeTimestamp(const RenderQueryPool*, uint32_t) override {}
};

// ---- queue / swapchain --------------------------------------------------------------------------
// A GPU fault puts the queue in an error state, and deko3d then aborts the whole app on the next
// acquire / present / submit (test 3 may have been that, WORK_LOG 167). Logged instead (errors go
// to the card at once) and the frame is skipped: the game keeps running with a frozen / black
// picture, and the log says why.
bool QueueFaulted(DkQueue q, const char* where) {
  if (!dkQueueIsInErrorState(q)) return false;
  static int s_logged = 0;
  if (s_logged++ < 3) REXLOG_ERROR("[deko3d] GPU fault: the queue is in an error state ({} skipped)", where);
  return true;
}

struct DkoCommandQueue;

struct DkoSwapChain : RenderSwapChain {
  static constexpr uint32_t kWidth = 1280, kHeight = 720;  // the Switch port is 720p only
  DkoDevice* device = nullptr;
  DkoCommandQueue* queue = nullptr;
  void* window = nullptr;
  DkSwapchain swapchain = nullptr;
  std::vector<std::unique_ptr<DkoTexture>> textures;
  bool vsync = true;
  ~DkoSwapChain() override;

  bool Init(const RenderSwapChainDesc& desc) {
    window = desc.renderWindow ? desc.renderWindow : nwindowGetDefault();
    uint32_t count = std::clamp<uint32_t>(desc.textureCount, 2, 3);
    DkImage const* images[3];
    for (uint32_t i = 0; i < count; ++i) {
      RenderTextureDesc d = RenderTextureDesc::ColorTarget(kWidth, kHeight, RenderFormat::B8G8R8A8_UNORM);
      auto t = device->MakeTexture(d, DkImageFlags_UsagePresent);
      if (!t) return false;
      images[i] = &t->image;
      textures.push_back(std::move(t));
    }
    DkSwapchainMaker maker;
    dkSwapchainMakerDefaults(&maker, device->dev, window, images, count);
    swapchain = dkSwapchainCreate(&maker);
    return swapchain != nullptr;
  }

  bool present(uint32_t textureIndex, RenderCommandSemaphore**, uint32_t) override;
  void wait() override {}
  bool resize() override { return swapchain != nullptr; }
  bool needsResize() const override { return false; }
  void setVsyncEnabled(bool v) override {
    vsync = v;
    if (swapchain) dkSwapchainSetSwapInterval(swapchain, v ? 1 : 0);
  }
  bool isVsyncEnabled() const override { return vsync; }
  uint32_t getWidth() const override { return kWidth; }
  uint32_t getHeight() const override { return kHeight; }
  RenderTexture* getTexture(uint32_t i) override { return i < textures.size() ? textures[i].get() : nullptr; }
  uint32_t getTextureCount() const override { return uint32_t(textures.size()); }
  bool acquireTexture(RenderCommandSemaphore*, uint32_t* textureIndex) override;
  RenderWindow getWindow() const override { return window; }
  bool isEmpty() const override { return false; }
  uint32_t getRefreshRate() const override { return 60; }
};

struct DkoCommandQueue : RenderCommandQueue {
  DkoDevice* device = nullptr;
  DkQueue queue = nullptr;

  explicit DkoCommandQueue(DkoDevice* d) : device(d) {
    DkQueueMaker maker;
    dkQueueMakerDefaults(&maker, d->dev);
    maker.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio | DkQueueFlags_EnableZcull;
    // Shader scratch (local memory) per warp: the game's bigger shaders spill registers.
    maker.perWarpScratchMemorySize = 64 * DK_PER_WARP_SCRATCH_MEM_ALIGNMENT;
    queue = dkQueueCreate(&maker);
  }

  ~DkoCommandQueue() override {
    if (queue) {
      dkQueueWaitIdle(queue);
      dkQueueDestroy(queue);
    }
  }

  std::unique_ptr<RenderCommandList> createCommandList() override { return std::make_unique<DkoCommandList>(device); }

  std::unique_ptr<RenderSwapChain> createSwapChain(const RenderSwapChainDesc& desc) override {
    auto s = std::make_unique<DkoSwapChain>();
    s->device = device;
    s->queue = this;
    if (!s->Init(desc)) {
      REXLOG_ERROR("[deko3d] swapchain could not be created");
      return nullptr;
    }
    return s;
  }

  void executeCommandLists(const RenderCommandList** commandLists, uint32_t commandListCount, RenderCommandSemaphore**,
                           uint32_t, RenderCommandSemaphore**, uint32_t, RenderCommandFence* signalFence) override {
    if (QueueFaulted(queue, "submit")) return;  // deko3d would abort on a faulted queue
    for (uint32_t i = 0; i < commandListCount; ++i) {
      auto* l = static_cast<const DkoCommandList*>(commandLists[i]);
      if (l && l->list) dkQueueSubmitCommands(queue, l->list);
    }
    if (signalFence) dkQueueSignalFence(queue, &static_cast<DkoFence*>(signalFence)->fence, true);
    dkQueueFlush(queue);
  }

  // A faulted queue never signals again: don't wait for it (the frames are skipped meanwhile).
  void waitForCommandFence(RenderCommandFence* fence) override {
    if (!fence || QueueFaulted(queue, "wait")) return;
    // 5 s is far beyond any frame: a fault the queue hasn't flagged yet shouldn't hang the game.
    DkResult r = dkFenceWait(&static_cast<DkoFence*>(fence)->fence, 5000000000ll);
    if (r != DkResult_Success) {
      static int s_logged = 0;
      if (s_logged++ < 3) REXLOG_ERROR("[deko3d] GPU frame not finished after 5 s (result {})", int(r));
    }
  }
};

DkoSwapChain::~DkoSwapChain() {
  if (swapchain) {
    if (queue) dkQueueWaitIdle(queue->queue);
    dkSwapchainDestroy(swapchain);
  }
}

bool DkoSwapChain::present(uint32_t textureIndex, RenderCommandSemaphore**, uint32_t) {
  if (!swapchain || QueueFaulted(queue->queue, "present")) return false;
  dkQueuePresentImage(queue->queue, swapchain, int(textureIndex));
  return true;
}

// The queue waits on the GPU for the image to be free; work submitted later is ordered after it.
bool DkoSwapChain::acquireTexture(RenderCommandSemaphore*, uint32_t* textureIndex) {
  if (!swapchain || QueueFaulted(queue->queue, "acquire")) return false;
  int slot = dkQueueAcquireImage(queue->queue, swapchain);
  if (slot < 0) return false;
  *textureIndex = uint32_t(slot);
  return true;
}

std::unique_ptr<RenderCommandQueue> DkoDevice::createCommandQueue(RenderCommandListType) {
  auto q = std::make_unique<DkoCommandQueue>(this);
  if (!q->queue) return nullptr;
  return q;
}

struct DkoInterface : RenderInterface {
  RenderInterfaceCapabilities caps;
  std::vector<std::string> names{"NVIDIA Tegra X1"};
  std::unique_ptr<RenderDevice> createDevice(const std::string&) override {
    auto d = std::make_unique<DkoDevice>();
    if (!d->Init()) return nullptr;
    return d;
  }
  const std::vector<std::string>& getDeviceNames() const override { return names; }
  const RenderInterfaceCapabilities& getCapabilities() const override { return caps; }
};

}  // namespace

std::unique_ptr<RenderInterface> CreateDeko3DInterface() { return std::make_unique<DkoInterface>(); }

}  // namespace plume
