#pragma once
#include "imgui.h"
#ifndef IMGUI_DISABLE

#include <d3d12.h>

struct ImGui_ImplDX12_InitInfo
{
    ID3D12Device*           Device;
    ID3D12CommandQueue*     CommandQueue;
    int                     NumFramesInFlight;
    DXGI_FORMAT             RTVFormat;
    ID3D12DescriptorHeap*   SrvDescriptorHeap;
    UINT                    SrvDescriptorCount;
};

IMGUI_IMPL_API bool ImGui_ImplDX12_Init(ImGui_ImplDX12_InitInfo* info);
IMGUI_IMPL_API void ImGui_ImplDX12_Shutdown();
IMGUI_IMPL_API void ImGui_ImplDX12_NewFrame();
IMGUI_IMPL_API void ImGui_ImplDX12_RenderDrawData(ImDrawData* draw_data, ID3D12GraphicsCommandList* cmd_list);
IMGUI_IMPL_API void ImGui_ImplDX12_InvalidateDeviceObjects();
IMGUI_IMPL_API bool ImGui_ImplDX12_CreateDeviceObjects();
IMGUI_IMPL_API void ImGui_ImplDX12_SignalPendingUploads(ID3D12CommandQueue* queue);
IMGUI_IMPL_API void ImGui_ImplDX12_WaitForPendingUploads();

#endif // IMGUI_DISABLE
