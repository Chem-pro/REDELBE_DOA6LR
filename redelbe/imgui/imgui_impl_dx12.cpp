#include "imgui.h"
#ifndef IMGUI_DISABLE
#include "imgui_impl_dx12.h"

#include <d3d12.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <vector>

struct ImGui_ImplDX12_FrameBuffers
{
    ID3D12Resource* VertexBuffer;
    ID3D12Resource* IndexBuffer;
    int             VertexBufferSize;
    int             IndexBufferSize;
};

struct ImGui_ImplDX12_Texture
{
    ID3D12Resource*              pTexture;
    UINT                         SrvSlot;
    D3D12_CPU_DESCRIPTOR_HANDLE  CpuHandle;
    D3D12_GPU_DESCRIPTOR_HANDLE  GpuHandle;
    D3D12_RESOURCE_STATES        CurrentState;
};

struct ImGui_ImplDX12_PendingUpload
{
    ID3D12Resource* UploadBuffer;
    UINT64          FenceValue;
};

struct ImGui_ImplDX12_Data
{
    ImGui_ImplDX12_InitInfo                  Info;
    UINT                                     SrvIncSize;
    std::vector<bool>                        SrvUsed;
    ID3D12RootSignature*                     pRootSignature;
    ID3D12PipelineState*                     pPipelineState;
    std::vector<ImGui_ImplDX12_FrameBuffers> FrameResources;
    UINT                                     FrameIndex;

    // Dedicated fence for synchronous texture uploads
    ID3D12Fence*                             pUploadFence;
    HANDLE                                   hUploadEvent;
    UINT64                                   UploadFenceVal;
    std::vector<ImGui_ImplDX12_PendingUpload> PendingUploads;

    bool                                     HasPendingUploadSignal;

    ImGui_ImplDX12_Data()
        : SrvIncSize(0), pRootSignature(nullptr), pPipelineState(nullptr),
          FrameIndex(0), pUploadFence(nullptr), hUploadEvent(nullptr), UploadFenceVal(0),
          HasPendingUploadSignal(false)
    {
        memset(&Info, 0, sizeof(Info));
    }
};

struct VERTEX_CONSTANT_BUFFER_DX12
{
    float mvp[4][4];
};

static ImGui_ImplDX12_Data* ImGui_ImplDX12_GetBackendData()
{
    return ImGui::GetCurrentContext() ? (ImGui_ImplDX12_Data*)ImGui::GetIO().BackendRendererUserData : nullptr;
}

template <typename T>
static inline void SafeRelease(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

static UINT AllocSrvSlot(ImGui_ImplDX12_Data* bd, D3D12_CPU_DESCRIPTOR_HANDLE& outCpu, D3D12_GPU_DESCRIPTOR_HANDLE& outGpu)
{
    for (UINT i = 0; i < bd->SrvUsed.size(); i++)
    {
        if (!bd->SrvUsed[i])
        {
            bd->SrvUsed[i] = true;
            outCpu = bd->Info.SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
            outCpu.ptr += (SIZE_T)i * bd->SrvIncSize;
            outGpu = bd->Info.SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();
            outGpu.ptr += (UINT64)i * bd->SrvIncSize;
            return i;
        }
    }
    return UINT_MAX;
}

static void FreeSrvSlot(ImGui_ImplDX12_Data* bd, UINT slot)
{
    if (slot < bd->SrvUsed.size())
        bd->SrvUsed[slot] = false;
}

static void ReapPendingUploads(ImGui_ImplDX12_Data* bd)
{
    if (!bd->pUploadFence) return;
    UINT64 completed = bd->pUploadFence->GetCompletedValue();
    for (size_t i = 0; i < bd->PendingUploads.size();)
    {
        if (bd->PendingUploads[i].FenceValue <= completed)
        {
            SafeRelease(bd->PendingUploads[i].UploadBuffer);
            bd->PendingUploads.erase(bd->PendingUploads.begin() + i);
        }
        else
        {
            i++;
        }
    }
}

void ImGui_ImplDX12_SignalPendingUploads(ID3D12CommandQueue* queue)
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd || !queue || !bd->pUploadFence || !bd->HasPendingUploadSignal) return;
    UINT64 sig = ++bd->UploadFenceVal;
    for (auto& pu : bd->PendingUploads)
    {
        if (pu.FenceValue == 0)
            pu.FenceValue = sig;
    }
    queue->Signal(bd->pUploadFence, sig);
    bd->HasPendingUploadSignal = false;
}

