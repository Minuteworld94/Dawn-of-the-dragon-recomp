#pragma once

struct DxcCompiler
{
    IDxcCompiler3* dxcCompiler = nullptr;

    DxcCompiler();
    ~DxcCompiler();

    // deko3d: the Switch variant (SPYRO_DEKO3D, SPIR-V for the GLSL step - WORK_LOG 167).
    IDxcBlob* compile(const std::string& shaderSource, bool compilePixelShader, bool compileLibrary, bool compileSpirv,
                      bool deko3d = false);
};
