#include "DX12RayTracing.h"
#include "../config/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sw {

namespace {

uint64_t AlignUp64(uint64_t v, uint64_t a) {
    return (v + a - 1ull) & ~(a - 1ull);
}

float ComputeLuminance(const Float4& c) {
    return c.x * 0.299f + c.y * 0.587f + c.z * 0.114f;
}

} // namespace

bool DX12RayTracing::BLASKey::operator==(const BLASKey& o) const {
    return std::memcmp(this, &o, sizeof(BLASKey)) == 0;
}

size_t DX12RayTracing::BLASKeyHash::operator()(const BLASKey& k) const {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&k);
    size_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(BLASKey); ++i) {
        h ^= bytes[i];
        h *= 16777619u;
    }
    return h;
}

bool DX12RayTracing::CreateBufferResource(uint64_t sizeBytes,
                                          D3D12_HEAP_TYPE heapType,
                                          D3D12_RESOURCE_FLAGS flags,
                                          D3D12_RESOURCE_STATES initState,
                                          Microsoft::WRL::ComPtr<ID3D12Resource>& outRes) {
    outRes.Reset();
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = heapType;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = std::max<uint64_t>(256ull, sizeBytes);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    rd.Flags = flags;

    HRESULT hr = m_device->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_NONE, &rd, initState, nullptr,
        __uuidof(ID3D12Resource), reinterpret_cast<void**>(outRes.GetAddressOf()));
    return SUCCEEDED(hr) && outRes != nullptr;
}

void DX12RayTracing::EmitUavBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    b.UAV.pResource = res;
    cmd->ResourceBarrier(1, &b);
}

bool DX12RayTracing::EnsureScratch(ID3D12GraphicsCommandList4* cmd4,
                                   uint64_t neededBytes,
                                   uint64_t& curOffset,
                                   uint64_t nextFenceValue) {
    const uint64_t alignedNeeded = AlignUp64(neededBytes, 256ull);
    if (alignedNeeded > m_scratchSize) {
        const uint64_t newSize = std::max(m_scratchSize * 2ull, alignedNeeded);
        Microsoft::WRL::ComPtr<ID3D12Resource> newScratch;
        if (!CreateBufferResource(newSize, D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_COMMON, newScratch)) {
            SW_LOG_ERROR("DX12RayTracing: failed growing scratch buffer (%llu bytes)", newSize);
            return false;
        }
        if (m_scratchBuffer) {
            m_deferredReleases.push_back({nextFenceValue, std::move(m_scratchBuffer)});
        }
        m_scratchBuffer = std::move(newScratch);
        m_scratchSize = newSize;
        curOffset = 0;
    } else if (curOffset + alignedNeeded > m_scratchSize) {
        EmitUavBarrier(cmd4, m_scratchBuffer.Get());
        curOffset = 0;
    }
    return true;
}

bool DX12RayTracing::EnsureTlasSize(FrameRTResources& fc, uint64_t neededBytes, uint64_t nextFenceValue) {
    if (neededBytes <= fc.tlasSize && fc.tlasBuffer) {
        return true;
    }
    const uint64_t newSize = std::max(fc.tlasSize * 2ull, AlignUp64(neededBytes, 256ull));
    Microsoft::WRL::ComPtr<ID3D12Resource> newTlas;
    if (!CreateBufferResource(newSize, D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, newTlas)) {
        SW_LOG_ERROR("DX12RayTracing: failed growing TLAS buffer (%llu bytes)", newSize);
        return false;
    }
    if (fc.tlasBuffer) {
        m_deferredReleases.push_back({nextFenceValue, std::move(fc.tlasBuffer)});
    }
    fc.tlasBuffer = std::move(newTlas);
    fc.tlasSize = newSize;
    return true;
}