void ImGui_ImplDX12_WaitForPendingUploads()
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd || !bd->pUploadFence) return;
    if (bd->pUploadFence->GetCompletedValue() < bd->UploadFenceVal)
    {
        bd->pUploadFence->SetEventOnCompletion(bd->UploadFenceVal, bd->hUploadEvent);
        WaitForSingleObject(bd->hUploadEvent, INFINITE);
    }
    ReapPendingUploads(bd);
}

static void DestroyTexture(ImGui_ImplDX12_Data* bd, ImTextureData* tex)
{
    if (ImGui_ImplDX12_Texture* bt = (ImGui_ImplDX12_Texture*)tex->BackendUserData)
    {
        ImGui_ImplDX12_WaitForPendingUploads();
        SafeRelease(bt->pTexture);
        FreeSrvSlot(bd, bt->SrvSlot);
        IM_DELETE(bt);
        tex->SetTexID(ImTextureID_Invalid);
        tex->BackendUserData = nullptr;
    }
    tex->SetStatus(ImTextureStatus_Destroyed);
}

static void UpdateTexture(ImGui_ImplDX12_Data* bd, ImTextureData* tex, ID3D12GraphicsCommandList* cmd)
{
    if (tex->Status == ImTextureStatus_WantCreate)
    {
        D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
        D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
        UINT slot = AllocSrvSlot(bd, cpu, gpu);
        if (slot == UINT_MAX) return;

        ImGui_ImplDX12_Texture* bt = IM_NEW(ImGui_ImplDX12_Texture)();
        bt->SrvSlot = slot;
        bt->CpuHandle = cpu;
        bt->GpuHandle = gpu;
        bt->CurrentState = D3D12_RESOURCE_STATE_COPY_DEST;
        bt->pTexture = nullptr;

        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = (UINT64)tex->Width;
        desc.Height = (UINT)tex->Height;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

        if (FAILED(bd->Info.Device->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&bt->pTexture))))
        {
            FreeSrvSlot(bd, slot);
            IM_DELETE(bt);
            return;
        }

        D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
        srvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srvDesc.Texture2D.MipLevels = 1;
        bd->Info.Device->CreateShaderResourceView(bt->pTexture, &srvDesc, cpu);

        tex->BackendUserData = bt;
        tex->SetTexID((ImTextureID)gpu.ptr);
    }

    if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates)
    {
        ImGui_ImplDX12_Texture* bt = (ImGui_ImplDX12_Texture*)tex->BackendUserData;
        if (!bt || !bt->pTexture) return;

        int uploadX = 0, uploadY = 0, uploadW = tex->Width, uploadH = tex->Height;
        if (tex->Status == ImTextureStatus_WantUpdates)
        {
            uploadX = tex->UpdateRect.x;
            uploadY = tex->UpdateRect.y;
            uploadW = tex->UpdateRect.w;
            uploadH = tex->UpdateRect.h;
        }
        if (uploadW <= 0 || uploadH <= 0)
        {
            tex->SetStatus(ImTextureStatus_OK);
            return;
        }

        UINT bpp = (UINT)tex->BytesPerPixel;
        UINT srcPitch = (UINT)uploadW * bpp;
        UINT dstPitch = (srcPitch + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        UINT64 uploadSize = (UINT64)dstPitch * (UINT64)uploadH;

        D3D12_HEAP_PROPERTIES upHp{};
        upHp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC upDesc{};
        upDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        upDesc.Width = uploadSize;
        upDesc.Height = 1;
        upDesc.DepthOrArraySize = 1;
        upDesc.MipLevels = 1;
        upDesc.Format = DXGI_FORMAT_UNKNOWN;
        upDesc.SampleDesc.Count = 1;
        upDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        ID3D12Resource* upBuf = nullptr;
        if (FAILED(bd->Info.Device->CreateCommittedResource(
                &upHp, D3D12_HEAP_FLAG_NONE, &upDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&upBuf))))
            return;

        uint8_t* mapped = nullptr;
        D3D12_RANGE readRange{ 0, 0 };
        if (SUCCEEDED(upBuf->Map(0, &readRange, (void**)&mapped)))
        {
            for (int row = 0; row < uploadH; row++)
            {
                memcpy(mapped + (SIZE_T)row * dstPitch, tex->GetPixelsAt(uploadX, uploadY + row), srcPitch);
            }
            upBuf->Unmap(0, nullptr);
        }

        if (bt->CurrentState != D3D12_RESOURCE_STATE_COPY_DEST)
        {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = bt->pTexture;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = bt->CurrentState;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd->ResourceBarrier(1, &b);
            bt->CurrentState = D3D12_RESOURCE_STATE_COPY_DEST;
        }

        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource = upBuf;
        srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srcLoc.PlacedFootprint.Footprint.Width = (UINT)uploadW;
        srcLoc.PlacedFootprint.Footprint.Height = (UINT)uploadH;
        srcLoc.PlacedFootprint.Footprint.Depth = 1;
        srcLoc.PlacedFootprint.Footprint.RowPitch = dstPitch;

        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource = bt->pTexture;
        dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = 0;

        D3D12_BOX srcBox{ 0, 0, 0, (UINT)uploadW, (UINT)uploadH, 1 };
        cmd->CopyTextureRegion(&dstLoc, (UINT)uploadX, (UINT)uploadY, 0, &srcLoc, &srcBox);

        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bt->pTexture;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(1, &b);
        bt->CurrentState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        // Track upload buffer; caller calls ImGui_ImplDX12_SignalPendingUploads() after executing cmd list
        bd->PendingUploads.push_back({ upBuf, 0 });
        bd->HasPendingUploadSignal = true;
        tex->SetStatus(ImTextureStatus_OK);
    }
    else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0)
    {
        DestroyTexture(bd, tex);
    }
}

