#include "DX12ShaderCompiler.h"
#include "../config/Logger.h"

#include <d3dcompiler.h>
#include <cstring>

namespace sw {

namespace {

std::wstring ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_ACP, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::wstring ToWideAscii(const char* s) {
    if (!s) return {};
    std::wstring out;
    while (*s) {
        out.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*s++)));
    }
    return out;
}

} // namespace

bool DX12ShaderCompiler::Init(const std::string& dllDir) {
    if (m_compiler && m_utils) {
        return true;
    }

    // Load dxil.dll first from dllDir so dxcompiler.dll signs DXIL cleanly regardless of DLL search order.
    if (!dllDir.empty()) {
        m_dxilMod = LoadLibraryA((dllDir + "dxil.dll").c_str());
    }
    if (!m_dxilMod) {
        m_dxilMod = LoadLibraryA("dxil.dll");
    }

    if (!dllDir.empty()) {
        m_dxcMod = LoadLibraryA((dllDir + "dxcompiler.dll").c_str());
    }
    if (!m_dxcMod) {
        m_dxcMod = LoadLibraryA("dxcompiler.dll");
    }

    if (!m_dxcMod) {
        SW_LOG_INFO("DX12ShaderCompiler: dxcompiler.dll not found; will use D3DCompile SM 5.0 fallback");
        return false;
    }

    auto fnCreate = reinterpret_cast<DxcCreateInstanceProc>(GetProcAddress(m_dxcMod, "DxcCreateInstance"));
    if (!fnCreate) {
        SW_LOG_ERROR("DX12ShaderCompiler: missing DxcCreateInstance in dxcompiler.dll");
        Shutdown();
        return false;
    }

    HRESULT hr = fnCreate(CLSID_DxcUtils, __uuidof(IDxcUtils), reinterpret_cast<void**>(m_utils.GetAddressOf()));
    if (FAILED(hr) || !m_utils) {
        SW_LOG_ERROR("DX12ShaderCompiler: DxcCreateInstance(CLSID_DxcUtils) failed (0x%08X)", hr);
        Shutdown();
        return false;
    }

    hr = fnCreate(CLSID_DxcCompiler, __uuidof(IDxcCompiler3), reinterpret_cast<void**>(m_compiler.GetAddressOf()));
    if (FAILED(hr) || !m_compiler) {
        SW_LOG_ERROR("DX12ShaderCompiler: DxcCreateInstance(CLSID_DxcCompiler) failed (0x%08X)", hr);
        Shutdown();
        return false;
    }

    SW_LOG_INFO("DX12ShaderCompiler ready (dxcompiler.dll SM 6.5 DXIL)");
    return true;
}

void DX12ShaderCompiler::Shutdown() {
    m_compiler.Reset();
    m_utils.Reset();
    if (m_dxcMod) {
        FreeLibrary(m_dxcMod);
        m_dxcMod = nullptr;
    }
    if (m_dxilMod) {
        FreeLibrary(m_dxilMod);
        m_dxilMod = nullptr;
    }
}

