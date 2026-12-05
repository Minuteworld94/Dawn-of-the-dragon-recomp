"""Switch shader pack builder (WORK_LOG 167).

Turns the game's captured shader containers plus the renderer's own shaders (screen blit, UI
overlay) into one file of deko3d shaders, spyro_shaders_nx.bin, which the Switch build of the plume
renderer loads at start-up. The Switch has no shader translation at run time, so this all happens
here on the PC:

  1. SpyroShaderRecomp --deko3d   container -> HLSL (SPYRO_DEKO3D variant) -> SPIR-V   (dxc)
     dxc                           present_blit.hlsl / ui_overlay.hlsl -> SPIR-V
  2. spirv-cross                   SPIR-V -> GLSL 4.60 (Vulkan flavour)
  3. fix-ups below                 Vulkan-only bits -> what the Switch compiler takes; texture heap
                                   lookups -> bindless handles (GL_ARB_bindless_texture)
  4. uam                           GLSL -> deko3d shader (.dksh)
  5. pack                          spyro_shaders_nx.bin

Run from the project root with the bundled Python:
  TOOLS\\python\\python.exe project\\switch\\shaders\\build_switch_shaders.py
Output: project\\run\\switch_shaders\\spyro_shaders_nx.bin (made from the user's own game, so it
stays in the project folder - never in TOOLS, the repository or a release - same as the PC shader
cache project\\run\\spyro_shaders.bin).

Pack file (little-endian):
  u32 magic 'SNXS' (0x53584E53), u32 version (1), u32 entry count, u32 reserved
  entries[count] = { u64 hash, u32 offset, u32 size, u32 flags, u32 specConstantsMask,
                     u32 reserved[2] }   (32 bytes, sorted by hash)
  flags: bit 0 = pixel (fragment) shader, bit 1 = renderer built-in
  then the .dksh blobs, each at a 256-byte boundary (offsets from the start of the file).
  hash: game shaders = the container hash (plume_shader_cache.cpp); built-ins = 64-bit FNV-1a of
  their name ("present_blit_vs", "present_blit_ps", "present_blit_depthms_ps", "ui_overlay_vs",
  "ui_overlay_ps").

Texture handles: the renderer binds its whole texture and sampler descriptor tables once
(dkCmdBindImageDescriptorSet / dkCmdBindSamplerDescriptorSet); a shader's texture is
handle = texture index | (sampler index << 20) (dkMakeTextureHandle), so the same indices the
D3D12 / Vulkan shaders read from the shared constants work unchanged.
"""

import argparse
import concurrent.futures
import os
import re
import shutil
import struct
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
TOOLS = os.path.join(ROOT, "TOOLS")

RECOMP = os.path.join(TOOLS, "build", "SpyroShaderRecomp", "SpyroShaderRecomp.exe")
DXC = os.path.join(TOOLS, "dxc", "bin", "x64", "dxc.exe")
SPIRV_CROSS = os.path.join(TOOLS, "renderdoc", "plugins", "spirv", "spirv-cross.exe")
UAM = os.path.join(TOOLS, "devkitpro", "tools", "bin", "uam.exe")

SHADER_COMMON = os.path.join(ROOT, "project", "shader_recomp", "shader_common.h")
GAME_SHADERS = os.path.join(ROOT, "project", "run", "shaders")
BUILTIN_DIR = os.path.join(ROOT, "project", "spyro_recomp", "src", "shaders")
OUT = os.path.join(ROOT, "project", "run", "switch_shaders")  # game-derived: not in TOOLS (rule R3)

# (name, hlsl file, entry point, stage)
BUILTINS = [
    ("present_blit_vs", "present_blit.hlsl", "VSMain", "vs"),
    ("present_blit_ps", "present_blit.hlsl", "PSMain", "ps"),
    ("present_blit_depthms_ps", "present_blit.hlsl", "PSDepthMS", "ps"),
    ("ui_overlay_vs", "ui_overlay.hlsl", "VSMain", "vs"),
    ("ui_overlay_ps", "ui_overlay.hlsl", "PSMain", "ps"),
]

FLAG_PIXEL = 1
FLAG_BUILTIN = 2
ALIGN = 256