bool DX12RayTracing::Init(ID3D12Device* device, ID3D12GraphicsCommandList* initCmdList) {
    m_ready = false;
    if (!device || !initCmdList) return false;
    m_device = device;

    if (FAILED(device->QueryInterface(__uuidof(ID3D12Device5),
                                      reinterpret_cast<void**>(m_device5.GetAddressOf()))) || !m_device5) {
        SW_LOG_INFO("DX12RayTracing: ID3D12Device5 not available");
        return false;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS5 opts5{};
    if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opts5, sizeof(opts5))) ||
        opts5.RaytracingTier < D3D12_RAYTRACING_TIER_1_1) {
        SW_LOG_INFO("DX12RayTracing: DXR Tier 1.1 not supported (tier=%d)", static_cast<int>(opts5.RaytracingTier));
        m_device5.Reset();
        return false;
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> cmd4;
    if (FAILED(initCmdList->QueryInterface(__uuidof(ID3D12GraphicsCommandList4),
                                           reinterpret_cast<void**>(cmd4.GetAddressOf()))) || !cmd4) {
        SW_LOG_INFO("DX12RayTracing: ID3D12GraphicsCommandList4 not available");
        m_device5.Reset();
        return false;
    }

    m_scratchSize = kInitialScratchBytes;
    if (!CreateBufferResource(m_scratchSize, D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_COMMON, m_scratchBuffer)) {
        SW_LOG_ERROR("DX12RayTracing: failed creating scratch buffer");
        Shutdown();
        return false;
    }

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        auto& fc = m_frames[i];
        fc.tlasSize = kInitialTlasBytes;
        if (!CreateBufferResource(fc.tlasSize, D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, fc.tlasBuffer) ||
            !CreateBufferResource(kTransientBlasArenaBytes, D3D12_HEAP_TYPE_DEFAULT,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE, fc.transientBlasArena) ||
            !CreateBufferResource(static_cast<uint64_t>(kMaxRTInstances) * sizeof(D3D12_RAYTRACING_INSTANCE_DESC),
                                  D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                  D3D12_RESOURCE_STATE_GENERIC_READ, fc.instanceDescUpload) ||
            !CreateBufferResource(static_cast<uint64_t>(kMaxRTInstances) * sizeof(RTInstanceMeta),
                                  D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                  D3D12_RESOURCE_STATE_GENERIC_READ, fc.instanceMetaUpload) ||
            !CreateBufferResource(AlignUp64(sizeof(HLSLRayTracingCB), 256ull),
                                  D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                                  D3D12_RESOURCE_STATE_GENERIC_READ, fc.rtCbUpload)) {
            SW_LOG_ERROR("DX12RayTracing: failed creating per-frame resources (%u)", i);
            Shutdown();
            return false;
        }

        D3D12_RANGE rr{0, 0};
        if (FAILED(fc.instanceDescUpload->Map(0, &rr, reinterpret_cast<void**>(&fc.instanceDescCpu))) ||
            FAILED(fc.instanceMetaUpload->Map(0, &rr, reinterpret_cast<void**>(&fc.instanceMetaCpu))) ||
            FAILED(fc.rtCbUpload->Map(0, &rr, reinterpret_cast<void**>(&fc.rtCbCpu)))) {
            SW_LOG_ERROR("DX12RayTracing: failed mapping upload buffers (%u)", i);
            Shutdown();
            return false;
        }
        std::memset(fc.rtCbCpu, 0, sizeof(HLSLRayTracingCB));
    }

    // Build dummy 1-triangle BLAS + TLAS far outside scene bounds so t2/t3 are always valid GPU VAs
    const float dummyTri[9] = {
        1e6f, 1e6f, 1e6f,
        1e6f + 1.0f, 1e6f, 1e6f,
        1e6f, 1e6f + 1.0f, 1e6f
    };
    if (!CreateBufferResource(256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_GENERIC_READ, m_dummyVertsBuf) ||
        !CreateBufferResource(256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_GENERIC_READ, m_dummyInstDescBuf) ||
        !CreateBufferResource(256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE,
                              D3D12_RESOURCE_STATE_GENERIC_READ, m_dummyMetaBuf)) {
        Shutdown();
        return false;
    }

    {
        void* p = nullptr;
        D3D12_RANGE rr{0, 0};
        if (SUCCEEDED(m_dummyVertsBuf->Map(0, &rr, &p))) {
            std::memcpy(p, dummyTri, sizeof(dummyTri));
            m_dummyVertsBuf->Unmap(0, nullptr);
        }
        if (SUCCEEDED(m_dummyMetaBuf->Map(0, &rr, &p))) {
            RTInstanceMeta meta{};
            meta.albedoAndMetal = {0.5f, 0.5f, 0.5f, 0.0f};
            meta.centerAndRadius = {1e6f, 1e6f, 1e6f, 1.0f};
            std::memcpy(p, &meta, sizeof(meta));
            m_dummyMetaBuf->Unmap(0, nullptr);
        }
    }

    D3D12_RAYTRACING_GEOMETRY_DESC dummyGeo{};
    dummyGeo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
    dummyGeo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
    dummyGeo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
    dummyGeo.Triangles.VertexCount = 3;
    dummyGeo.Triangles.VertexBuffer.StartAddress = m_dummyVertsBuf->GetGPUVirtualAddress();
    dummyGeo.Triangles.VertexBuffer.StrideInBytes = sizeof(float) * 3;

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS blasIn{};
    blasIn.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    blasIn.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    blasIn.NumDescs = 1;
    blasIn.pGeometryDescs = &dummyGeo;
    blasIn.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO blasInfo{};
    m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&blasIn, &blasInfo);

    if (!CreateBufferResource(AlignUp64(blasInfo.ResultDataMaxSizeInBytes, 256ull),
                              D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                              m_dummyBlasBuf)) {
        Shutdown();
        return false;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC blasBuild{};
    blasBuild.Inputs = blasIn;
    blasBuild.DestAccelerationStructureData = m_dummyBlasBuf->GetGPUVirtualAddress();
    blasBuild.ScratchAccelerationStructureData = m_scratchBuffer->GetGPUVirtualAddress();
    cmd4->BuildRaytracingAccelerationStructure(&blasBuild, 0, nullptr);
    EmitUavBarrier(cmd4.Get(), m_dummyBlasBuf.Get());
    EmitUavBarrier(cmd4.Get(), m_scratchBuffer.Get());

    {
        void* p = nullptr;
        D3D12_RANGE rr{0, 0};
        if (SUCCEEDED(m_dummyInstDescBuf->Map(0, &rr, &p))) {
            D3D12_RAYTRACING_INSTANCE_DESC inst{};
            inst.Transform[0][0] = 1.0f;
            inst.Transform[1][1] = 1.0f;
            inst.Transform[2][2] = 1.0f;
            inst.InstanceMask = 0xFF;
            inst.AccelerationStructure = m_dummyBlasBuf->GetGPUVirtualAddress();
            std::memcpy(p, &inst, sizeof(inst));
            m_dummyInstDescBuf->Unmap(0, nullptr);
        }
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlasIn{};
    tlasIn.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tlasIn.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tlasIn.NumDescs = 1;
    tlasIn.InstanceDescs = m_dummyInstDescBuf->GetGPUVirtualAddress();
    tlasIn.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlasInfo{};
    m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&tlasIn, &tlasInfo);

    if (!CreateBufferResource(AlignUp64(tlasInfo.ResultDataMaxSizeInBytes, 256ull),
                              D3D12_HEAP_TYPE_DEFAULT,
                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                              D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                              m_dummyTlasBuf)) {
        Shutdown();
        return false;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tlasBuild{};
    tlasBuild.Inputs = tlasIn;
    tlasBuild.DestAccelerationStructureData = m_dummyTlasBuf->GetGPUVirtualAddress();
    tlasBuild.ScratchAccelerationStructureData = m_scratchBuffer->GetGPUVirtualAddress();
    cmd4->BuildRaytracingAccelerationStructure(&tlasBuild, 0, nullptr);
    EmitUavBarrier(cmd4.Get(), m_dummyTlasBuf.Get());
    EmitUavBarrier(cmd4.Get(), m_scratchBuffer.Get());

    m_dummyTlasVA  = m_dummyTlasBuf->GetGPUVirtualAddress();
    m_dummyMetaVA  = m_dummyMetaBuf->GetGPUVirtualAddress();
    m_activeTlasVA = m_dummyTlasVA;
    m_activeMetaVA = m_dummyMetaVA;
    m_activeCbVA   = m_frames[0].rtCbUpload->GetGPUVirtualAddress();

    m_ready = true;
    SW_LOG_INFO("DX12RayTracing initialized cleanly (DXR Tier 1.1 inline RayQuery active)");
    return true;
}

void DX12RayTracing::Shutdown() {
    m_ready = false;
    m_blasCache.clear();
    m_dynLightCandidates.clear();
    m_deferredReleases.clear();

    m_dummyTlasVA = 0;
    m_dummyMetaVA = 0;
    m_activeTlasVA = 0;
    m_activeMetaVA = 0;
    m_activeCbVA = 0;

    m_dummyMetaBuf.Reset();
    m_dummyInstDescBuf.Reset();
    m_dummyTlasBuf.Reset();
    m_dummyBlasBuf.Reset();
    m_dummyVertsBuf.Reset();

    for (auto& fc : m_frames) {
        if (fc.instanceDescUpload && fc.instanceDescCpu) {
            fc.instanceDescUpload->Unmap(0, nullptr);
            fc.instanceDescCpu = nullptr;
        }
        if (fc.instanceMetaUpload && fc.instanceMetaCpu) {
            fc.instanceMetaUpload->Unmap(0, nullptr);
            fc.instanceMetaCpu = nullptr;
        }
        if (fc.rtCbUpload && fc.rtCbCpu) {
            fc.rtCbUpload->Unmap(0, nullptr);
            fc.rtCbCpu = nullptr;
        }
        fc.rtCbUpload.Reset();
        fc.instanceMetaUpload.Reset();
        fc.instanceDescUpload.Reset();
        fc.transientBlasArena.Reset();
        fc.tlasBuffer.Reset();
        fc.tlasSize = 0;
        fc.transientBlasOffset = 0;
    }

    m_scratchBuffer.Reset();
    m_scratchSize = 0;
    m_device5.Reset();
    m_device = nullptr;
}

void DX12RayTracing::OnBufferModifiedOrDestroyed(BufferHandle handle, uint64_t retireFenceValue) {
    if (!m_ready || handle == 0) return;
    for (auto it = m_blasCache.begin(); it != m_blasCache.end(); ) {
        if (it->first.vb == handle || it->first.ib == handle) {
            if (it->second.buffer) {
                m_deferredReleases.push_back({retireFenceValue, std::move(it->second.buffer)});
            }
            it = m_blasCache.erase(it);
        } else {
            ++it;
        }
    }
}

void DX12RayTracing::RetireDeferred(uint64_t completedFenceValue) {
    while (!m_deferredReleases.empty() && m_deferredReleases.front().fenceValue <= completedFenceValue) {
        m_deferredReleases.pop_front();
    }
}

void DX12RayTracing::AddDynamicLightCandidate(const Float4& posWorld, const Float4& colorRGB, float approxRadius) {
    if (!m_ready) return;
    if (ComputeLuminance(colorRGB) < 0.05f) return;
    m_dynLightCandidates.push_back({posWorld, colorRGB, std::clamp(approxRadius, 12.0f, 350.0f)});
}

void DX12RayTracing::BuildScene(ID3D12GraphicsCommandList* cmd,
                                uint32_t frameIdx,
                                uint64_t frameNumber,
                                const std::vector<RTBuildItem>& items,
                                const Float4& cameraPosWorld,
                                const DebugOverrides& overrides,
                                uint64_t nextFenceValue) {
    if (!m_ready || !cmd) return;

    auto& fc = m_frames[frameIdx % kFrameCount];
    m_activeCbVA   = fc.rtCbUpload->GetGPUVirtualAddress();
    m_activeTlasVA = m_dummyTlasVA;
    m_activeMetaVA = m_dummyMetaVA;

    auto writeDisabledCB = [&]() {
        HLSLRayTracingCB cb{};
        cb.FrameIndex = static_cast<uint32_t>(frameNumber);
        *fc.rtCbCpu = cb;
        m_lastTlasInstances = 0;
        m_lastDynLights = 0;
        m_dynLightCandidates.clear();
    };

    if (!overrides.rtEnabled || items.empty()) {
        writeDisabledCB();
        return;
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList4> cmd4;
    if (FAILED(cmd->QueryInterface(__uuidof(ID3D12GraphicsCommandList4),
                                   reinterpret_cast<void**>(cmd4.GetAddressOf()))) || !cmd4) {
        writeDisabledCB();
        return;
    }

    uint64_t scratchOffset = 0;
    fc.transientBlasOffset = 0;
    uint32_t instCount = 0;
    bool builtAnyBlas = false;

    const size_t maxItems = std::min<size_t>(items.size(), kMaxRTInstances);
    for (size_t i = 0; i < maxItems; ++i) {
        const auto& item = items[i];
        if (!item.vbGpuVA || item.vertexStride < 12 || (item.vertexStride % 4u) != 0 ||
            item.baseVertex < 0 || item.primCount == 0) {
            continue;
        }

        const uint32_t totalVerts = item.vbSizeBytes / item.vertexStride;
        if (static_cast<uint32_t>(item.baseVertex) >= totalVerts) {
            continue;
        }

        D3D12_RAYTRACING_GEOMETRY_DESC geo{};
        geo.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        geo.Flags = D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        geo.Triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        geo.Triangles.VertexBuffer.StrideInBytes = item.vertexStride;

        if (item.hasIB) {
            const uint32_t elemBytes = item.index32 ? 4u : 2u;
            const uint64_t idxOffset = static_cast<uint64_t>(item.startIndexOrVertex) * elemBytes;
            const uint64_t idxBytes  = static_cast<uint64_t>(item.primCount) * 3ull * elemBytes;
            if (!item.ibGpuVA || idxOffset + idxBytes > item.ibSizeBytes) {
                continue;
            }
            geo.Triangles.IndexFormat  = item.index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
            geo.Triangles.IndexCount   = item.primCount * 3u;
            geo.Triangles.IndexBuffer  = item.ibGpuVA + idxOffset;
            geo.Triangles.VertexCount  = totalVerts - static_cast<uint32_t>(item.baseVertex);
            geo.Triangles.VertexBuffer.StartAddress = item.vbGpuVA + static_cast<uint64_t>(item.baseVertex) * item.vertexStride;
        } else {
            const uint32_t vertCount = item.primCount * 3u;
            const uint64_t vertOffset = static_cast<uint64_t>(item.startIndexOrVertex) * item.vertexStride;
            const uint64_t vertBytes  = static_cast<uint64_t>(vertCount) * item.vertexStride;
            if (vertOffset + vertBytes > item.vbSizeBytes) {
                continue;
            }
            geo.Triangles.IndexFormat = DXGI_FORMAT_UNKNOWN;
            geo.Triangles.IndexCount  = 0;
            geo.Triangles.IndexBuffer = 0;
            geo.Triangles.VertexCount = vertCount;
            geo.Triangles.VertexBuffer.StartAddress = item.vbGpuVA + vertOffset;
        }

        if (geo.Triangles.VertexCount < 3) {
            continue;
        }

        const bool isStatic = !item.vbIsDynamic && (!item.hasIB || !item.ibIsDynamic) &&
                              item.vbHandle != 0 && (!item.hasIB || item.ibHandle != 0);

        D3D12_GPU_VIRTUAL_ADDRESS blasGpuVA = 0;
        if (isStatic) {
            BLASKey key{};
            key.vb                 = item.vbHandle;
            key.ib                 = item.hasIB ? item.ibHandle : 0;
            key.baseVertex         = item.baseVertex;
            key.startIndexOrVertex = item.startIndexOrVertex;
            key.primCount          = item.primCount;
            key.vertexStride       = item.vertexStride;
            key.hasIB              = item.hasIB ? 1 : 0;
            key.index32            = item.index32 ? 1 : 0;

            auto it = m_blasCache.find(key);
            if (it != m_blasCache.end() && it->second.buffer) {
                blasGpuVA = it->second.buffer->GetGPUVirtualAddress();
            } else {
                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
                inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
                inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
                inputs.NumDescs = 1;
                inputs.pGeometryDescs = &geo;
                inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

                D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pre{};
                m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &pre);

                const uint64_t resSize = AlignUp64(pre.ResultDataMaxSizeInBytes, 256ull);
                const uint64_t scrSize = AlignUp64(pre.ScratchDataSizeInBytes, 256ull);

                Microsoft::WRL::ComPtr<ID3D12Resource> blasRes;
                if (!CreateBufferResource(resSize, D3D12_HEAP_TYPE_DEFAULT,
                                          D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                          D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                                          blasRes)) {
                    continue;
                }
                if (!EnsureScratch(cmd4.Get(), scrSize, scratchOffset, nextFenceValue)) {
                    continue;
                }

                D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc{};
                buildDesc.Inputs = inputs;
                buildDesc.DestAccelerationStructureData = blasRes->GetGPUVirtualAddress();
                buildDesc.ScratchAccelerationStructureData = m_scratchBuffer->GetGPUVirtualAddress() + scratchOffset;
                scratchOffset += scrSize;

                cmd4->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);
                builtAnyBlas = true;

                blasGpuVA = blasRes->GetGPUVirtualAddress();
                m_blasCache.emplace(key, CachedBLAS{std::move(blasRes), resSize});
            }
        } else {
            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS inputs{};
            inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
            inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
            inputs.NumDescs = 1;
            inputs.pGeometryDescs = &geo;
            inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;

            D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO pre{};
            m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&inputs, &pre);

            const uint64_t resSize = AlignUp64(pre.ResultDataMaxSizeInBytes, 256ull);
            const uint64_t scrSize = AlignUp64(pre.ScratchDataSizeInBytes, 256ull);

            if (fc.transientBlasOffset + resSize > kTransientBlasArenaBytes) {
                continue;
            }
            if (!EnsureScratch(cmd4.Get(), scrSize, scratchOffset, nextFenceValue)) {
                continue;
            }

            const D3D12_GPU_VIRTUAL_ADDRESS destVA = fc.transientBlasArena->GetGPUVirtualAddress() + fc.transientBlasOffset;
            fc.transientBlasOffset += resSize;

            D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC buildDesc{};
            buildDesc.Inputs = inputs;
            buildDesc.DestAccelerationStructureData = destVA;
            buildDesc.ScratchAccelerationStructureData = m_scratchBuffer->GetGPUVirtualAddress() + scratchOffset;
            scratchOffset += scrSize;

            cmd4->BuildRaytracingAccelerationStructure(&buildDesc, 0, nullptr);
            builtAnyBlas = true;
            blasGpuVA = destVA;
        }

        if (!blasGpuVA) continue;

        D3D12_RAYTRACING_INSTANCE_DESC& inst = fc.instanceDescCpu[instCount];
        std::memset(&inst, 0, sizeof(inst));
        // Transpose D3D9 row-major row-vector World matrix to DXR 3x4 column-vector layout
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) {
                inst.Transform[r][c] = item.world.m[c][r];
            }
        }
        inst.InstanceID = instCount;
        inst.InstanceMask = 0xFF;
        inst.InstanceContributionToHitGroupIndex = 0;
        inst.Flags = D3D12_RAYTRACING_INSTANCE_FLAG_NONE;
        inst.AccelerationStructure = blasGpuVA;

        RTInstanceMeta& meta = fc.instanceMetaCpu[instCount];
        meta.albedoAndMetal  = item.albedoAndMetal;
        meta.emissiveAndPad  = item.emissiveAndPad;
        meta.centerAndRadius = item.centerAndRadius;

        ++instCount;
    }

    if (instCount == 0) {
        if (!items.empty()) {
            const auto& f = items[0];
            Logger::LogOnce("DXRZeroInstances", LogLevel::Info,
                            "DXR BuildScene skipped all %zu items! First item: vbVA=%llX vbSize=%u stride=%u baseV=%d start=%u prim=%u hasIB=%d ibVA=%llX ibSize=%u idx32=%d",
                            items.size(), static_cast<unsigned long long>(f.vbGpuVA),
                            f.vbSizeBytes, f.vertexStride, f.baseVertex, f.startIndexOrVertex,
                            f.primCount, f.hasIB ? 1 : 0,
                            static_cast<unsigned long long>(f.ibGpuVA), f.ibSizeBytes, f.index32 ? 1 : 0);
        }
        writeDisabledCB();
        return;
    }

    if (builtAnyBlas) {
        EmitUavBarrier(cmd4.Get(), nullptr);
        scratchOffset = 0;
    }

    // Build Top-Level Acceleration Structure (TLAS)
    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS tlasIn{};
    tlasIn.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
    tlasIn.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
    tlasIn.NumDescs = instCount;
    tlasIn.InstanceDescs = fc.instanceDescUpload->GetGPUVirtualAddress();
    tlasIn.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE;

    D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO tlasPre{};
    m_device5->GetRaytracingAccelerationStructurePrebuildInfo(&tlasIn, &tlasPre);

    const uint64_t tlasBytes = AlignUp64(tlasPre.ResultDataMaxSizeInBytes, 256ull);
    const uint64_t tlasScratchBytes = AlignUp64(tlasPre.ScratchDataSizeInBytes, 256ull);
    if (!EnsureTlasSize(fc, tlasBytes, nextFenceValue) ||
        !EnsureScratch(cmd4.Get(), tlasScratchBytes, scratchOffset, nextFenceValue)) {
        writeDisabledCB();
        return;
    }

    D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC tlasDesc{};
    tlasDesc.Inputs = tlasIn;
    tlasDesc.DestAccelerationStructureData = fc.tlasBuffer->GetGPUVirtualAddress();
    tlasDesc.ScratchAccelerationStructureData = m_scratchBuffer->GetGPUVirtualAddress() + scratchOffset;

    cmd4->BuildRaytracingAccelerationStructure(&tlasDesc, 0, nullptr);
    EmitUavBarrier(cmd4.Get(), fc.tlasBuffer.Get());

    // Cluster dynamic emissive light candidates into up to kMaxRTDynLights
    struct Cluster {
        Float4 weightedPos{};
        Float4 colorSum{};
        float  weightSum = 0.0f;
        float  maxRadius = 30.0f;
        float  score = 0.0f;
    };
    std::vector<Cluster> clusters;
    if (overrides.rtDynamicLights && !m_dynLightCandidates.empty()) {
        for (const auto& cand : m_dynLightCandidates) {
            const float lum = std::max(0.01f, ComputeLuminance(cand.colorRGB));
            bool merged = false;
            for (auto& cl : clusters) {
                const float invW = 1.0f / std::max(0.001f, cl.weightSum);
                const float cx = cl.weightedPos.x * invW;
                const float cy = cl.weightedPos.y * invW;
                const float cz = cl.weightedPos.z * invW;
                const float dx = cand.posWorld.x - cx;
                const float dy = cand.posWorld.y - cy;
                const float dz = cand.posWorld.z - cz;
                if (dx * dx + dy * dy + dz * dz <= 12.0f * 12.0f) {
                    cl.weightedPos.x += cand.posWorld.x * lum;
                    cl.weightedPos.y += cand.posWorld.y * lum;
                    cl.weightedPos.z += cand.posWorld.z * lum;
                    cl.weightSum += lum;
                    cl.colorSum.x = std::min(3.0f, cl.colorSum.x + cand.colorRGB.x * 0.65f);
                    cl.colorSum.y = std::min(3.0f, cl.colorSum.y + cand.colorRGB.y * 0.65f);
                    cl.colorSum.z = std::min(3.0f, cl.colorSum.z + cand.colorRGB.z * 0.65f);
                    cl.maxRadius = std::max(cl.maxRadius, cand.radius);
                    merged = true;
                    break;
                }
            }
            if (!merged && clusters.size() < 128) {
                Cluster cl{};
                cl.weightedPos = {cand.posWorld.x * lum, cand.posWorld.y * lum, cand.posWorld.z * lum, 1.0f};
                cl.colorSum = {std::min(3.0f, cand.colorRGB.x), std::min(3.0f, cand.colorRGB.y), std::min(3.0f, cand.colorRGB.z), 1.0f};
                cl.weightSum = lum;
                cl.maxRadius = cand.radius;
                clusters.push_back(cl);
            }
        }

        for (auto& cl : clusters) {
            const float invW = 1.0f / std::max(0.001f, cl.weightSum);
            const float px = cl.weightedPos.x * invW;
            const float py = cl.weightedPos.y * invW;
            const float pz = cl.weightedPos.z * invW;
            const float dx = px - cameraPosWorld.x;
            const float dy = py - cameraPosWorld.y;
            const float dz = pz - cameraPosWorld.z;
            const float distToCam = std::sqrt(dx * dx + dy * dy + dz * dz);
            cl.score = ComputeLuminance(cl.colorSum) / (1.0f + distToCam * 0.015f);
        }
        std::sort(clusters.begin(), clusters.end(), [](const Cluster& a, const Cluster& b) {
            return a.score > b.score;
        });
    }

    HLSLRayTracingCB cb{};
    const uint32_t numDyn = overrides.rtDynamicLights
        ? static_cast<uint32_t>(std::min<size_t>(clusters.size(), kMaxRTDynLights))
        : 0u;

    cb.RTFlags = 1u;
    if (overrides.rtShadows)       cb.RTFlags |= 2u;
    if (overrides.rtAO)            cb.RTFlags |= 4u;
    if (overrides.rtReflections)   cb.RTFlags |= 8u;
    if (numDyn > 0u)               cb.RTFlags |= 16u;

    cb.RTShadowSamples    = static_cast<uint32_t>(std::clamp(overrides.rtShadowSamples, 1, 4));
    cb.RTAOSamples        = static_cast<uint32_t>(std::clamp(overrides.rtAOSamples, 1, 8));
    cb.RTDebugView        = static_cast<uint32_t>(std::clamp(overrides.rtDebugView, 0, 4));
    cb.RTShadowStrength   = overrides.rtShadowStrength;
    cb.RTShadowSoftness   = overrides.rtShadowSoftness;
    cb.RTAOStrength       = overrides.rtAOStrength;
    cb.RTAORadius         = overrides.rtAORadius;
    cb.RTReflStrength     = overrides.rtReflectionStrength;
    cb.RTDynLightStrength = overrides.rtDynLightStrength;
    cb.NumRTInstances     = instCount;
    cb.NumRTDynLights     = numDyn;
    cb.FrameIndex         = static_cast<uint32_t>(frameNumber);

    for (uint32_t i = 0; i < numDyn; ++i) {
        const auto& cl = clusters[i];
        const float invW = 1.0f / std::max(0.001f, cl.weightSum);
        cb.DynLights[i].posAndRange = {
            cl.weightedPos.x * invW,
            cl.weightedPos.y * invW,
            cl.weightedPos.z * invW,
            std::clamp(cl.maxRadius * 3.0f, 35.0f, 260.0f)
        };
        cb.DynLights[i].colorAndPower = {
            cl.colorSum.x,
            cl.colorSum.y,
            cl.colorSum.z,
            2.25f
        };
    }

    *fc.rtCbCpu = cb;

    m_activeTlasVA = fc.tlasBuffer->GetGPUVirtualAddress();
    m_activeMetaVA = fc.instanceMetaUpload->GetGPUVirtualAddress();
    m_activeCbVA   = fc.rtCbUpload->GetGPUVirtualAddress();

    m_lastTlasInstances = instCount;
    m_lastDynLights = numDyn;
    m_dynLightCandidates.clear();
}

} // namespace sw
