#pragma once

#include <Windows.h>
#include <Unknwn.h>
#include <dxcapi.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

namespace sw {

class DX12ShaderCompiler {
public:
    bool Init(const std::string& dllDir);
    void Shutdown();

    bool HasDXC() const { return m_compiler != nullptr && m_utils != nullptr; }

    // Compiles HLSL to DXIL SM 6.5 via dxcompiler.dll when available,
    // automatically falling back to D3DCompile SM 5.0 DXBC otherwise.
    bool CompileShader(const std::string& filePath,
                       const char* entryPoint,
                       const char* targetSM65,
                       const char* targetSM50,
                       std::vector<uint8_t>& outBytecode,
                       const std::vector<std::wstring>& dxcDefines = {});

private:
    bool CompileWithDXC(const std::wstring& wPath,
                        const std::wstring& wEntry,
                        const std::wstring& wTarget,
                        const std::vector<std::wstring>& dxcDefines,
                        std::vector<uint8_t>& outBytecode);
    bool CompileWithFXC(const std::wstring& wPath,
                        const char* entryPoint,
                        const char* target,
                        std::vector<uint8_t>& outBytecode);

    HMODULE m_dxilMod = nullptr;
    HMODULE m_dxcMod  = nullptr;
    Microsoft::WRL::ComPtr<IDxcUtils>     m_utils;
    Microsoft::WRL::ComPtr<IDxcCompiler3> m_compiler;
};

} // namespace sw