def fnv1a64(data: bytes) -> int:
    h = 1469598103934665603
    for b in data:
        h = ((h ^ b) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return h


def run(args, what):
    r = subprocess.run(args, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{what} failed ({r.returncode}):\n{r.stdout}{r.stderr}")
    return r


# ---------------------------------------------------------------------------------------------
# GLSL fix-ups (step 3)
# ---------------------------------------------------------------------------------------------

TEXTURE_ARRAYS = r"(?:g_Texture2DDescriptorHeap|g_Texture3DDescriptorHeap|g_TextureCubeDescriptorHeap|g_Textures|g_TexturesMS)"
SAMPLER_ARRAYS = r"(?:g_SamplerDescriptorHeap|g_Samplers)"
CONSTRUCTOR = re.compile(r"\b(sampler2D|sampler3D|samplerCube|sampler2DMS|sampler2DArray)\(\s*" + TEXTURE_ARRAYS + r"\[")
SAMPLER_START = re.compile(r"\s*,\s*(?:" + SAMPLER_ARRAYS + r"\[|(SPIRV_Cross_DummySampler)\s*\))")
CLOSE = re.compile(r"\s*\)")


def take_bracket(s, i):
    """s[i] is just past an opening '['; return (inside, index just past the matching ']')."""
    depth = 1
    for j in range(i, len(s)):
        if s[j] == "[":
            depth += 1
        elif s[j] == "]":
            depth -= 1
            if depth == 0:
                return s[i:j], j + 1
    raise ValueError("unbalanced [")


def rewrite_texture_lookups(src):
    """sampler2D(g_Texture2DDescriptorHeap[A], g_SamplerDescriptorHeap[B])
       -> sampler2D(uvec2(uint(A) | (uint(B) << 20u), 0u))   (a bindless handle)"""
    out = []
    pos = 0
    count = 0
    while True:
        m = CONSTRUCTOR.search(src, pos)
        if not m:
            break
        texture_index, i = take_bracket(src, m.end())
        s = SAMPLER_START.match(src, i)
        if not s:
            raise ValueError("texture lookup without a sampler: " + src[m.start():m.start() + 120])
        if s.group(1):  # SPIRV_Cross_DummySampler (texelFetch / textureSize): any sampler will do
            sampler_index, i = "0", s.end()
        else:
            sampler_index, i = take_bracket(src, s.end())
            c = CLOSE.match(src, i)
            if not c:
                raise ValueError("unexpected texture lookup: " + src[m.start():m.start() + 120])
            i = c.end()
        out.append(src[pos:m.start()])
        out.append(f"{m.group(1)}(uvec2(uint({texture_index}) | (uint({sampler_index}) << 20u), 0u))")
        pos = i
        count += 1
    out.append(src[pos:])
    src = "".join(out)

    # Reads with no sampler (GL_EXT_samplerless_texture_functions: texelFetch / textureSize on
    # the bare table entry): g_TexturesMS[A] -> sampler2DMS(uvec2(uint(A), 0u)); sampler 0 is
    # ignored by those reads.
    out = []
    pos = 0
    for m in BARE_TEXTURE.finditer(src):
        if m.start() < pos:
            continue
        texture_index, i = take_bracket(src, m.end())
        out.append(src[pos:m.start()])
        out.append(f"{BARE_TYPES[m.group(1)]}(uvec2(uint({texture_index}), 0u))")
        pos = i
        count += 1
    out.append(src[pos:])
    return "".join(out), count


BARE_TYPES = {"g_Texture2DDescriptorHeap": "sampler2D", "g_Textures": "sampler2D",
              "g_Texture3DDescriptorHeap": "sampler3D", "g_TextureCubeDescriptorHeap": "samplerCube",
              "g_TexturesMS": "sampler2DMS"}
BARE_TEXTURE = re.compile(r"\b(" + "|".join(BARE_TYPES) + r")\[")

DROP_LINE = [
    re.compile(r"^#extension GL_EXT_samplerless_texture_functions : require$"),
    re.compile(r"^#extension GL_EXT_nonuniform_qualifier : require$"),
    re.compile(r"^#extension GL_EXT_spirv_intrinsics : require$"),
    re.compile(r"^spirv_instruction\(.*\)\s*\w+\s+spvNMax\(.*\);$"),
    # the texture / sampler tables (replaced by bindless handles)
    re.compile(r"^layout\([^)]*\)\s*uniform\s+(?:texture\w+|sampler)\s+\w+(?:\[\])?;$"),
]

# Anything left of these means a fix-up is missing: stop rather than ship a broken shader.
MUST_NOT_REMAIN = ["DescriptorHeap", "g_Textures", "g_Samplers", "set =", "spirv_instruction",
                   "int64", "push_constant", "nonuniformEXT", "SPIRV_Cross_Dummy", "gl_VertexIndex",
                   "gl_InstanceIndex"]


def fix_glsl(src):
    src = src.replace("\r\n", "\n")
    # nonuniformEXT(x) -> (x): every texture index is dynamically uniform here anyway
    src = src.replace("nonuniformEXT(", "(")

    lines = []
    for line in src.split("\n"):
        if any(p.match(line.strip()) for p in DROP_LINE):
            continue
        # uniform buffers: the binding is the deko3d per-stage slot; there are no descriptor sets
        line = re.sub(r"layout\(set = \d+, binding = (\d+)", r"layout(binding = \1", line)
        lines.append(line)
    src = "\n".join(lines)
    src, lookups = rewrite_texture_lookups(src)  # after the table declarations are gone

    # Vulkan names -> GL names (same meaning for the renderer's non-indexed / zero-base draws)
    src = src.replace("gl_VertexIndex", "gl_VertexID").replace("gl_InstanceIndex", "gl_InstanceID")

    header = []
    if lookups:
        header.append("#extension GL_ARB_bindless_texture : require")
    if "spvNMax" in src:
        header.append("#define spvNMax max")  # NaN-ignoring max - what the GPU's max does anyway
    if header:
        if not src.startswith("#version 460\n"):
            raise ValueError("expected '#version 460' first")
        src = src.replace("#version 460\n", "#version 460\n" + "\n".join(header) + "\n", 1)

    for bad in MUST_NOT_REMAIN:
        if bad in src:
            raise ValueError(f"'{bad}' left after the fix-ups")
    return src


# ---------------------------------------------------------------------------------------------
# One shader: SPIR-V -> GLSL -> fixed GLSL -> .dksh
# ---------------------------------------------------------------------------------------------

def convert(name, spv_path, stage, work):
    glsl_raw = os.path.join(work, "glsl", name + ".raw.glsl")
    glsl = os.path.join(work, "glsl", name + ".glsl")
    dksh = os.path.join(work, "dksh", name + ".dksh")
    # Vertex shaders: gl_Position.y negated at the end (--flip-vert-y). The SPIR-V follows Vulkan's
    # clip space (dxc -fvk-invert-y, as plume's Vulkan backend wants: y = -1 at the top), while
    # deko3d by default puts y = +1 at the top (dkCmdBufSetViewports: ScaleY = -height / 2 with
    # OriginUpperLeft). Negated once, every vertex lands where Vulkan puts it - the same picture,
    # and the same triangle winding for culling (test 6: picture upside down, WORK_LOG 167).
    cmd = [SPIRV_CROSS, "--version", "460", "--no-es", "--vulkan-semantics", spv_path, "--output", glsl_raw]
    if stage != "ps":
        cmd.insert(1, "--flip-vert-y")
    run(cmd, f"spirv-cross {name}")
    with open(glsl_raw, "r", encoding="utf-8") as f:
        src = f.read()
    try:
        fixed = fix_glsl(src)
    except ValueError as e:
        raise RuntimeError(f"fix-up {name}: {e}")
    with open(glsl, "w", encoding="utf-8", newline="\n") as f:
        f.write(fixed)
    run([UAM, "-s", "frag" if stage == "ps" else "vert", "-o", dksh, glsl], f"uam {name}")
    with open(dksh, "rb") as f:
        return f.read()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--shaders", default=GAME_SHADERS, help="folder of captured game shader containers")
    ap.add_argument("--out", default=OUT, help="work / output folder")
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--keep-going", action="store_true", help="leave out shaders that fail instead of stopping")
    args = ap.parse_args()

    for tool in (RECOMP, DXC, SPIRV_CROSS, UAM):
        if not os.path.isfile(tool):
            sys.exit(f"missing tool: {tool}")

    work = args.out
    for sub in ("spv", "glsl", "dksh"):
        d = os.path.join(work, sub)
        if os.path.isdir(d):
            shutil.rmtree(d)
        os.makedirs(d)

    # 1. game shaders -> SPIR-V (+ manifest), built-ins -> SPIR-V
    spv_dir = os.path.join(work, "spv")
    print("SPIR-V (SpyroShaderRecomp --deko3d)...", flush=True)
    r = subprocess.run([RECOMP, "--deko3d", args.shaders, spv_dir, SHADER_COMMON], capture_output=True, text=True)
    print((r.stdout + r.stderr).strip().splitlines()[-1] if (r.stdout + r.stderr).strip() else "(no output)")
    if r.returncode != 0 and not args.keep_going:
        sys.exit("SpyroShaderRecomp --deko3d failed:\n" + r.stdout + r.stderr)

    jobs = []  # (hash, flags, specMask, name, spv, stage)
    with open(os.path.join(spv_dir, "manifest.txt"), "r") as f:
        for line in f:
            parts = line.split()
            if len(parts) != 3:
                continue
            h, stage, spec = parts
            jobs.append((int(h, 16), FLAG_PIXEL if stage == "ps" else 0, int(spec), h,
                         os.path.join(spv_dir, h + ".spv"), stage))

    for name, hlsl, entry, stage in BUILTINS:
        spv = os.path.join(spv_dir, name + ".spv")
        cmd = [DXC, "-nologo", "-spirv", "-fvk-use-dx-layout", "-DSPYRO_DEKO3D", "-T",
               ("ps_6_0" if stage == "ps" else "vs_6_0"), "-E", entry, "-Fo", spv,
               os.path.join(BUILTIN_DIR, hlsl)]
        if stage == "vs":
            cmd.insert(4, "-fvk-invert-y")
        run(cmd, f"dxc {name}")
        jobs.append((fnv1a64(name.encode()), FLAG_BUILTIN | (FLAG_PIXEL if stage == "ps" else 0), 0, name, spv, stage))

    # 2-4. SPIR-V -> .dksh, in parallel (each step is its own process)
    print(f"GLSL + deko3d for {len(jobs)} shaders ({args.jobs} at a time)...", flush=True)
    results = {}
    failures = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        futures = {pool.submit(convert, j[3], j[4], j[5], work): j for j in jobs}
        for fut in concurrent.futures.as_completed(futures):
            j = futures[fut]
            try:
                results[j[0]] = (j, fut.result())
            except Exception as e:  # noqa: BLE001 - report every failure, then decide
                failures.append((j[3], str(e)))

    for name, err in sorted(failures):
        print(f"FAILED {name}: {err.strip()[:2000]}")
    builtin_failed = [n for n, _ in failures if not re.fullmatch(r"[0-9A-F]{16}", n)]
    if failures and (not args.keep_going or builtin_failed):
        sys.exit(f"{len(failures)} shader(s) failed")

    # 5. pack
    entries = sorted(results.values(), key=lambda r: r[0][0])
    header_size = 16 + 32 * len(entries)
    blobs = bytearray()
    table = bytearray()
    base = (header_size + ALIGN - 1) // ALIGN * ALIGN
    for (h, flags, spec, _name, _spv, _stage), data in entries:
        while (base + len(blobs)) % ALIGN:
            blobs.append(0)
        table += struct.pack("<QIIIIII", h, base + len(blobs), len(data), flags, spec, 0, 0)
        blobs += data
    out = bytearray(struct.pack("<IIII", 0x53584E53, 1, len(entries), 0)) + table
    out += b"\0" * (base - len(out))
    out += blobs
    pack = os.path.join(work, "spyro_shaders_nx.bin")
    with open(pack, "wb") as f:
        f.write(out)
    print(f"{pack}: {len(entries)} shaders ({len(failures)} left out), {len(out) // 1024} KB")


if __name__ == "__main__":
    main()