static void SetupRenderState(const ImDrawData* draw_data, ID3D12GraphicsCommandList* cmd, ImGui_ImplDX12_FrameBuffers* fr)
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();

    VERTEX_CONSTANT_BUFFER_DX12 cb{};
    float L = draw_data->DisplayPos.x;
    float R = draw_data->DisplayPos.x + draw_data->DisplaySize.x;
    float T = draw_data->DisplayPos.y;
    float B = draw_data->DisplayPos.y + draw_data->DisplaySize.y;
    float mvp[4][4] =
    {
        { 2.0f / (R - L),   0.0f,             0.0f, 0.0f },
        { 0.0f,             2.0f / (T - B),   0.0f, 0.0f },
        { 0.0f,             0.0f,             0.5f, 0.0f },
        { (R + L) / (L - R),(T + B) / (B - T),0.5f, 1.0f },
    };
    memcpy(&cb.mvp, mvp, sizeof(mvp));

    D3D12_VIEWPORT vp{};
    vp.Width = draw_data->DisplaySize.x * draw_data->FramebufferScale.x;
    vp.Height = draw_data->DisplaySize.y * draw_data->FramebufferScale.y;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    cmd->RSSetViewports(1, &vp);

    D3D12_VERTEX_BUFFER_VIEW vbv{};
    vbv.BufferLocation = fr->VertexBuffer->GetGPUVirtualAddress();
    vbv.StrideInBytes = sizeof(ImDrawVert);
    vbv.SizeInBytes = (UINT)(fr->VertexBufferSize * sizeof(ImDrawVert));
    cmd->IASetVertexBuffers(0, 1, &vbv);

    D3D12_INDEX_BUFFER_VIEW ibv{};
    ibv.BufferLocation = fr->IndexBuffer->GetGPUVirtualAddress();
    ibv.SizeInBytes = (UINT)(fr->IndexBufferSize * sizeof(ImDrawIdx));
    ibv.Format = sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
    cmd->IASetIndexBuffer(&ibv);

    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->SetPipelineState(bd->pPipelineState);
    cmd->SetGraphicsRootSignature(bd->pRootSignature);
    cmd->SetGraphicsRoot32BitConstants(0, 16, &cb, 0);

    const float blendFactor[4] = { 0, 0, 0, 0 };
    cmd->OMSetBlendFactor(blendFactor);
}