bool DX12ShaderCompiler::CompileWithDXC(const std::wstring& wPath,
                                        const std::wstring& wEntry,
                                        const std::wstring& wTarget,
                                        const std::vector<std::wstring>& dxcDefines,
                                        std::vector<uint8_t>& outBytecode) {
    if (!HasDXC()) return false;

    Microsoft::WRL::ComPtr<IDxcBlobEncoding> sourceBlob;
    UINT32 codePage = CP_UTF8;
    HRESULT hr = m_utils->LoadFile(wPath.c_str(), &codePage, &sourceBlob);
    if (FAILED(hr) || !sourceBlob) {
        SW_LOG_ERROR("DXC LoadFile failed (hr=0x%08X)", hr);
        return false;
    }

    DxcBuffer srcBuf{};
    srcBuf.Ptr = sourceBlob->GetBufferPointer();
    srcBuf.Size = sourceBlob->GetBufferSize();
    srcBuf.Encoding = DXC_CP_UTF8;

    std::vector<const wchar_t*> args = {
        wPath.c_str(),
        L"-E", wEntry.c_str(),
        L"-T", wTarget.c_str(),
        L"-O3"
    };
    for (const auto& def : dxcDefines) {
        args.push_back(L"-D");
        args.push_back(def.c_str());
    }

    Microsoft::WRL::ComPtr<IDxcResult> result;
    hr = m_compiler->Compile(&srcBuf, args.data(), static_cast<UINT32>(args.size()),
                             nullptr, __uuidof(IDxcResult), reinterpret_cast<void**>(result.GetAddressOf()));
    if (FAILED(hr) || !result) {
        SW_LOG_ERROR("DXC Compile call failed (hr=0x%08X)", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<IDxcBlobUtf8> errors;
    if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, __uuidof(IDxcBlobUtf8),
                                    reinterpret_cast<void**>(errors.GetAddressOf()), nullptr)) &&
        errors && errors->GetStringLength() > 0) {
        SW_LOG_ERROR("DXC diagnostics: %s", errors->GetStringPointer());
    }

    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    if (FAILED(status)) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDxcBlob> objBlob;
    hr = result->GetOutput(DXC_OUT_OBJECT, __uuidof(IDxcBlob),
                           reinterpret_cast<void**>(objBlob.GetAddressOf()), nullptr);
    if (FAILED(hr) || !objBlob || objBlob->GetBufferSize() == 0) {
        SW_LOG_ERROR("DXC failed to emit DXIL object (hr=0x%08X)", hr);
        return false;
    }

    outBytecode.resize(objBlob->GetBufferSize());
    std::memcpy(outBytecode.data(), objBlob->GetBufferPointer(), objBlob->GetBufferSize());
    return true;
}

bool DX12ShaderCompiler::CompileWithFXC(const std::wstring& wPath,
                                        const char* entryPoint,
                                        const char* target,
                                        std::vector<uint8_t>& outBytecode) {
    Microsoft::WRL::ComPtr<ID3DBlob> code;
    Microsoft::WRL::ComPtr<ID3DBlob> err;
    HRESULT hr = D3DCompileFromFile(wPath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                    entryPoint, target,
                                    D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS,
                                    0, &code, &err);
    if (FAILED(hr) || !code) {
        const char* msg = err ? static_cast<const char*>(err->GetBufferPointer()) : "unknown";
        SW_LOG_ERROR("D3DCompileFromFile(%s:%s) failed (0x%08X): %s", entryPoint, target, hr, msg);
        return false;
    }

    outBytecode.resize(code->GetBufferSize());
    std::memcpy(outBytecode.data(), code->GetBufferPointer(), code->GetBufferSize());
    return true;
}

bool DX12ShaderCompiler::CompileShader(const std::string& filePath,
                                       const char* entryPoint,
                                       const char* targetSM65,
                                       const char* targetSM50,
                                       std::vector<uint8_t>& outBytecode,
                                       const std::vector<std::wstring>& dxcDefines) {
    outBytecode.clear();
    const std::wstring wPath = ToWide(filePath);

    if (HasDXC() && targetSM65) {
        if (CompileWithDXC(wPath, ToWideAscii(entryPoint), ToWideAscii(targetSM65), dxcDefines, outBytecode)) {
            SW_LOG_INFO("Compiled '%s' (%s -> %s via DXC DXIL, %zu bytes)",
                        entryPoint, filePath.c_str(), targetSM65, outBytecode.size());
            return true;
        }
        SW_LOG_ERROR("DXC SM 6.5 compile failed for %s:%s; falling back to D3DCompile %s",
                     entryPoint, targetSM65, targetSM50 ? targetSM50 : "none");
    }

    if (targetSM50 && CompileWithFXC(wPath, entryPoint, targetSM50, outBytecode)) {
        SW_LOG_INFO("Compiled '%s' (%s -> %s via D3DCompile DXBC, %zu bytes)",
                    entryPoint, filePath.c_str(), targetSM50, outBytecode.size());
        return true;
    }
    return false;
}

} // namespace sw
