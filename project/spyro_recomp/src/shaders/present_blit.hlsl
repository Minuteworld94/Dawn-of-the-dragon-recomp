// plume renderer: draws the game's front buffer into the window (WORK_LOG 106). Uses the same
// root signature as the translated game shaders (plume_renderer.cpp CreateLayout): textures in
// t0 space0, samplers in s0 space3, the root constant b3 space4 = descriptor index of the image.
// Compiled at build time by dxc (CMakeLists.txt) into present_blit_vs.h / present_blit_ps.h.

// Vulkan (SPIR-V, WORK_LOG 156): the same 16 bytes as push constants - scalars only, so the
// offsets (0 / 4 / 8 / 12) are the D3D ones whatever layout rules apply.

Texture2D<float4> g_Textures[] : register(t0, space0);
SamplerState g_Samplers[] : register(s0, space3);

#ifdef __spirv__
struct BlitConstants
{
    uint Texture;
    float DotX, DotY;
    float DotRadius;
    float Aspect;
};
#ifdef SPYRO_DEKO3D
// The Switch (WORK_LOG 167): no push constants - the same scalars in uniform buffer 3, which the
// renderer fills inline in the command list (dkCmdPushConstants).
ConstantBuffer<BlitConstants> g_Blit : register(b3, space4);
#else
[[vk::push_constant]] BlitConstants g_Blit;
#endif
#define g_Texture g_Blit.Texture
#define g_Dot float2(g_Blit.DotX, g_Blit.DotY)
#define g_DotRadius g_Blit.DotRadius
#define g_Aspect g_Blit.Aspect
#else
cbuffer Blit : register(b3, space4)
{
    uint g_Texture;
    float2 g_Dot;       // lock-on target dot centre, 0..1 across the picture (spyro_lockon.cpp)
    float g_DotRadius;  // in picture heights; 0 = no dot
    float g_Aspect;     // the picture's width / height (16:9, or 16:10 - WORK_LOG 159)
};
#endif

struct VsOut
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

// One triangle covering the viewport.
VsOut VSMain(uint id : SV_VertexID)
{
    VsOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}

float4 PSMain(VsOut i) : SV_Target
{
    // Sampler 1 = linear, clamp.
    float3 c = g_Textures[g_Texture].Sample(g_Samplers[1], i.uv).rgb;
    if (g_DotRadius > 0.0)
    {
        // White dot with a soft dark rim (x distances in picture heights).
        float2 d = (i.uv - g_Dot) * float2(g_Aspect, 1.0);
        float r = length(d) / g_DotRadius;
        float px = fwidth(r);
        float rim = 1.0 - smoothstep(1.45 - px, 1.45 + px, r);
        float disc = 1.0 - smoothstep(1.0 - px, 1.0 + px, r);
        c = lerp(c, float3(0.0, 0.0, 0.0), rim * 0.45);
        c = lerp(c, float3(1.0, 1.0, 1.0), disc * 0.95);
    }
    return float4(c, 1.0);
}

// MSAA (WORK_LOG 140): a multisampled depth buffer -> the R32_FLOAT texture of a depth Resolve.
// The same texture descriptors are bound at space0, 1 and 2 (plume_renderer.cpp CreateLayout),
// so space1 can view them as multisampled textures. Sample 0 is copied (the target is the same
// size as the depth buffer: one pixel each).
Texture2DMS<float> g_TexturesMS[] : register(t0, space1);

float4 PSDepthMS(VsOut i) : SV_Target
{
    return g_TexturesMS[g_Texture].Load(int2(i.pos.xy), 0).xxxx;
}