void ImGui_ImplDX12_RenderDrawData(ImDrawData* draw_data, ID3D12GraphicsCommandList* cmd)
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd || !cmd || !draw_data) return;
    if (draw_data->DisplaySize.x <= 0.0f || draw_data->DisplaySize.y <= 0.0f) return;

    ReapPendingUploads(bd);

    // Ensure SRV heap is bound before texture/draw calls
    ID3D12DescriptorHeap* heaps[] = { bd->Info.SrvDescriptorHeap };
    cmd->SetDescriptorHeaps(1, heaps);

    bool hadUpload = false;
    if (draw_data->Textures != nullptr)
    {
        size_t before = bd->PendingUploads.size();
        for (ImTextureData* tex : *draw_data->Textures)
        {
            if (tex->Status != ImTextureStatus_OK)
                UpdateTexture(bd, tex, cmd);
        }
        hadUpload = (bd->PendingUploads.size() > before);
    }

    bd->FrameIndex = (bd->FrameIndex + 1) % (UINT)bd->FrameResources.size();
    ImGui_ImplDX12_FrameBuffers* fr = &bd->FrameResources[bd->FrameIndex];

    if (!fr->VertexBuffer || fr->VertexBufferSize < draw_data->TotalVtxCount)
    {
        SafeRelease(fr->VertexBuffer);
        fr->VertexBufferSize = draw_data->TotalVtxCount + 5000;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (UINT64)fr->VertexBufferSize * sizeof(ImDrawVert);
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(bd->Info.Device->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&fr->VertexBuffer))))
            return;
    }
    if (!fr->IndexBuffer || fr->IndexBufferSize < draw_data->TotalIdxCount)
    {
        SafeRelease(fr->IndexBuffer);
        fr->IndexBufferSize = draw_data->TotalIdxCount + 10000;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = (UINT64)fr->IndexBufferSize * sizeof(ImDrawIdx);
        rd.Height = 1; rd.DepthOrArraySize = 1; rd.MipLevels = 1;
        rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(bd->Info.Device->CreateCommittedResource(
                &hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&fr->IndexBuffer))))
            return;
    }

    D3D12_RANGE rr{ 0, 0 };
    ImDrawVert* vtxDst = nullptr;
    ImDrawIdx* idxDst = nullptr;
    if (FAILED(fr->VertexBuffer->Map(0, &rr, (void**)&vtxDst))) return;
    if (FAILED(fr->IndexBuffer->Map(0, &rr, (void**)&idxDst))) { fr->VertexBuffer->Unmap(0, nullptr); return; }

    for (const ImDrawList* draw_list : draw_data->CmdLists)
    {
        memcpy(vtxDst, draw_list->VtxBuffer.Data, (size_t)draw_list->VtxBuffer.Size * sizeof(ImDrawVert));
        memcpy(idxDst, draw_list->IdxBuffer.Data, (size_t)draw_list->IdxBuffer.Size * sizeof(ImDrawIdx));
        vtxDst += draw_list->VtxBuffer.Size;
        idxDst += draw_list->IdxBuffer.Size;
    }
    fr->VertexBuffer->Unmap(0, nullptr);
    fr->IndexBuffer->Unmap(0, nullptr);

    SetupRenderState(draw_data, cmd, fr);

    int globalVtxOffset = 0;
    int globalIdxOffset = 0;
    ImVec2 clipOff = draw_data->DisplayPos;
    ImVec2 clipScale = draw_data->FramebufferScale;

    for (const ImDrawList* draw_list : draw_data->CmdLists)
    {
        for (int cmd_i = 0; cmd_i < draw_list->CmdBuffer.Size; cmd_i++)
        {
            const ImDrawCmd* pcmd = &draw_list->CmdBuffer[cmd_i];
            if (pcmd->UserCallback != nullptr)
            {
                if (pcmd->UserCallback == ImDrawCallback_ResetRenderState)
                    SetupRenderState(draw_data, cmd, fr);
                else
                    pcmd->UserCallback(draw_list, pcmd);
            }
            else
            {
                D3D12_RECT r;
                r.left   = (LONG)((pcmd->ClipRect.x - clipOff.x) * clipScale.x);
                r.top    = (LONG)((pcmd->ClipRect.y - clipOff.y) * clipScale.y);
                r.right  = (LONG)((pcmd->ClipRect.z - clipOff.x) * clipScale.x);
                r.bottom = (LONG)((pcmd->ClipRect.w - clipOff.y) * clipScale.y);
                if (r.right > r.left && r.bottom > r.top)
                {
                    cmd->RSSetScissorRects(1, &r);
                    D3D12_GPU_DESCRIPTOR_HANDLE texHandle{};
                    texHandle.ptr = (UINT64)pcmd->GetTexID();
                    cmd->SetGraphicsRootDescriptorTable(1, texHandle);
                    cmd->DrawIndexedInstanced(pcmd->ElemCount, 1,
                        pcmd->IdxOffset + globalIdxOffset,
                        (INT)(pcmd->VtxOffset + globalVtxOffset), 0);
                }
            }
        }
        globalIdxOffset += draw_list->IdxBuffer.Size;
        globalVtxOffset += draw_list->VtxBuffer.Size;
    }

    if (hadUpload)
    {
        bd->HasPendingUploadSignal = true;
    }
}

bool ImGui_ImplDX12_CreateDeviceObjects()
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd || !bd->Info.Device) return false;
    if (bd->pPipelineState) ImGui_ImplDX12_InvalidateDeviceObjects();

    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = 16;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = 2;
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = 1;
    rsDesc.pStaticSamplers = &sampler;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
                   D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
                   D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
                   D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

    ID3DBlob* rsBlob = nullptr;
    ID3DBlob* errBlob = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)))
    {
        SafeRelease(errBlob);
        return false;
    }
    HRESULT hr = bd->Info.Device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&bd->pRootSignature));
    SafeRelease(rsBlob);
    if (FAILED(hr)) return false;

    static const char* vsSrc =
        "cbuffer vertexBuffer : register(b0) { float4x4 ProjectionMatrix; };\n"
        "struct VS_INPUT { float2 pos : POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };\n"
        "struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };\n"
        "PS_INPUT main(VS_INPUT input) {\n"
        "  PS_INPUT output;\n"
        "  output.pos = mul(ProjectionMatrix, float4(input.pos.xy, 0.f, 1.f));\n"
        "  output.col = input.col;\n"
        "  output.uv  = input.uv;\n"
        "  return output;\n"
        "}\n";
    static const char* psSrc =
        "struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };\n"
        "SamplerState sampler0 : register(s0);\n"
        "Texture2D texture0 : register(t0);\n"
        "float4 main(PS_INPUT input) : SV_Target {\n"
        "  return input.col * texture0.Sample(sampler0, input.uv);\n"
        "}\n";

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* psBlob = nullptr;
    if (FAILED(D3DCompile(vsSrc, strlen(vsSrc), nullptr, nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsBlob, nullptr)))
        return false;
    if (FAILED(D3DCompile(psSrc, strlen(psSrc), nullptr, nullptr, nullptr, "main", "ps_5_0", 0, 0, &psBlob, nullptr)))
    {
        SafeRelease(vsBlob);
        return false;
    }

    D3D12_INPUT_ELEMENT_DESC inputLayout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,   0, (UINT)offsetof(ImDrawVert, pos), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,   0, (UINT)offsetof(ImDrawVert, uv),  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, (UINT)offsetof(ImDrawVert, col), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.NodeMask = 1;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.pRootSignature = bd->pRootSignature;
    pso.SampleMask = UINT_MAX;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = bd->Info.RTVFormat;
    pso.SampleDesc.Count = 1;
    pso.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    pso.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    pso.InputLayout = { inputLayout, 3 };

    pso.BlendState.AlphaToCoverageEnable = FALSE;
    pso.BlendState.RenderTarget[0].BlendEnable = TRUE;
    pso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
    pso.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    pso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    pso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    pso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    pso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;

    pso.DepthStencilState.DepthEnable = FALSE;
    pso.DepthStencilState.StencilEnable = FALSE;

    hr = bd->Info.Device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&bd->pPipelineState));
    SafeRelease(vsBlob);
    SafeRelease(psBlob);
    if (FAILED(hr)) return false;

    bd->Info.Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&bd->pUploadFence));
    bd->hUploadEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bd->UploadFenceVal = 0;

    return true;
}

void ImGui_ImplDX12_InvalidateDeviceObjects()
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd || !bd->Info.Device) return;

    ImGui_ImplDX12_WaitForPendingUploads();
    for (auto& pu : bd->PendingUploads) SafeRelease(pu.UploadBuffer);
    bd->PendingUploads.clear();

    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
        DestroyTexture(bd, tex);

    for (auto& fr : bd->FrameResources)
    {
        SafeRelease(fr.VertexBuffer);
        SafeRelease(fr.IndexBuffer);
        fr.VertexBufferSize = 0;
        fr.IndexBufferSize = 0;
    }
    SafeRelease(bd->pRootSignature);
    SafeRelease(bd->pPipelineState);
    SafeRelease(bd->pUploadFence);
    if (bd->hUploadEvent) { CloseHandle(bd->hUploadEvent); bd->hUploadEvent = nullptr; }
}

bool ImGui_ImplDX12_Init(ImGui_ImplDX12_InitInfo* info)
{
    ImGuiIO& io = ImGui::GetIO();
    if (!info || !info->Device || !info->SrvDescriptorHeap || info->NumFramesInFlight <= 0)
        return false;

    ImGui_ImplDX12_Data* bd = IM_NEW(ImGui_ImplDX12_Data)();
    bd->Info = *info;
    bd->SrvIncSize = info->Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    bd->SrvUsed.assign(info->SrvDescriptorCount ? info->SrvDescriptorCount : 64u, false);
    bd->FrameResources.resize((size_t)info->NumFramesInFlight);
    for (auto& fr : bd->FrameResources) memset(&fr, 0, sizeof(fr));

    io.BackendRendererUserData = (void*)bd;
    io.BackendRendererName = "imgui_impl_dx12_lr";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;

    return true;
}

void ImGui_ImplDX12_Shutdown()
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd) return;
    ImGuiIO& io = ImGui::GetIO();
    ImGui_ImplDX12_InvalidateDeviceObjects();
    io.BackendRendererName = nullptr;
    io.BackendRendererUserData = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
    IM_DELETE(bd);
}

void ImGui_ImplDX12_NewFrame()
{
    ImGui_ImplDX12_Data* bd = ImGui_ImplDX12_GetBackendData();
    if (!bd) return;
    if (!bd->pPipelineState)
        ImGui_ImplDX12_CreateDeviceObjects();
}

#endif // IMGUI_DISABLE
