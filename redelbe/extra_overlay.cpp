#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"

#include "PatchUtils.h"
#include "extra_overlay.h"
#include "camera_tool.h"
#include "physics_uncensor.h"
#include "layer2.h"
#include "mattex_bridge.h"
#include "ui.h"
#include "debug.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace
{

static const GUID kIID_ID3D12Device       = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };
static const GUID kIID_ID3D12CommandQueue = { 0x0ec870a6, 0x5d7e, 0x4c22, { 0x8c, 0xfc, 0x5b, 0xaa, 0xe0, 0x76, 0x16, 0xed } };
static const GUID kIID_ID3D12Resource     = { 0x696442be, 0xa72e, 0x4059, { 0xbc, 0x79, 0x5b, 0x5c, 0x98, 0x04, 0x0f, 0xad } };
static const GUID kIID_IDXGIFactory       = { 0x7b7166ec, 0x21c7, 0x44ae, { 0xb2, 0x1a, 0xc9, 0xae, 0x32, 0x1a, 0xe3, 0x69 } };
static const GUID kIID_IDXGIFactory2      = { 0x50c83a1c, 0xe072, 0x4c48, { 0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0 } };
static const GUID kIID_IDXGISwapChain3    = { 0x94d99bdb, 0xf1f8, 0x4ab0, { 0xb2, 0x36, 0x7d, 0xa0, 0x17, 0x0e, 0xda, 0xb1 } };

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory)(REFIID, void **);
typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID, void **);
typedef HRESULT (WINAPI *PFN_CreateDXGIFactory2)(UINT, REFIID, void **);

typedef HRESULT (STDMETHODCALLTYPE *PFN_CreateSwapChain)(
	IDXGIFactory *, IUnknown *, DXGI_SWAP_CHAIN_DESC *, IDXGISwapChain **);

typedef HRESULT (STDMETHODCALLTYPE *PFN_CreateSwapChainForHwnd)(
	IDXGIFactory2 *, IUnknown *, HWND, const DXGI_SWAP_CHAIN_DESC1 *,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *, IDXGIOutput *, IDXGISwapChain1 **);

typedef HRESULT (STDMETHODCALLTYPE *PFN_Present)(IDXGISwapChain *, UINT, UINT);
typedef HRESULT (STDMETHODCALLTYPE *PFN_ResizeBuffers)(IDXGISwapChain *, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static PFN_CreateDXGIFactory g_orig_create_dxgi_factory = nullptr;
static PFN_CreateDXGIFactory1 g_orig_create_dxgi_factory1 = nullptr;
static PFN_CreateDXGIFactory2 g_orig_create_dxgi_factory2 = nullptr;
static PFN_CreateSwapChain g_orig_create_swapchain = nullptr;
static PFN_CreateSwapChainForHwnd g_orig_create_swapchain_hwnd = nullptr;
static PFN_Present g_orig_present = nullptr;
static PFN_ResizeBuffers g_orig_resize_buffers = nullptr;

static std::mutex g_hook_mutex;
static std::recursive_mutex g_imgui_mutex;

static bool g_menu_enabled = true;
static bool g_hooked_factory = false;
static bool g_hooked_factory2 = false;
static bool g_hooked_swapchain = false;

static std::atomic<bool> g_overlay_open(false);
static std::atomic<bool> g_imgui_inited(false);
static std::atomic<bool> g_wants_keyboard(false);
static std::atomic<bool> g_wants_mouse(false);

static constexpr UINT kMaxBackBuffers = 8;
static IDXGISwapChain *g_swapchain = nullptr;
static IDXGISwapChain3 *g_swapchain3 = nullptr;
static ID3D12Device *g_device = nullptr;
static ID3D12CommandQueue *g_cmd_queue = nullptr;
static ID3D12DescriptorHeap *g_rtv_heap = nullptr;
static ID3D12DescriptorHeap *g_srv_heap = nullptr;
static ID3D12GraphicsCommandList *g_cmd_list = nullptr;
static ID3D12CommandAllocator *g_cmd_alloc[kMaxBackBuffers] = {};
static ID3D12Resource *g_backbuffers[kMaxBackBuffers] = {};
static D3D12_CPU_DESCRIPTOR_HANDLE g_rtv_handles[kMaxBackBuffers] = {};
static UINT64 g_frame_fence[kMaxBackBuffers] = {};
static UINT g_buffer_count = 0;
static ID3D12Fence *g_fence = nullptr;
static HANDLE g_fence_event = nullptr;
static UINT64 g_fence_val = 0;
static HWND g_hwnd = nullptr;
static WNDPROC g_orig_wndproc = nullptr;
static bool g_imgui_failed = false;

static char g_ini_path[MAX_PATH] = {};

// Persistent UI state
static int g_ui_player = 0;
static int g_extra_cat_tab = 0; // 0 = All
static int g_catalog_type_filter = -1; // -1 = All, else MOD_TYPE_*
static bool g_catalog_active_only = false;
static int g_catalog_char_idx = 0; // 0 = All Characters
static char g_char_search[128] = {};
static char g_extra_search[128] = {};
static char g_catalog_search[128] = {};
static char g_stage_search[128] = {};

static float g_ui_scale = 1.0f;
static float g_bg_alpha = 0.92f;
static bool g_show_footer = true;
static uint32_t g_last_vp_w = 0;
static uint32_t g_last_vp_h = 0;

// Cached snapshots refreshed calmly while overlay is open (or immediately after an edit action)
static ULONGLONG g_last_refresh_ms = 0;
static ULONGLONG g_last_catalog_refresh_ms = 0;
static int g_active_tab = 0;
static std::atomic<bool> g_force_refresh(true);
static OverlayPlayerSnapshot g_player_snap;
static std::vector<OverlayStageEntry> g_stage_snap;
static std::string g_active_stage_name;
static std::string g_active_stage_mod;
static std::vector<OverlayCatalogMod> g_catalog_snap;
static bool g_ce_focus_tab = false;
static bool g_ce_inited = false;
static bool g_ce_open = false;
static bool g_ce_dirty = false;
static bool g_ce_show_unused_zones = false;
static bool g_ce_apply_all_mats = false;
static bool g_ce_auto_apply = false;
static int g_ce_preset_idx = 0;
static int g_ce_loaded_preset_idx = -1;
static std::string g_ce_mod_rel;
static std::string g_ce_mod_orig_name;
static char g_ce_name_buf[128] = {};
static std::string g_ce_status;
static std::string g_ce_last_err;

static std::string CeToLower(const std::string &s)
{
	std::string out;
	out.reserve(s.size());
	for (size_t i = 0; i < s.size(); i++)
		out.push_back((char)std::tolower((unsigned char)s[i]));
	return out;
}

static std::string CeFindOrigModName(const std::string &mod_rel_lc)
{
	for (size_t i = 0; i < g_catalog_snap.size(); i++)
	{
		if (CeToLower(g_catalog_snap[i].mod_name) == mod_rel_lc)
			return g_catalog_snap[i].mod_name;
	}
	return mod_rel_lc;
}

static void CeSyncPresetNameBuf()
{
	g_ce_name_buf[0] = '\0';
	if (!g_ce_open) return;
	int iniIdx = 0, bOv = -1, rOv = -1, hasSw = 0, isCached = 0;
	uint32_t sw = 0;
	if (RedelbeMatTex_CE_GetPreset(g_ce_preset_idx, &iniIdx, g_ce_name_buf, sizeof(g_ce_name_buf), &bOv, &rOv, &hasSw, &sw, &isCached))
		g_ce_loaded_preset_idx = g_ce_preset_idx;
}

static void CeOpenMod(const std::string &mod_rel_or_name, int initial_preset, bool force_reload_ini = false)
{
	char err[256] = {};
	if (RedelbeMatTex_CE_OpenMod(mod_rel_or_name.c_str(), force_reload_ini ? 1 : 0, err, sizeof(err)))
	{
		g_ce_open = true;
		if (force_reload_ini) g_ce_dirty = false;
		g_ce_last_err.clear();
		g_ce_mod_rel = CeToLower(mod_rel_or_name);
		g_ce_mod_orig_name = CeFindOrigModName(g_ce_mod_rel);
		int al = 1, bl = 0, rm = 0, pCnt = 0, cpCnt = 0, mCnt = 0;
		RedelbeMatTex_CE_GetMeta(&al, &bl, &rm, &pCnt, &cpCnt, &mCnt, nullptr, 0);
		if (pCnt > 0)
		{
			if (initial_preset < 0) initial_preset = 0;
			if (initial_preset >= pCnt) initial_preset = pCnt - 1;
			g_ce_preset_idx = initial_preset;
		}
		else
		{
			g_ce_preset_idx = 0;
		}
		g_ce_loaded_preset_idx = -1;
		CeSyncPresetNameBuf();
		g_ce_status = (force_reload_ini ? "Reloaded from mod.ini: " : "Opened ") + g_ce_mod_orig_name;
	}
	else
	{
		g_ce_open = false;
		g_ce_last_err = err[0] ? err : "Failed to open mod.";
		g_ce_status = g_ce_last_err;
	}
}

static void CeDoApplyLive()
{
	if (!g_ce_open) return;
	char msg[256] = {};
	int ok = RedelbeMatTex_CE_ApplyLive(g_ce_preset_idx, g_ui_player, msg, sizeof(msg));
	g_ce_status = msg;
	if (ok)
	{
		std::string orig = CeFindOrigModName(g_ce_mod_rel);
		if (!orig.empty())
			g_ce_mod_orig_name = orig;
		layer2_overlay_set_mod_color(g_ui_player, g_ce_mod_orig_name, g_ce_preset_idx);
		g_force_refresh = true;
	}
}

static void DrawModColorCombo(const char *id_suffix, const std::string &mod_name, int active_color, const std::vector<OverlayColorSwatch> &colors)
{
	if (mod_name.empty() || colors.empty())
	{
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("-");
		return;
	}
	int n = (int)colors.size();
	int cur = active_color;
	if (cur < 0) cur = 0;
	if (cur >= n) cur = n - 1;

	ImGui::PushID(id_suffix);
	ImGui::PushID(mod_name.c_str());

	const float edit_w = 38.0f;
	if (n > 1)
	{
		const float sw_sz = ImGui::GetFrameHeight();
		uint32_t cur_rgb = colors[cur].rgb;
		ImVec4 cur_col(((cur_rgb >> 16) & 0xFFu) / 255.0f, ((cur_rgb >> 8) & 0xFFu) / 255.0f, (cur_rgb & 0xFFu) / 255.0f, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.85f, 0.85f, 0.90f, 0.85f));
		ImGui::ColorButton("##swp", cur_col, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoPicker, ImVec2(sw_sz, sw_sz));
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		ImGui::SameLine(0.0f, 4.0f);

		char preview[160];
		snprintf(preview, sizeof(preview), "%d/%d: %s", cur + 1, n, colors[cur].name.c_str());
		ImGui::SetNextItemWidth(-(edit_w + 4.0f));
		if (ImGui::BeginCombo("##col", preview, ImGuiComboFlags_HeightLarge))
		{
			for (int i = 0; i < n; i++)
			{
				uint32_t rgb = colors[i].rgb;
				ImVec4 col(((rgb >> 16) & 0xFFu) / 255.0f, ((rgb >> 8) & 0xFFu) / 255.0f, (rgb & 0xFFu) / 255.0f, 1.0f);
				ImGui::PushID(i);
				ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
				ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.30f, 0.30f, 0.35f, 0.9f));
				ImGui::ColorButton("##swi", col, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoPicker, ImVec2(14.0f, 14.0f));
				ImGui::PopStyleColor();
				ImGui::PopStyleVar();
				ImGui::SameLine(0.0f, 6.0f);
				char item_lbl[160];
				snprintf(item_lbl, sizeof(item_lbl), "%d/%d: %s", i + 1, n, colors[i].name.c_str());
				bool is_sel = (i == cur);
				if (ImGui::Selectable(item_lbl, is_sel))
				{
					if (i != cur)
					{
						layer2_overlay_set_mod_color(g_ui_player, mod_name, i);
						g_force_refresh = true;
					}
				}
				if (is_sel)
					ImGui::SetItemDefaultFocus();
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		ImGui::SameLine(0.0f, 4.0f);
	}
	else
	{
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("1 Color");
		ImGui::SameLine(0.0f, 6.0f);
	}

	if (ImGui::Button("Edit", ImVec2(edit_w, 0.0f)))
	{
		CeOpenMod(mod_name, cur);
		g_ce_focus_tab = true;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Open in Color Editor tab");
	ImGui::PopID();
	ImGui::PopID();
}
static std::vector<std::string> g_catalog_chars;

template <typename T>
static inline void SafeRelease(T *&ptr)
{
	if (ptr)
	{
		ptr->Release();
		ptr = nullptr;
	}
}

static bool ContainsCaseInsensitive(const std::string &haystack, const char *needle)
{
	if (!needle || needle[0] == '\0')
		return true;
	size_t nlen = std::strlen(needle);
	if (haystack.size() < nlen)
		return false;
	auto it = std::search(
		haystack.begin(), haystack.end(),
		needle, needle + nlen,
		[](char a, char b) {
			return std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
		});
	return it != haystack.end();
}

static void BuildIniPath()
{
	if (g_ini_path[0] != '\0')
		return;
	HMODULE hm = nullptr;
	GetModuleHandleExA(
		GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		(LPCSTR)&BuildIniPath, &hm);
	char modPath[MAX_PATH] = {};
	if (hm && GetModuleFileNameA(hm, modPath, MAX_PATH) > 0)
	{
		char *slash = std::strrchr(modPath, '\\');
		if (!slash)
			slash = std::strrchr(modPath, '/');
		if (slash)
		{
			*(slash + 1) = '\0';
			std::snprintf(g_ini_path, sizeof(g_ini_path), "%sREDELBE\\imgui_menu.ini", modPath);
			return;
		}
	}
	std::snprintf(g_ini_path, sizeof(g_ini_path), "REDELBE\\imgui_menu.ini");
}

static void ApplyReframeworkStyle()
{
	ImGuiStyle &style = ImGui::GetStyle();
	style = ImGuiStyle();

	style.WindowPadding = ImVec2(12.0f, 10.0f);
	style.FramePadding = ImVec2(8.0f, 5.0f);
	style.CellPadding = ImVec2(6.0f, 4.0f);
	style.ItemSpacing = ImVec2(8.0f, 6.0f);
	style.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
	style.IndentSpacing = 18.0f;
	style.ScrollbarSize = 13.0f;
	style.GrabMinSize = 10.0f;

	style.WindowBorderSize = 1.0f;
	style.ChildBorderSize = 1.0f;
	style.PopupBorderSize = 1.0f;
	style.FrameBorderSize = 1.0f;
	style.TabBorderSize = 0.0f;

	style.WindowRounding = 5.0f;
	style.ChildRounding = 4.0f;
	style.FrameRounding = 3.0f;
	style.PopupRounding = 4.0f;
	style.ScrollbarRounding = 4.0f;
	style.GrabRounding = 3.0f;
	style.TabRounding = 3.0f;

	ImVec4 *c = style.Colors;
	c[ImGuiCol_Text]                 = ImVec4(0.93f, 0.94f, 0.97f, 1.00f);
	c[ImGuiCol_TextDisabled]         = ImVec4(0.55f, 0.59f, 0.67f, 1.00f);
	c[ImGuiCol_WindowBg]             = ImVec4(0.07f, 0.08f, 0.11f, g_bg_alpha);
	c[ImGuiCol_ChildBg]              = ImVec4(0.09f, 0.10f, 0.14f, 0.85f);
	c[ImGuiCol_PopupBg]              = ImVec4(0.09f, 0.10f, 0.14f, 0.96f);
	c[ImGuiCol_Border]               = ImVec4(0.24f, 0.28f, 0.36f, 0.72f);
	c[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
	c[ImGuiCol_FrameBg]              = ImVec4(0.13f, 0.15f, 0.20f, 1.00f);
	c[ImGuiCol_FrameBgHovered]       = ImVec4(0.18f, 0.21f, 0.28f, 1.00f);
	c[ImGuiCol_FrameBgActive]        = ImVec4(0.24f, 0.28f, 0.37f, 1.00f);
	c[ImGuiCol_TitleBg]              = ImVec4(0.10f, 0.11f, 0.15f, 1.00f);
	c[ImGuiCol_TitleBgActive]        = ImVec4(0.22f, 0.10f, 0.14f, 1.00f);
	c[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.08f, 0.09f, 0.12f, 0.85f);
	c[ImGuiCol_MenuBarBg]            = ImVec4(0.10f, 0.12f, 0.16f, 1.00f);
	c[ImGuiCol_ScrollbarBg]          = ImVec4(0.07f, 0.08f, 0.10f, 0.70f);
	c[ImGuiCol_ScrollbarGrab]        = ImVec4(0.26f, 0.30f, 0.38f, 1.00f);
	c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.38f, 0.44f, 0.54f, 1.00f);
	c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.76f, 0.23f, 0.34f, 1.00f);
	c[ImGuiCol_CheckMark]            = ImVec4(0.32f, 0.78f, 0.98f, 1.00f);
	c[ImGuiCol_SliderGrab]           = ImVec4(0.76f, 0.23f, 0.34f, 0.90f);
	c[ImGuiCol_SliderGrabActive]     = ImVec4(0.92f, 0.32f, 0.44f, 1.00f);
	c[ImGuiCol_Button]               = ImVec4(0.16f, 0.19f, 0.25f, 1.00f);
	c[ImGuiCol_ButtonHovered]        = ImVec4(0.25f, 0.30f, 0.39f, 1.00f);
	c[ImGuiCol_ButtonActive]         = ImVec4(0.68f, 0.20f, 0.30f, 1.00f);
	c[ImGuiCol_Header]               = ImVec4(0.56f, 0.17f, 0.26f, 0.45f);
	c[ImGuiCol_HeaderHovered]        = ImVec4(0.68f, 0.20f, 0.31f, 0.70f);
	c[ImGuiCol_HeaderActive]         = ImVec4(0.80f, 0.24f, 0.36f, 0.90f);
	c[ImGuiCol_Separator]            = ImVec4(0.24f, 0.28f, 0.36f, 0.65f);
	c[ImGuiCol_SeparatorHovered]     = ImVec4(0.68f, 0.22f, 0.33f, 0.78f);
	c[ImGuiCol_SeparatorActive]      = ImVec4(0.86f, 0.28f, 0.40f, 1.00f);
	c[ImGuiCol_ResizeGrip]           = ImVec4(0.62f, 0.20f, 0.30f, 0.30f);
	c[ImGuiCol_ResizeGripHovered]    = ImVec4(0.76f, 0.24f, 0.36f, 0.75f);
	c[ImGuiCol_ResizeGripActive]     = ImVec4(0.92f, 0.32f, 0.44f, 0.95f);
	c[ImGuiCol_Tab]                  = ImVec4(0.13f, 0.15f, 0.21f, 0.95f);
	c[ImGuiCol_TabHovered]           = ImVec4(0.56f, 0.17f, 0.26f, 0.85f);
	c[ImGuiCol_TabSelected]          = ImVec4(0.72f, 0.21f, 0.32f, 1.00f);
	c[ImGuiCol_TabDimmed]            = ImVec4(0.10f, 0.11f, 0.16f, 0.95f);
	c[ImGuiCol_TabDimmedSelected]    = ImVec4(0.42f, 0.15f, 0.22f, 1.00f);
	c[ImGuiCol_TableHeaderBg]        = ImVec4(0.12f, 0.14f, 0.19f, 1.00f);
	c[ImGuiCol_TableBorderStrong]    = ImVec4(0.22f, 0.26f, 0.34f, 0.85f);
	c[ImGuiCol_TableBorderLight]     = ImVec4(0.17f, 0.20f, 0.27f, 0.60f);
	c[ImGuiCol_TableRowBg]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
	c[ImGuiCol_TableRowBgAlt]        = ImVec4(1.00f, 1.00f, 1.00f, 0.025f);
	c[ImGuiCol_TextSelectedBg]       = ImVec4(0.72f, 0.22f, 0.34f, 0.45f);
	c[ImGuiCol_NavCursor]            = ImVec4(0.32f, 0.78f, 0.98f, 1.00f);
	style.FontScaleMain = g_ui_scale;
}

static bool IsImGuiHandledMessage(UINT msg)
{
	switch (msg)
	{
		case WM_MOUSEMOVE:
		case WM_NCMOUSEMOVE:
		case WM_MOUSELEAVE:
		case WM_NCMOUSELEAVE:
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
		case WM_LBUTTONUP:
		case WM_RBUTTONDOWN:
		case WM_RBUTTONDBLCLK:
		case WM_RBUTTONUP:
		case WM_MBUTTONDOWN:
		case WM_MBUTTONDBLCLK:
		case WM_MBUTTONUP:
		case WM_XBUTTONDOWN:
		case WM_XBUTTONDBLCLK:
		case WM_XBUTTONUP:
		case WM_MOUSEWHEEL:
		case WM_MOUSEHWHEEL:
		case WM_KEYDOWN:
		case WM_KEYUP:
		case WM_SYSKEYDOWN:
		case WM_SYSKEYUP:
		case WM_CHAR:
		case WM_IME_COMPOSITION:
		case WM_IME_CHAR:
		case WM_INPUTLANGCHANGE:
		case WM_SETFOCUS:
		case WM_KILLFOCUS:
		case WM_SETCURSOR:
		case WM_DEVICECHANGE:
		case WM_DESTROY:
			return true;
		default:
			return false;
	}
}

static LRESULT CALLBACK OverlayWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	static thread_local int t_in_imgui_wndproc = 0;

	if (g_overlay_open.load() && g_imgui_inited.load() && t_in_imgui_wndproc == 0)
	{
		if (IsImGuiHandledMessage(msg))
		{
			bool wantMouse = false;
			bool wantKb = false;
			LRESULT imguiRet = 0;
			{
				std::lock_guard<std::recursive_mutex> lk(g_imgui_mutex);
				if (g_imgui_inited.load())
				{
					t_in_imgui_wndproc++;
					imguiRet = ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam);
					t_in_imgui_wndproc--;
					ImGuiIO &io = ImGui::GetIO();
					wantMouse = io.WantCaptureMouse;
					wantKb = io.WantCaptureKeyboard || io.WantTextInput;
					g_wants_mouse.store(wantMouse);
					g_wants_keyboard.store(wantKb);
				}
			}

			if (msg == WM_SETCURSOR && wantMouse)
			{
				if (LOWORD(lParam) == HTCLIENT)
					::SetCursor(nullptr);
				return TRUE;
			}

			if (imguiRet && (wantMouse || wantKb))
				return TRUE;

			switch (msg)
			{
				case WM_MOUSEMOVE:
				case WM_LBUTTONDOWN:
				case WM_LBUTTONDBLCLK:
				case WM_LBUTTONUP:
				case WM_RBUTTONDOWN:
				case WM_RBUTTONDBLCLK:
				case WM_RBUTTONUP:
				case WM_MBUTTONDOWN:
				case WM_MBUTTONDBLCLK:
				case WM_MBUTTONUP:
				case WM_XBUTTONDOWN:
				case WM_XBUTTONDBLCLK:
				case WM_XBUTTONUP:
				case WM_MOUSEWHEEL:
				case WM_MOUSEHWHEEL:
					if (wantMouse)
						return 0;
					break;
				case WM_KEYDOWN:
				case WM_KEYUP:
				case WM_SYSKEYDOWN:
				case WM_SYSKEYUP:
				case WM_CHAR:
					if (wantKb)
						return 0;
					break;
				default:
					break;
			}
		}
	}
	else if (!g_overlay_open.load())
	{
		g_wants_mouse.store(false);
		g_wants_keyboard.store(false);
	}

	if (msg == WM_MOUSEWHEEL && camera_tool_wants_mouse() && !(g_overlay_open.load() && g_wants_mouse.load()))
	{
		camera_tool_on_mouse_wheel((int)(short)HIWORD(wParam));
		return 0;
	}

	return CallWindowProcW(g_orig_wndproc, hWnd, msg, wParam, lParam);
}

static void EnsureWndProcHooked(IDXGISwapChain *sc)
{
	if (g_orig_wndproc || !sc)
		return;
	DXGI_SWAP_CHAIN_DESC desc{};
	if (SUCCEEDED(sc->GetDesc(&desc)) && desc.OutputWindow)
	{
		g_hwnd = desc.OutputWindow;
		g_orig_wndproc = (WNDPROC)SetWindowLongPtrW(g_hwnd, GWLP_WNDPROC, (LONG_PTR)OverlayWndProc);
		DPRINTF("extra_overlay: WndProc subclass installed on HWND %p.\n", g_hwnd);
	}
}

static void WaitForGpu()
{
	if (!g_cmd_queue || !g_fence || !g_fence_event)
		return;
	UINT64 val = ++g_fence_val;
	if (SUCCEEDED(g_cmd_queue->Signal(g_fence, val)))
	{
		if (g_fence->GetCompletedValue() < val)
		{
			g_fence->SetEventOnCompletion(val, g_fence_event);
			WaitForSingleObject(g_fence_event, INFINITE);
		}
	}
}

static void WaitForFrame(UINT idx)
{
	if (!g_fence || !g_fence_event || idx >= kMaxBackBuffers)
		return;
	UINT64 target = g_frame_fence[idx];
	if (target != 0 && g_fence->GetCompletedValue() < target)
	{
		g_fence->SetEventOnCompletion(target, g_fence_event);
		WaitForSingleObject(g_fence_event, INFINITE);
	}
}

static void ReleaseBackBuffers()
{
	for (UINT i = 0; i < kMaxBackBuffers; i++)
		SafeRelease(g_backbuffers[i]);
	g_buffer_count = 0;
}

static void ShutdownImGui()
{
	std::lock_guard<std::recursive_mutex> lk(g_imgui_mutex);
	WaitForGpu();
	if (g_imgui_inited.load())
	{
		g_imgui_inited.store(false);
		ImGui_ImplDX12_Shutdown();
		ImGui_ImplWin32_Shutdown();
		ImGui::DestroyContext();
	}
	ReleaseBackBuffers();
	for (UINT i = 0; i < kMaxBackBuffers; i++)
		SafeRelease(g_cmd_alloc[i]);
	SafeRelease(g_cmd_list);
	SafeRelease(g_srv_heap);
	SafeRelease(g_rtv_heap);
	SafeRelease(g_fence);
	if (g_fence_event) { CloseHandle(g_fence_event); g_fence_event = nullptr; }
	SafeRelease(g_swapchain3);
	SafeRelease(g_device);
}

static bool InitImGuiResources(IDXGISwapChain *sc)
{
	if (g_imgui_failed || !sc || !g_cmd_queue)
		return false;

	ID3D12Device *scDev = nullptr;
	if (FAILED(sc->GetDevice(kIID_ID3D12Device, (void **)&scDev)) || !scDev)
		return false;

	if (g_imgui_inited.load())
	{
		if (scDev == g_device)
		{
			scDev->Release();
			return true;
		}
		DPRINTF("extra_overlay: SwapChain DX12 device changed, reinitializing Dear ImGui.\n");
		ShutdownImGui();
	}

	EnsureWndProcHooked(sc);
	if (!g_hwnd)
	{
		scDev->Release();
		return false;
	}

	DXGI_SWAP_CHAIN_DESC sd{};
	sc->GetDesc(&sd);
	UINT bufCount = sd.BufferCount;
	if (bufCount == 0 || bufCount > kMaxBackBuffers)
		bufCount = 3;

	std::lock_guard<std::recursive_mutex> lk(g_imgui_mutex);
	g_device = scDev;
	sc->QueryInterface(kIID_IDXGISwapChain3, (void **)&g_swapchain3);

	D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
	D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
	rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtvDesc.NumDescriptors = kMaxBackBuffers;
	rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
	if (FAILED(g_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&g_rtv_heap))))
		goto fail;

	{
		UINT rtvInc = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		D3D12_CPU_DESCRIPTOR_HANDLE h = g_rtv_heap->GetCPUDescriptorHandleForHeapStart();
		for (UINT i = 0; i < kMaxBackBuffers; i++)
		{
			g_rtv_handles[i] = h;
			h.ptr += rtvInc;
		}
	}

	srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	srvDesc.NumDescriptors = 64;
	srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	if (FAILED(g_device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&g_srv_heap))))
		goto fail;

	for (UINT i = 0; i < kMaxBackBuffers; i++)
	{
		if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&g_cmd_alloc[i]))))
			goto fail;
	}
	if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, g_cmd_alloc[0], nullptr, IID_PPV_ARGS(&g_cmd_list))))
		goto fail;
	g_cmd_list->Close();

	if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&g_fence))))
		goto fail;
	g_fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	g_fence_val = 0;
	memset(g_frame_fence, 0, sizeof(g_frame_fence));

	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	BuildIniPath();

	{
		ImGuiIO &io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
		io.IniFilename = g_ini_path;

		const char *kFontPath = "C:\\Windows\\Fonts\\segoeui.ttf";
		DWORD attr = GetFileAttributesA(kFontPath);
		if (attr != INVALID_FILE_ATTRIBUTES)
			io.Fonts->AddFontFromFileTTF(kFontPath, 17.0f);
		if (io.Fonts->Fonts.Size == 0)
			io.Fonts->AddFontDefault();

		ApplyReframeworkStyle();

		ImGui_ImplDX12_InitInfo initInfo{};
		initInfo.Device = g_device;
		initInfo.CommandQueue = g_cmd_queue;
		initInfo.NumFramesInFlight = (int)bufCount;
		initInfo.RTVFormat = sd.BufferDesc.Format;
		initInfo.SrvDescriptorHeap = g_srv_heap;
		initInfo.SrvDescriptorCount = 64;

		if (!ImGui_ImplWin32_Init(g_hwnd) || !ImGui_ImplDX12_Init(&initInfo))
		{
			ImGui_ImplDX12_Shutdown();
			ImGui_ImplWin32_Shutdown();
			ImGui::DestroyContext();
			goto fail;
		}
	}

	g_imgui_inited.store(true);
	DPRINTF("extra_overlay: Dear ImGui %s DX12 initialized (HWND=%p, buffers=%u, fmt=%u).\n",
	        IMGUI_VERSION, g_hwnd, bufCount, (unsigned)sd.BufferDesc.Format);
	return true;

fail:
	DPRINTF("extra_overlay: Dear ImGui DX12 backend initialization failed.\n");
	ReleaseBackBuffers();
	for (UINT i = 0; i < kMaxBackBuffers; i++) SafeRelease(g_cmd_alloc[i]);
	SafeRelease(g_cmd_list);
	SafeRelease(g_srv_heap);
	SafeRelease(g_rtv_heap);
	SafeRelease(g_fence);
	if (g_fence_event) { CloseHandle(g_fence_event); g_fence_event = nullptr; }
	SafeRelease(g_swapchain3);
	SafeRelease(g_device);
	g_imgui_failed = true;
	return false;
}

static bool EnsureRenderTarget(IDXGISwapChain *sc, UINT &outIdx, UINT &outW, UINT &outH)
{
	DXGI_SWAP_CHAIN_DESC sd{};
	if (FAILED(sc->GetDesc(&sd)))
		return false;
	UINT count = sd.BufferCount;
	if (count == 0 || count > kMaxBackBuffers)
		return false;

	if (g_buffer_count != count || !g_backbuffers[0])
	{
		ReleaseBackBuffers();
		for (UINT i = 0; i < count; i++)
		{
			ID3D12Resource *bb = nullptr;
			if (FAILED(sc->GetBuffer(i, kIID_ID3D12Resource, (void **)&bb)) || !bb)
			{
				ReleaseBackBuffers();
				return false;
			}
			g_backbuffers[i] = bb;
			g_device->CreateRenderTargetView(bb, nullptr, g_rtv_handles[i]);
		}
		g_buffer_count = count;
	}

	outIdx = g_swapchain3 ? g_swapchain3->GetCurrentBackBufferIndex() : 0;
	if (outIdx >= g_buffer_count)
		outIdx = 0;

	D3D12_RESOURCE_DESC rd = g_backbuffers[outIdx]->GetDesc();
	outW = (UINT)rd.Width;
	outH = (UINT)rd.Height;
	return true;
}

static void RefreshSnapshotsIfNeeded()
{
	ULONGLONG now = GetTickCount64();
	bool forced = g_force_refresh.exchange(false);
	bool refresh_player = forced || (now - g_last_refresh_ms) >= 500;
	bool refresh_catalog = forced || g_last_catalog_refresh_ms == 0 ||
		(g_active_tab == 2 && (now - g_last_catalog_refresh_ms) >= 1500);
	if (!refresh_player && !refresh_catalog)
		return;

	if (refresh_player)
	{
		g_last_refresh_ms = now;
		layer2_get_extra_overlay_snapshot(g_ui_player, g_player_snap);
		layer2_get_stage_overlay_snapshot(g_stage_snap, g_active_stage_name, g_active_stage_mod);
		if (g_extra_cat_tab > (int)g_player_snap.categories.size())
			g_extra_cat_tab = 0;
	}
	if (refresh_catalog)
	{
		g_last_catalog_refresh_ms = now;
		layer2_get_all_mods_catalog(g_catalog_snap);

		g_catalog_chars.clear();
		g_catalog_chars.push_back("All Characters");
		for (const auto &cm : g_catalog_snap)
		{
			if (cm.chara_code.empty())
				continue;
			if (std::find(g_catalog_chars.begin(), g_catalog_chars.end(), cm.chara_code) == g_catalog_chars.end())
				g_catalog_chars.push_back(cm.chara_code);
		}
		if (g_catalog_chars.size() > 1)
		{
			std::sort(g_catalog_chars.begin() + 1, g_catalog_chars.end());
		}
		if (g_catalog_char_idx >= (int)g_catalog_chars.size())
			g_catalog_char_idx = 0;
	}
}

static const char *ModTypeLabel(int type)
{
	switch (type)
	{
		case MOD_TYPE_COSTUME: return "Costume";
		case MOD_TYPE_HAIR:    return "Hair";
		case MOD_TYPE_FACE:    return "Face";
		case MOD_TYPE_STAGE:   return "Stage";
		case MOD_TYPE_EXTRA:   return "Extra";
		default:               return "Other";
	}
}

static ImVec4 ModTypeColor(int type)
{
	switch (type)
	{
		case MOD_TYPE_COSTUME: return ImVec4(0.36f, 0.78f, 0.98f, 1.00f);
		case MOD_TYPE_HAIR:    return ImVec4(0.84f, 0.58f, 0.98f, 1.00f);
		case MOD_TYPE_FACE:    return ImVec4(0.38f, 0.92f, 0.86f, 1.00f);
		case MOD_TYPE_STAGE:   return ImVec4(0.45f, 0.88f, 0.56f, 1.00f);
		case MOD_TYPE_EXTRA:   return ImVec4(0.98f, 0.68f, 0.30f, 1.00f);
		default:               return ImVec4(0.80f, 0.80f, 0.80f, 1.00f);
	}
}

static void DrawColoredBadge(const char *text, const ImVec4 &color)
{
	ImGui::PushStyleColor(ImGuiCol_Text, color);
	ImGui::TextUnformatted(text);
	ImGui::PopStyleColor();
}

static void RenderPlayerCostumesSection()
{
	std::string header = "Costumes for " + g_player_snap.chara_code + " (" + std::to_string(g_player_snap.costumes.size()) + ")###CharCostumes";
	if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ImGui::Text("Current Slot: %s  |  Equipped: ", g_player_snap.current_costume_slot.c_str());
	ImGui::SameLine(0.0f, 0.0f);
	DrawColoredBadge(g_player_snap.active_costume_mod.c_str(),
		(g_player_snap.active_costume_mod != "Vanilla") ? ImVec4(0.40f, 0.90f, 0.55f, 1.0f) : ImVec4(0.65f, 0.68f, 0.75f, 1.0f));
	if (g_player_snap.current_costume_hash != 0 && g_player_snap.active_costume_mod != "Vanilla")
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Restore Vanilla##Costume"))
		{
			layer2_overlay_select_costume(g_ui_player, g_player_snap.current_costume_hash, -1);
			g_force_refresh = true;
		}
	}
	if (g_player_snap.costumes.empty())
	{
		ImGui::TextDisabled("No costume mods installed for %s.", g_player_snap.chara_code.c_str());
		return;
	}

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	float h = std::min(190.0f, 34.0f + 28.0f * (float)g_player_snap.costumes.size());
	if (ImGui::BeginTable("##CharCostumeTbl", 4, tf, ImVec2(0.0f, h)))
	{
		ImGui::TableSetupColumn("Slot", ImGuiTableColumnFlags_WidthFixed, 120.0f);
		ImGui::TableSetupColumn("Mod Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Color", ImGuiTableColumnFlags_WidthFixed, 224.0f);
		ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 105.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < g_player_snap.costumes.size(); i++)
		{
			const OverlayCostumeEntry &ce = g_player_snap.costumes[i];
			if (!ContainsCaseInsensitive(ce.friendly_name, g_char_search) &&
				!ContainsCaseInsensitive(ce.slot_name, g_char_search) &&
				!ContainsCaseInsensitive(ce.mod_name, g_char_search))
			{
				continue;
			}

			ImGui::PushID((int)i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (ce.on_current_slot)
				DrawColoredBadge(ce.slot_name.c_str(), ImVec4(0.36f, 0.80f, 1.0f, 1.0f));
			else
				ImGui::TextDisabled("%s", ce.slot_name.c_str());

			ImGui::TableNextColumn();
			bool selected = ce.active_on_player || ce.active_on_slot;
			ImGui::AlignTextToFramePadding();
			if (ImGui::Selectable(ce.friendly_name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
			{
				int next_idx = ce.active_on_player ? -1 : ce.mod_index;
				layer2_overlay_select_costume(g_ui_player, ce.slot_hash, next_idx);
				g_force_refresh = true;
			}
			if (ImGui::IsItemHovered() && ce.mod_name != ce.friendly_name)
				ImGui::SetTooltip("%s", ce.mod_name.c_str());

			ImGui::TableNextColumn();
			DrawModColorCombo("CosCol", ce.mod_name, ce.active_color, ce.colors);

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (ce.active_on_player)
				DrawColoredBadge("Equipped", ImVec4(0.38f, 0.92f, 0.56f, 1.0f));
			else if (ce.active_on_slot)
				DrawColoredBadge("Active (Slot)", ImVec4(0.96f, 0.78f, 0.34f, 1.0f));
			else
				ImGui::TextDisabled("Inactive");

			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderPlayerHairsSection()
{
	std::string header = "Hair Mods for " + g_player_snap.chara_code + " (" + std::to_string(g_player_snap.hairs.size()) + ")###CharHairs";
	if (!ImGui::CollapsingHeader(header.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ImGui::Text("Current Hair: %s  |  Equipped: ",
		g_player_snap.current_hair_slot.empty() ? "None" : g_player_snap.current_hair_slot.c_str());
	ImGui::SameLine(0.0f, 0.0f);
	DrawColoredBadge(g_player_snap.active_hair_mod.c_str(),
		(g_player_snap.active_hair_mod != "Vanilla") ? ImVec4(0.84f, 0.58f, 0.98f, 1.0f) : ImVec4(0.65f, 0.68f, 0.75f, 1.0f));
	if (g_player_snap.current_hair_hash != 0 && g_player_snap.active_hair_mod != "Vanilla")
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Restore Vanilla##Hair"))
		{
			layer2_overlay_select_hair(g_ui_player, g_player_snap.current_hair_hash, -1);
			g_force_refresh = true;
		}
	}
	if (g_player_snap.hairs.empty())
	{
		ImGui::TextDisabled("No hair mods installed for %s.", g_player_snap.chara_code.c_str());
		return;
	}

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	float h = std::min(165.0f, 34.0f + 28.0f * (float)g_player_snap.hairs.size());
	if (ImGui::BeginTable("##CharHairTbl", 4, tf, ImVec2(0.0f, h)))
	{
		ImGui::TableSetupColumn("Hair Slot", ImGuiTableColumnFlags_WidthFixed, 120.0f);
		ImGui::TableSetupColumn("Mod Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Color", ImGuiTableColumnFlags_WidthFixed, 224.0f);
		ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 105.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < g_player_snap.hairs.size(); i++)
		{
			const OverlayHairEntry &he = g_player_snap.hairs[i];
			if (!ContainsCaseInsensitive(he.friendly_name, g_char_search) &&
				!ContainsCaseInsensitive(he.slot_name, g_char_search) &&
				!ContainsCaseInsensitive(he.mod_name, g_char_search))
			{
				continue;
			}

			ImGui::PushID((int)i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (he.on_current_hair)
				DrawColoredBadge(he.slot_name.c_str(), ImVec4(0.84f, 0.58f, 0.98f, 1.0f));
			else
				ImGui::TextDisabled("%s", he.slot_name.c_str());

			ImGui::TableNextColumn();
			bool selected = he.active_on_player || he.active_on_hair_slot;
			ImGui::AlignTextToFramePadding();
			if (ImGui::Selectable(he.friendly_name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
			{
				int next_idx = he.active_on_player ? -1 : he.mod_index;
				layer2_overlay_select_hair(g_ui_player, he.slot_hash, next_idx);
				g_force_refresh = true;
			}
			if (ImGui::IsItemHovered() && he.mod_name != he.friendly_name)
				ImGui::SetTooltip("%s", he.mod_name.c_str());

			ImGui::TableNextColumn();
			DrawModColorCombo("HairCol", he.mod_name, he.active_color, he.colors);

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (he.active_on_player)
				DrawColoredBadge("Equipped", ImVec4(0.38f, 0.92f, 0.56f, 1.0f));
			else if (he.active_on_hair_slot)
				DrawColoredBadge("Active (Slot)", ImVec4(0.96f, 0.78f, 0.34f, 1.0f));
			else
				ImGui::TextDisabled("Inactive");

			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderExtrasListWidget(const char *search_filter, float table_height, bool exclude_face = false)
{
	if (!g_player_snap.has_slot)
	{
		ImGui::TextDisabled("Select a character in Character Select to manage Extras/Accessories.");
		return;
	}
	size_t visible_pool = 0;
	for (const auto &ei : g_player_snap.items)
	{
		if (exclude_face && ei.category == "Face")
			continue;
		visible_pool++;
	}
	if (visible_pool == 0)
	{
		ImGui::TextDisabled("No Extra/Accessory mods available for %s.", g_player_snap.chara_code.c_str());
		return;
	}

	// Category filter pills
	if (ImGui::SmallButton(g_extra_cat_tab == 0 ? "[ All ]" : "All"))
		g_extra_cat_tab = 0;
	for (size_t c = 0; c < g_player_snap.categories.size(); c++)
	{
		if (exclude_face && g_player_snap.categories[c] == "Face")
			continue;
		ImGui::SameLine();
		int idx = (int)c + 1;
		std::string lbl = (g_extra_cat_tab == idx) ? ("[" + g_player_snap.categories[c] + "]") : g_player_snap.categories[c];
		if (ImGui::SmallButton(lbl.c_str()))
		{
			g_extra_cat_tab = idx;
			layer2_overlay_set_category(g_ui_player, g_player_snap.categories[c]);
		}
	}

	std::string active_cat = (g_extra_cat_tab > 0 && g_extra_cat_tab <= (int)g_player_snap.categories.size())
		? g_player_snap.categories[g_extra_cat_tab - 1]
		: "All";
	if (exclude_face && active_cat == "Face")
		active_cat = "All";

	ImGui::SameLine();
	if (ImGui::SmallButton("Cycle Cat"))
	{
		layer2_overlay_cycle_category(g_ui_player, active_cat, true);
		g_force_refresh = true;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("Clear Cat"))
	{
		layer2_overlay_clear_category(g_ui_player, active_cat);
		g_force_refresh = true;
	}
	ImGui::SameLine();
	if (ImGui::SmallButton("Clear All"))
	{
		layer2_overlay_clear_all(g_ui_player);
		g_force_refresh = true;
	}

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	if (ImGui::BeginTable("##ExtrasTbl", 4, tf, ImVec2(0.0f, table_height)))
	{
		ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 34.0f);
		ImGui::TableSetupColumn("Item", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Color", ImGuiTableColumnFlags_WidthFixed, 224.0f);
		ImGui::TableSetupColumn("Category", ImGuiTableColumnFlags_WidthFixed, 95.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < g_player_snap.items.size(); i++)
		{
			const OverlayExtraEntryInfo &ei = g_player_snap.items[i];
			if (exclude_face && ei.category == "Face")
				continue;
			if (active_cat != "All" && ei.category != active_cat)
				continue;
			if (!ContainsCaseInsensitive(ei.label, search_filter) &&
				!ContainsCaseInsensitive(ei.category, search_filter))
			{
				continue;
			}

			ImGui::PushID((int)i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			bool en = ei.enabled;
			if (ImGui::Checkbox("##chk", &en))
			{
				layer2_overlay_toggle_item(g_ui_player, ei.item_index);
				g_force_refresh = true;
			}
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (ImGui::Selectable(ei.label.c_str(), ei.enabled, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
			{
				layer2_overlay_toggle_item(g_ui_player, ei.item_index);
				g_force_refresh = true;
			}
			ImGui::TableNextColumn();
			DrawModColorCombo("ExtraCol", ei.mod_name, ei.active_color, ei.colors);
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			DrawColoredBadge(ei.category.c_str(), ImVec4(0.98f, 0.68f, 0.30f, 1.0f));
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderPlayerFacesSection(const char *search_filter)
{
	std::string fHdr = "Face Mods for " + g_player_snap.chara_code + " (" + std::to_string(g_player_snap.faces.size()) + ")###CharFaces";
	if (!ImGui::CollapsingHeader(fHdr.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
		return;

	ImGui::Text("Current Face: %s  |  Equipped: ",
		g_player_snap.current_face_slot.empty() ? "None" : g_player_snap.current_face_slot.c_str());
	ImGui::SameLine(0.0f, 0.0f);
	DrawColoredBadge(g_player_snap.active_face_mod.c_str(),
		(g_player_snap.active_face_mod != "Vanilla") ? ImVec4(0.38f, 0.92f, 0.86f, 1.0f) : ImVec4(0.65f, 0.68f, 0.75f, 1.0f));
	if (g_player_snap.active_face_mod != "Vanilla")
	{
		ImGui::SameLine();
		if (ImGui::SmallButton("Restore Vanilla##Face"))
		{
			layer2_overlay_select_face(g_ui_player, g_player_snap.current_face_hash, -1);
			g_force_refresh = true;
		}
	}
	if (g_player_snap.faces.empty())
	{
		ImGui::TextDisabled("No face mods installed for %s.", g_player_snap.chara_code.c_str());
		return;
	}

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	float h = std::min(165.0f, 34.0f + 28.0f * (float)g_player_snap.faces.size());
	if (ImGui::BeginTable("##CharFaceTbl", 4, tf, ImVec2(0.0f, h)))
	{
		ImGui::TableSetupColumn("Face Slot", ImGuiTableColumnFlags_WidthFixed, 120.0f);
		ImGui::TableSetupColumn("Mod Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Color", ImGuiTableColumnFlags_WidthFixed, 224.0f);
		ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 105.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < g_player_snap.faces.size(); i++)
		{
			const OverlayFaceEntry &fe = g_player_snap.faces[i];
			if (!ContainsCaseInsensitive(fe.friendly_name, search_filter) &&
				!ContainsCaseInsensitive(fe.slot_name, search_filter) &&
				!ContainsCaseInsensitive(fe.mod_name, search_filter))
			{
				continue;
			}

			ImGui::PushID((int)i + 10000);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (fe.on_current_face)
				DrawColoredBadge(fe.slot_name.c_str(), ImVec4(0.38f, 0.92f, 0.86f, 1.0f));
			else
				ImGui::TextDisabled("%s", fe.slot_name.c_str());

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (ImGui::Selectable(fe.friendly_name.c_str(), fe.active_on_player, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
			{
				int next_idx = fe.active_on_player ? -1 : fe.mod_index;
				layer2_overlay_select_face(g_ui_player, fe.slot_hash, next_idx);
				g_force_refresh = true;
			}
			if (ImGui::IsItemHovered() && fe.mod_name != fe.friendly_name)
				ImGui::SetTooltip("%s", fe.mod_name.c_str());

			ImGui::TableNextColumn();
			DrawModColorCombo("FaceCol", fe.mod_name, fe.active_color, fe.colors);

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (fe.active_on_player)
				DrawColoredBadge("Equipped", ImVec4(0.38f, 0.92f, 0.56f, 1.0f));
			else
				ImGui::TextDisabled("Inactive");

			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderCharacterTab()
{
	if (!g_player_snap.has_slot)
	{
		ImGui::Spacing();
		ImGui::TextColored(ImVec4(0.98f, 0.74f, 0.36f, 1.0f), "No character slot is currently active for P%d.", g_ui_player + 1);
		ImGui::TextWrapped("Enter Character Select or pick any character/mod globally from the \"All Mods\" tab.");
		return;
	}

	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##CharSearch", "Filter character costumes, hairs, faces, or extras...", g_char_search, sizeof(g_char_search));
	ImGui::Spacing();

	RenderPlayerCostumesSection();
	RenderPlayerHairsSection();
	RenderPlayerFacesSection(g_char_search);

	int extra_cnt = 0;
	for (const auto &ei : g_player_snap.items)
		if (ei.category != "Face") extra_cnt++;
	std::string exHdr = "Extras & Accessories (" + std::to_string(extra_cnt) + ")###CharExtras";
	if (ImGui::CollapsingHeader(exHdr.c_str(), extra_cnt > 0 ? ImGuiTreeNodeFlags_DefaultOpen : 0))
	{
		RenderExtrasListWidget(g_char_search, 175.0f, true);
	}
}

static void RenderExtrasTab()
{
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##ExtraSearch", "Filter extras by name or body part (Head, Tail, Extra...)...", g_extra_search, sizeof(g_extra_search));
	ImGui::Spacing();
	RenderExtrasListWidget(g_extra_search, -1.0f);
}

static void RenderAllModsTab()
{
	int cnt_all = (int)g_catalog_snap.size();
	int cnt_cos = 0, cnt_hair = 0, cnt_face = 0, cnt_extra = 0, cnt_stage = 0;
	for (const auto &cm : g_catalog_snap)
	{
		if (cm.type == MOD_TYPE_COSTUME) cnt_cos++;
		else if (cm.type == MOD_TYPE_HAIR) cnt_hair++;
		else if (cm.type == MOD_TYPE_FACE) cnt_face++;
		else if (cm.type == MOD_TYPE_EXTRA) cnt_extra++;
		else if (cm.type == MOD_TYPE_STAGE) cnt_stage++;
	}

	auto TypePill = [&](const char *label, int type_val) {
		bool active = (g_catalog_type_filter == type_val);
		if (active)
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.20f, 0.30f, 1.0f));
		if (ImGui::SmallButton(label))
			g_catalog_type_filter = type_val;
		if (active)
			ImGui::PopStyleColor();
	};

	char lAll[48], lCos[48], lHair[48], lFace[48], lExt[48], lStg[48];
	snprintf(lAll,  sizeof(lAll),  "All (%d)##TAll",       cnt_all);
	snprintf(lCos,  sizeof(lCos),  "Costumes (%d)##TCos",  cnt_cos);
	snprintf(lHair, sizeof(lHair), "Hair (%d)##THair",     cnt_hair);
	snprintf(lFace, sizeof(lFace), "Faces (%d)##TFace",    cnt_face);
	snprintf(lExt,  sizeof(lExt),  "Extras (%d)##TExt",    cnt_extra);
	snprintf(lStg,  sizeof(lStg),  "Stages (%d)##TStg",    cnt_stage);

	TypePill(lAll, -1);
	ImGui::SameLine(); TypePill(lCos,  MOD_TYPE_COSTUME);
	ImGui::SameLine(); TypePill(lHair, MOD_TYPE_HAIR);
	ImGui::SameLine(); TypePill(lFace, MOD_TYPE_FACE);
	ImGui::SameLine(); TypePill(lExt,  MOD_TYPE_EXTRA);
	ImGui::SameLine(); TypePill(lStg,  MOD_TYPE_STAGE);
	ImGui::SameLine();
	ImGui::Checkbox("Active Only", &g_catalog_active_only);

	// Character combo + Search bar on one compact row
	ImGui::SetNextItemWidth(145.0f);
	const char *curCharLabel = (!g_catalog_chars.empty() && g_catalog_char_idx < (int)g_catalog_chars.size())
		? g_catalog_chars[g_catalog_char_idx].c_str()
		: "All Characters";
	if (ImGui::BeginCombo("##CatalogCharCombo", curCharLabel))
	{
		for (size_t i = 0; i < g_catalog_chars.size(); i++)
		{
			bool sel = ((int)i == g_catalog_char_idx);
			if (ImGui::Selectable(g_catalog_chars[i].c_str(), sel))
				g_catalog_char_idx = (int)i;
			if (sel)
				ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	if (!g_player_snap.chara_code.empty())
	{
		ImGui::SameLine();
		std::string pinBtn = "Current (" + g_player_snap.chara_code + ")##PinChar";
		if (ImGui::SmallButton(pinBtn.c_str()))
		{
			for (size_t i = 1; i < g_catalog_chars.size(); i++)
			{
				if (g_catalog_chars[i] == g_player_snap.chara_code)
				{
					g_catalog_char_idx = (int)i;
					break;
				}
			}
		}
	}
	ImGui::SameLine();
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##CatalogSearch", "Search mod name, slot, character, category...", g_catalog_search, sizeof(g_catalog_search));

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	if (ImGui::BeginTable("##AllModsCatalogTbl", 5, tf, ImVec2(0.0f, -1.0f)))
	{
		ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 68.0f);
		ImGui::TableSetupColumn("Char", ImGuiTableColumnFlags_WidthFixed, 56.0f);
		ImGui::TableSetupColumn("Mod Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("Slot / Category", ImGuiTableColumnFlags_WidthFixed, 155.0f);
		ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 92.0f);
		ImGui::TableHeadersRow();

		std::string char_filter = (g_catalog_char_idx > 0 && g_catalog_char_idx < (int)g_catalog_chars.size())
			? g_catalog_chars[g_catalog_char_idx]
			: std::string();

		for (size_t i = 0; i < g_catalog_snap.size(); i++)
		{
			const OverlayCatalogMod &cm = g_catalog_snap[i];
			if (g_catalog_type_filter >= 0 && cm.type != g_catalog_type_filter)
				continue;
			if (!char_filter.empty() && cm.chara_code != char_filter)
				continue;

			bool active_for_target = (cm.type == MOD_TYPE_STAGE) ? cm.active_stage : ((g_ui_player == 0) ? cm.active_p1 : cm.active_p2);
			if (g_catalog_active_only && !active_for_target)
				continue;

			if (!ContainsCaseInsensitive(cm.friendly_name, g_catalog_search) &&
				!ContainsCaseInsensitive(cm.mod_name, g_catalog_search) &&
				!ContainsCaseInsensitive(cm.chara_code, g_catalog_search) &&
				!ContainsCaseInsensitive(cm.slot_name, g_catalog_search) &&
				!ContainsCaseInsensitive(cm.extra_categories, g_catalog_search))
			{
				continue;
			}

			ImGui::PushID((int)i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			DrawColoredBadge(ModTypeLabel(cm.type), ModTypeColor(cm.type));

			ImGui::TableNextColumn();
			ImGui::TextUnformatted(cm.chara_code.c_str());

			ImGui::TableNextColumn();
			if (ImGui::Selectable(cm.friendly_name.c_str(), active_for_target, ImGuiSelectableFlags_SpanAllColumns))
			{
				layer2_overlay_activate_catalog_mod(g_ui_player, cm.catalog_index);
				g_force_refresh = true;
			}
			if (ImGui::IsItemHovered())
			{
				ImGui::BeginTooltip();
				ImGui::TextUnformatted(cm.mod_name.c_str());
				if (cm.type != MOD_TYPE_STAGE)
					ImGui::TextDisabled("Click to %s on P%d", active_for_target ? "disable" : "enable", g_ui_player + 1);
				else
					ImGui::TextDisabled("Click to %s stage mod", active_for_target ? "disable" : "enable");
				ImGui::EndTooltip();
			}

			ImGui::TableNextColumn();
			if (cm.type == MOD_TYPE_EXTRA && !cm.extra_categories.empty())
				ImGui::Text("%s [%s]", cm.slot_name.c_str(), cm.extra_categories.c_str());
			else
				ImGui::TextUnformatted(cm.slot_name.c_str());

			ImGui::TableNextColumn();
			if (cm.type == MOD_TYPE_STAGE)
			{
				if (cm.active_stage)
					DrawColoredBadge("ON (Stage)", ImVec4(0.42f, 0.92f, 0.56f, 1.0f));
				else
					ImGui::TextDisabled("Off");
			}
			else if (cm.active_p1 || cm.active_p2)
			{
				char st[32];
				std::snprintf(st, sizeof(st), "ON (%s%s%s)",
					cm.active_p1 ? "P1" : "",
					(cm.active_p1 && cm.active_p2) ? "+" : "",
					cm.active_p2 ? "P2" : "");
				DrawColoredBadge(st, active_for_target ? ImVec4(0.42f, 0.92f, 0.56f, 1.0f) : ImVec4(0.95f, 0.76f, 0.35f, 1.0f));
			}
			else
			{
				ImGui::TextDisabled("Off");
			}

			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderStagesTab()
{
	ImGui::Text("Current Stage: %s  |  Active Mod: ",
		g_active_stage_name.empty() ? "Not in Stage Select" : g_active_stage_name.c_str());
	ImGui::SameLine(0.0f, 0.0f);
	DrawColoredBadge(g_active_stage_mod.c_str(),
		(g_active_stage_mod != "Vanilla") ? ImVec4(0.45f, 0.88f, 0.56f, 1.0f) : ImVec4(0.65f, 0.68f, 0.75f, 1.0f));

	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##StageSearch", "Search stage mods...", g_stage_search, sizeof(g_stage_search));
	ImGui::Spacing();

	if (g_stage_snap.empty())
	{
		ImGui::TextDisabled("No Stage mods loaded in REDELBE/Layer2.");
		return;
	}

	ImGuiTableFlags tf = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY;
	if (ImGui::BeginTable("##StagesTbl", 3, tf, ImVec2(0.0f, -1.0f)))
	{
		ImGui::TableSetupColumn("Stage", ImGuiTableColumnFlags_WidthFixed, 130.0f);
		ImGui::TableSetupColumn("Mod Name", ImGuiTableColumnFlags_WidthStretch);
		ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 110.0f);
		ImGui::TableHeadersRow();

		for (size_t i = 0; i < g_stage_snap.size(); i++)
		{
			const OverlayStageEntry &se = g_stage_snap[i];
			if (!ContainsCaseInsensitive(se.friendly_name, g_stage_search) &&
				!ContainsCaseInsensitive(se.stage_name, g_stage_search) &&
				!ContainsCaseInsensitive(se.mod_name, g_stage_search))
			{
				continue;
			}

			ImGui::PushID((int)i);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (se.on_current_stage)
				DrawColoredBadge(se.stage_name.c_str(), ImVec4(0.45f, 0.88f, 0.56f, 1.0f));
			else
				ImGui::TextDisabled("%s", se.stage_name.c_str());

			ImGui::TableNextColumn();
			if (ImGui::Selectable(se.friendly_name.c_str(), se.active_on_stage_slot, ImGuiSelectableFlags_SpanAllColumns))
			{
				layer2_overlay_select_stage(se.stage_hash, se.active_on_stage_slot ? -1 : se.mod_index);
				g_force_refresh = true;
			}
			if (ImGui::IsItemHovered() && se.mod_name != se.friendly_name)
				ImGui::SetTooltip("%s", se.mod_name.c_str());

			ImGui::TableNextColumn();
			if (se.active_on_stage_slot)
				DrawColoredBadge("Active", ImVec4(0.42f, 0.92f, 0.56f, 1.0f));
			else
				ImGui::TextDisabled("Inactive");

			ImGui::PopID();
		}
		ImGui::EndTable();
	}
}

static void RenderSettingsTab()
{
	if (ImGui::CollapsingHeader("Interface", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (ImGui::SliderFloat("UI Scale", &g_ui_scale, 0.85f, 1.50f, "%.2fx"))
			ImGui::GetStyle().FontScaleMain = g_ui_scale;
		if (ImGui::SliderFloat("Window Opacity", &g_bg_alpha, 0.55f, 1.00f, "%.2f"))
			ImGui::GetStyle().Colors[ImGuiCol_WindowBg].w = g_bg_alpha;
		ImGui::Checkbox("Show Status Footer", &g_show_footer);
		if (ImGui::Button("Reset Default Layout"))
		{
			g_ui_scale = 1.0f;
			g_bg_alpha = 0.92f;
			ApplyReframeworkStyle();
			ImGui::SetWindowSize("REDELBE++  //  DOA6 Mod Menu", ImVec2(760.0f, 560.0f), ImGuiCond_Always);
		}
	}

	if (ImGui::CollapsingHeader("Hotkeys & Actions", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::BulletText("Insert / F11 : Toggle Dear ImGui Mod Menu");
		ImGui::BulletText("Esc (in menu) : Close Menu (outside text search)");
		ImGui::BulletText("F : Cycle Costume / Hair / Stage mod on active CSS slot");
		ImGui::BulletText("F6 - F10 : Quick Cycle / Focus / Toggle / Reload / Category Extras");
		ImGui::Spacing();
		if (ImGui::Button("Reload P1 Now"))
		{
			layer2_overlay_request_reload(0);
			g_force_refresh = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Reload P2 Now"))
		{
			layer2_overlay_request_reload(1);
			g_force_refresh = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Refresh Mod Catalog"))
			g_force_refresh = true;
	}

	if (ImGui::CollapsingHeader("Runtime Diagnostics", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("Dear ImGui: %s | DX11 Viewport: %ux%u", IMGUI_VERSION, g_last_vp_w, g_last_vp_h);
		ImGui::Text("Loaded Catalog Mods: %u | Stage Mods: %u",
			(unsigned)g_catalog_snap.size(), (unsigned)g_stage_snap.size());
		ImGui::TextDisabled("Settings file: %s", g_ini_path);
	}
}

namespace
{
struct MathExprParser
{
	const char *p;
	double cur;
	bool ok;

	void SkipWs()
	{
		while (*p && std::isspace((unsigned char)*p))
			p++;
	}

	double ParseExpr()
	{
		double lhs = ParseTerm();
		while (ok)
		{
			SkipWs();
			if (*p == '+')
			{
				p++;
				lhs += ParseTerm();
			}
			else if (*p == '-')
			{
				p++;
				lhs -= ParseTerm();
			}
			else
			{
				break;
			}
		}
		return lhs;
	}

	double ParseTerm()
	{
		double lhs = ParsePower();
		while (ok)
		{
			SkipWs();
			if (*p == '*' && p[1] != '*')
			{
				p++;
				lhs *= ParsePower();
			}
			else if (*p == '/')
			{
				p++;
				double rhs = ParsePower();
				if (!ok || rhs == 0.0)
				{
					ok = false;
					return 0.0;
				}
				lhs /= rhs;
			}
			else
			{
				break;
			}
		}
		return lhs;
	}

	double ParsePower()
	{
		double base = ParseUnary();
		if (!ok)
			return 0.0;
		SkipWs();
		if (*p == '^' || (*p == '*' && p[1] == '*'))
		{
			p += (*p == '^') ? 1 : 2;
			double exp_v = ParsePower(); // right-associative
			if (!ok)
				return 0.0;
			double res = std::pow(base, exp_v);
			if (!std::isfinite(res))
			{
				ok = false;
				return 0.0;
			}
			return res;
		}
		return base;
	}

	double ParseUnary()
	{
		SkipWs();
		if (*p == '+')
		{
			p++;
			return ParseUnary();
		}
		if (*p == '-')
		{
			p++;
			return -ParseUnary();
		}
		return ParsePrimary();
	}

	double ParsePrimary()
	{
		SkipWs();
		if (*p == '(')
		{
			p++;
			double v = ParseExpr();
			SkipWs();
			if (*p != ')')
			{
				ok = false;
				return 0.0;
			}
			p++;
			return v;
		}

		// Variable references: cur, x
		if ((p[0] == 'c' || p[0] == 'C') &&
			(p[1] == 'u' || p[1] == 'U') &&
			(p[2] == 'r' || p[2] == 'R') &&
			!std::isalnum((unsigned char)p[3]) && p[3] != '_')
		{
			p += 3;
			return cur;
		}
		if ((p[0] == 'x' || p[0] == 'X') &&
			!std::isalnum((unsigned char)p[1]) && p[1] != '_')
		{
			p += 1;
			return cur;
		}

		if (std::isdigit((unsigned char)*p) || *p == '.')
		{
			char *end = nullptr;
			double v = std::strtod(p, &end);
			if (end == p || !std::isfinite(v))
			{
				ok = false;
				return 0.0;
			}
			p = end;
			return v;
		}

		ok = false;
		return 0.0;
	}
};

static bool EvalMathExpr(const char *raw, double cur, double *out)
{
	if (!raw || !out)
		return false;

	std::string s(raw);
	size_t b = 0;
	while (b < s.size() && std::isspace((unsigned char)s[b]))
		b++;
	size_t e = s.size();
	while (e > b && std::isspace((unsigned char)s[e - 1]))
		e--;
	if (b >= e)
		return false;
	s = s.substr(b, e - b);

	// Support Blender-style shorthand relative to current value:
	// *2, /2, ^2, **2, +=50, -=20, *=2, /=2, ^=2
	std::string expr = s;
	if (s.size() >= 2 && s[1] == '=' && (s[0] == '+' || s[0] == '-' || s[0] == '*' || s[0] == '/' || s[0] == '^'))
	{
		expr = std::string("cur") + s[0] + "(" + s.substr(2) + ")";
	}
	else if (s.size() >= 3 && s[0] == '*' && s[1] == '*' && s[2] != '=')
	{
		expr = std::string("cur^(") + s.substr(2) + ")";
	}
	else if (s[0] == '*' || s[0] == '/' || s[0] == '^')
	{
		expr = std::string("cur") + s[0] + "(" + s.substr(1) + ")";
	}

	MathExprParser parser{ expr.c_str(), cur, true };
	double val = parser.ParseExpr();
	parser.SkipWs();
	if (!parser.ok || *parser.p != '\0' || !std::isfinite(val))
		return false;
	*out = val;
	return true;
}

static void FormatFloatSmart(char *buf, size_t sz, float v, const char *fmt)
{
	if (v == 0.0f)
		v = 0.0f; // normalize -0.0f
	float av = std::fabs(v);
	if (v != 0.0f && (av < 1e-4f || av >= 1e7f))
		snprintf(buf, sz, "%.5g", (double)v);
	else
		snprintf(buf, sz, fmt, (double)v);
}

struct MathFieldSlot
{
	ImGuiID id;
	char buf[128];
	bool active;
	bool edited;
};

static bool DrawMathFloatField(const char *id, float cur, float *out_val, float width, const char *fmt, bool allow_unchanged_enter = false)
{
	static MathFieldSlot s_slots[8] = {};

	ImGuiID wid = ImGui::GetID(id);
	MathFieldSlot *slot = nullptr;
	for (int i = 0; i < 8; i++)
	{
		if (s_slots[i].active && s_slots[i].id == wid)
		{
			slot = &s_slots[i];
			break;
		}
	}

	char disp[128] = {};
	FormatFloatSmart(disp, sizeof(disp), cur, fmt);

	ImGui::SetNextItemWidth(width);
	const ImGuiInputTextFlags flags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll;
	char *edit_buf = slot ? slot->buf : disp;
	size_t edit_sz = slot ? sizeof(slot->buf) : sizeof(disp);

	bool enter_pressed = ImGui::InputText(id, edit_buf, edit_sz, flags);
	if (ImGui::IsItemActivated() && !slot)
	{
		for (int i = 0; i < 8; i++)
		{
			if (!s_slots[i].active)
			{
				slot = &s_slots[i];
				break;
			}
		}
		if (!slot)
			slot = &s_slots[0];
		slot->id = wid;
		snprintf(slot->buf, sizeof(slot->buf), "%s", disp);
		slot->active = true;
		slot->edited = false;
	}
	if (slot && ImGui::IsItemEdited())
		slot->edited = true;

	bool deact = ImGui::IsItemDeactivated();
	bool deact_after = ImGui::IsItemDeactivatedAfterEdit();
	bool committed = false;

	if (slot && (deact_after || (enter_pressed && (slot->edited || allow_unchanged_enter))))
	{
		double parsed = 0.0;
		if (EvalMathExpr(slot->buf, (double)cur, &parsed) && std::isfinite((float)parsed))
		{
			*out_val = (float)parsed;
			committed = true;
		}
		slot->active = false;
		slot->id = 0;
		slot->edited = false;
	}
	else if (slot && (deact || enter_pressed))
	{
		slot->active = false;
		slot->id = 0;
		slot->edited = false;
	}

	return committed;
}

static bool DrawResetBtn(const char *id, const char *tip = "Reset to default", bool dim = false)
{
	if (dim)
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.19f, 0.24f, 0.65f));
	bool clicked = ImGui::Button(id, ImVec2(24.0f, 0.0f));
	if (dim)
		ImGui::PopStyleColor();
	if (tip && ImGui::IsItemHovered())
		ImGui::SetTooltip("%s", tip);
	return clicked;
}

static const char *SoftRegionLabel(uint32_t region_id, char *buf, size_t sz)
{
	switch (region_id)
	{
	case 0: return "L_Breast";
	case 1: return "R_Breast";
	case 2: return "L_Butt_Up";
	case 3: return "R_Butt_Up";
	case 4: return "L_Butt_Lo";
	case 5: return "R_Butt_Lo";
	default:
		snprintf(buf, sz, "Ext_%u", region_id);
		return buf;
	}
}

static const char *SoftBranchTag(uint32_t br)
{
	switch (br)
	{
	case 0: return "A:9ae0";
	case 1: return "B:f340";
	case 2: return "C:fbf0";
	default: return "?";
	}
}

static bool MatchesParamFilter(const SoftParamDef &d, const char *filter_lower)
{
	if (!filter_lower || !filter_lower[0])
		return true;
	char hay[256];
	snprintf(hay, sizeof(hay), "0x%03x %03x 0x%03x %s %s",
		(unsigned)d.offset, (unsigned)d.offset, (unsigned)d.param_off,
		d.name ? d.name : "", d.hint ? d.hint : "");
	for (char *p = hay; *p; p++)
		*p = (char)std::tolower((unsigned char)*p);
	return strstr(hay, filter_lower) != nullptr;
}
} // anonymous namespace

static void RenderPhysicsTab()
{
	enum PhysTargetKind : int
	{
		PT_ALL = 0,
		PT_BREASTS = 1,
		PT_BUTT_ALL = 2,
		PT_BUTT_UP = 3,
		PT_BUTT_LO = 4,
		PT_SINGLE = 5,
	};

	static bool s_unlock_limits = false;
	static int  s_target_kind = PT_BREASTS;
	static uint32_t s_target_rid = 0;
	static float s_impulse_strength = 0.50f;
	static bool s_only_solver_used = true;
	static bool s_hide_zero_params = false;
	static char s_param_filter[64] = {};
	static ULONGLONG s_saved_flash_ms = 0;
	static ULONGLONG s_reset_flash_ms = 0;

	PhysicsLiveStats st = {};
	physics_uncensor_get_live_stats(&st);

	PhysicsRegionInfo regions[64] = {};
	int reg_count = physics_uncensor_get_regions(regions, 64);

	auto matches_target = [&](const PhysicsRegionInfo &r) -> bool {
		switch (s_target_kind)
		{
		case PT_ALL:      return true;
		case PT_BREASTS:  return r.role == 1 || (r.role == 0 && r.region_id < 2);
		case PT_BUTT_ALL: return r.role == 2 || (r.role == 0 && r.region_id >= 2 && r.region_id <= 5);
		case PT_BUTT_UP:  return r.region_id == 2 || r.region_id == 3;
		case PT_BUTT_LO:  return r.region_id == 4 || r.region_id == 5;
		case PT_SINGLE:   return r.region_id == s_target_rid;
		default:          return false;
		}
	};

	int cnt_breasts = 0, cnt_butt_all = 0, cnt_butt_up = 0, cnt_butt_lo = 0;
	for (int i = 0; i < reg_count; i++)
	{
		const PhysicsRegionInfo &r = regions[i];
		if (r.role == 1 || (r.role == 0 && r.region_id < 2)) cnt_breasts++;
		if (r.role == 2 || (r.role == 0 && r.region_id >= 2 && r.region_id <= 5)) cnt_butt_all++;
		if (r.region_id == 2 || r.region_id == 3) cnt_butt_up++;
		if (r.region_id == 4 || r.region_id == 5) cnt_butt_lo++;
	}

	int target_indices_buf[64];
	int target_slots_buf[64];
	int target_count = 0;
	for (int i = 0; i < reg_count; i++)
	{
		if (matches_target(regions[i]))
		{
			target_indices_buf[target_count] = i;
			target_slots_buf[target_count] = regions[i].slot;
			target_count++;
		}
	}
	// Fallback cleanly to All if current preset has 0 live regions (e.g. switched costume)
	if (target_count == 0 && reg_count > 0 && s_target_kind == PT_SINGLE)
	{
		s_target_kind = PT_ALL;
		for (int i = 0; i < reg_count; i++)
		{
			target_indices_buf[target_count] = i;
			target_slots_buf[target_count] = regions[i].slot;
			target_count++;
		}
	}
	struct SliceView {
		const int *p; int n;
		bool empty() const { return n == 0; }
		size_t size() const { return (size_t)n; }
		int operator[](size_t i) const { return p[i]; }
		const int *begin() const { return p; }
		const int *end() const { return p + n; }
		const int *data() const { return p; }
	};
	SliceView target_indices{ target_indices_buf, target_count };
	SliceView target_slots{ target_slots_buf, target_count };

	const int lead_idx = target_indices.empty() ? -1 : target_indices[0];
	const float sl_w = 220.0f;
	const float num_w = 112.0f;

	// ---- Top Bar: Status, Save / Reset / Auto Save (works on Title Screen!) ----
	ImGui::Text("Hooks:");
	ImGui::SameLine();
	DrawColoredBadge(st.intensity_ok ? "L1 OK" : "L1 OFF",
		st.intensity_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));
	ImGui::SameLine();
	DrawColoredBadge(st.motion_hook_ok ? "L2 OK" : "L2 OFF",
		st.motion_hook_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));
	ImGui::SameLine();
	DrawColoredBadge(st.branch_a_hook_ok ? "BrA Butt OK" : "BrA OFF",
		st.branch_a_hook_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));
	ImGui::SameLine();
	DrawColoredBadge(st.damp_ok ? "Damp OK" : "Damp OFF",
		st.damp_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));
	ImGui::SameLine();
	DrawColoredBadge(st.update_hook_ok ? "Tracer OK" : "Tracer OFF",
		st.update_hook_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));

	ImGui::TextDisabled("Live: %u | A:%llu B:%llu C:%llu | L1:%llu L2:%llu/%llu | BrA:%llu/%llu",
		st.active_regions,
		(unsigned long long)st.branch_a_hits,
		(unsigned long long)st.branch_b_hits,
		(unsigned long long)st.branch_c_hits,
		(unsigned long long)st.detour_hits,
		(unsigned long long)st.loop2_a_hits,
		(unsigned long long)st.loop2_b_hits,
		(unsigned long long)st.bra_squish_hits,
		(unsigned long long)st.bra_motion_hits);

	bool is_dirty = physics_uncensor_is_dirty();
	bool auto_save = physics_uncensor_get_auto_save();
	if (is_dirty)
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.76f, 0.45f, 0.16f, 1.0f));
	if (ImGui::Button(is_dirty ? "Save Physics *" : "Save Physics", ImVec2(125.0f, 0.0f)))
	{
		physics_uncensor_save_settings();
		s_saved_flash_ms = GetTickCount64();
		s_reset_flash_ms = 0;
	}
	if (is_dirty)
		ImGui::PopStyleColor();
	ImGui::SameLine();
	if (ImGui::Button("Reset Saved Defaults", ImVec2(155.0f, 0.0f)))
	{
		physics_uncensor_reset_saved_defaults();
		s_impulse_strength = 0.50f;
		s_reset_flash_ms = GetTickCount64();
		s_saved_flash_ms = 0;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Works on the Title Screen (0 characters loaded).\nResets all live & saved physics settings in REDELBE.ini and clears [Regions] in physics_rules.ini.");
	ImGui::SameLine();
	if (ImGui::Checkbox("Auto Save", &auto_save))
		physics_uncensor_set_auto_save(auto_save);
	ImGui::SameLine();
	ImGui::Checkbox("Widen Ranges", &s_unlock_limits);

	if (is_dirty)
		ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "Unsaved changes (click Save Physics to persist to REDELBE.ini).");
	else if (s_reset_flash_ms && (GetTickCount64() - s_reset_flash_ms) < 3000)
		ImGui::TextColored(ImVec4(0.40f, 0.90f, 0.55f, 1.0f), "All live & saved physics settings reset to vanilla defaults!");
	else if (s_saved_flash_ms && (GetTickCount64() - s_saved_flash_ms) < 2500)
		ImGui::TextColored(ImVec4(0.40f, 0.90f, 0.55f, 1.0f), "Saved physics settings to REDELBE.ini!");

	ImGui::Separator();

	// ---- FIRST CONTROL: Target SOFT Region Dropdown ----
	char cur_target_lbl[128] = {};
	if (reg_count == 0)
	{
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "Global Defaults (No live character loaded)");
	}
	else if (s_target_kind == PT_ALL)
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "All Live SOFT Regions (%d)", reg_count);
	else if (s_target_kind == PT_BREASTS)
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "Both Breasts (0 + 1)  [%d live]", cnt_breasts);
	else if (s_target_kind == PT_BUTT_ALL)
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "All Butt / Thigh (2..5)  [%d live]", cnt_butt_all);
	else if (s_target_kind == PT_BUTT_UP)
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "Both Butt Upper (2 + 3)  [%d live]", cnt_butt_up);
	else if (s_target_kind == PT_BUTT_LO)
		snprintf(cur_target_lbl, sizeof(cur_target_lbl), "Both Butt Lower / Thigh (4 + 5)  [%d live]", cnt_butt_lo);
	else
	{
		char nbuf[24];
		const char *rn = SoftRegionLabel(s_target_rid, nbuf, sizeof(nbuf));
		if (lead_idx >= 0)
		{
			const PhysicsRegionInfo &lr = regions[lead_idx];
			snprintf(cur_target_lbl, sizeof(cur_target_lbl), "%u: %s  (s%d | %s | %un | %uHz)",
				lr.region_id, rn, lr.slot, SoftBranchTag(lr.branch), lr.num_nodes_24, lr.hits_per_sec);
		}
		else
		{
			snprintf(cur_target_lbl, sizeof(cur_target_lbl), "%u: %s", s_target_rid, rn);
		}
	}

	ImGui::Text("Target SOFT:");
	ImGui::SameLine();
	ImGui::SetNextItemWidth(385.0f);
	if (ImGui::BeginCombo("##phys_target_combo", cur_target_lbl))
	{
		char opt[128];
		snprintf(opt, sizeof(opt), "All Live SOFT Regions (%d)", reg_count);
		if (ImGui::Selectable(opt, s_target_kind == PT_ALL)) s_target_kind = PT_ALL;

		snprintf(opt, sizeof(opt), "Both Breasts (0 + 1)  [%d live]", cnt_breasts);
		if (ImGui::Selectable(opt, s_target_kind == PT_BREASTS)) s_target_kind = PT_BREASTS;

		snprintf(opt, sizeof(opt), "All Butt / Thigh (2..5)  [%d live]", cnt_butt_all);
		if (ImGui::Selectable(opt, s_target_kind == PT_BUTT_ALL)) s_target_kind = PT_BUTT_ALL;

		snprintf(opt, sizeof(opt), "Both Butt Upper (2 + 3)  [%d live]", cnt_butt_up);
		if (ImGui::Selectable(opt, s_target_kind == PT_BUTT_UP)) s_target_kind = PT_BUTT_UP;

		snprintf(opt, sizeof(opt), "Both Butt Lower / Thigh (4 + 5)  [%d live]", cnt_butt_lo);
		if (ImGui::Selectable(opt, s_target_kind == PT_BUTT_LO)) s_target_kind = PT_BUTT_LO;

		if (reg_count > 0)
		{
			ImGui::Separator();
			for (int i = 0; i < reg_count; i++)
			{
				const PhysicsRegionInfo &r = regions[i];
				char nbuf[24];
				const char *rn = SoftRegionLabel(r.region_id, nbuf, sizeof(nbuf));
				bool has_ovr = r.has_override || r.has_motion_override || r.has_bias_override;
				snprintf(opt, sizeof(opt), "%u: %s  (s%d | %s | %un | %uHz)%s",
					r.region_id, rn, r.slot, SoftBranchTag(r.branch), r.num_nodes_24, r.hits_per_sec,
					has_ovr ? "  *" : "");
				bool sel = (s_target_kind == PT_SINGLE && s_target_rid == r.region_id);
				if (ImGui::Selectable(opt, sel))
				{
					s_target_kind = PT_SINGLE;
					s_target_rid = r.region_id;
				}
			}
		}
		ImGui::EndCombo();
	}

	if (lead_idx >= 0)
	{
		const PhysicsRegionInfo &lead = regions[lead_idx];
		static const char *kRoleItems[] = { "Auto", "Breast", "Butt", "Other", "Ignore" };
		int role_i = (lead.role <= 4) ? (int)lead.role : 0;
		ImGui::SameLine();
		ImGui::SetNextItemWidth(78.0f);
		if (ImGui::Combo("##target_role", &role_i, kRoleItems, 5))
		{
			for (int idx : target_indices)
				physics_uncensor_set_region_role((int)regions[idx].region_id, (uint32_t)role_i);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Role tag for selected target region(s) (saved to physics_rules.ini on Save Physics).");
		ImGui::SameLine();
		if (ImGui::SmallButton("Reset Target"))
		{
			for (int sl : target_slots)
			{
				physics_uncensor_reset_slot_bias(sl);
				physics_uncensor_reset_slot_motion_scale(sl);
				physics_uncensor_reset_slot_scale(sl);
			}
		}
		ImGui::TextDisabled("Editing %d region(s) | Lead: s%d id=%u %s flags=0x%08x nodes=%u/%u  ptr=0x%llx",
			(int)target_indices.size(), lead.slot, lead.region_id, SoftBranchTag(lead.branch),
			lead.flags, lead.num_nodes_24, lead.num_nodes_2c, (unsigned long long)lead.ptr);
	}
	else
	{
		ImGui::TextDisabled("No live SOFT regions (Title Screen). Global sliders & Reset Saved Defaults still work.");
	}

	ImGui::TextDisabled("Math fields are unlimited (Blender-style): *2, /2, ^2, 150*2, cur+50, (a+b)/c, -200");

	auto DrawScopeTag = [](bool is_saved, const char *tip) {
		ImGui::SameLine();
		ImVec4 col = is_saved ? ImVec4(0.32f, 0.85f, 0.62f, 1.0f) : ImVec4(0.98f, 0.78f, 0.32f, 1.0f);
		ImGui::TextColored(col, is_saved ? "[SAVE]" : "[LIVE]");
		if (tip && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tip);
	};
	ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.62f, 1.0f), "[SAVE]");
	ImGui::SameLine(0.0f, 4.0f);
	ImGui::TextDisabled("Persists via Save Physics (INI/rules) & auto-reapplies on battle start, reload & restart   |");
	ImGui::SameLine();
	ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "[LIVE]");
	ImGui::SameLine(0.0f, 4.0f);
	ImGui::TextDisabled("One-shot action   |   [RO] Read-only");

	// ---- Section 1: Shape, Motion & Damping ----
	ImGui::Spacing();
	if (ImGui::CollapsingHeader("1. Shape, Motion & Damping", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const bool has_target = (lead_idx >= 0);
		const bool edits_global_ini = (!has_target || s_target_kind == PT_ALL);
		const char *scope_tip = edits_global_ini
			? "Editing global default — saved to REDELBE.ini on Save Physics (survives battle start, reload & restart)."
			: "Editing per-region override — saved to [RegionOverrides] in physics_rules.ini on Save Physics & auto-reapplies on battle start, reload & restart.";
		float cur_bias = has_target
			? (regions[lead_idx].has_bias_override ? regions[lead_idx].bias_override : regions[lead_idx].applied_bias)
			: physics_uncensor_get_normal_bias_f();
		float cur_mot = has_target
			? (regions[lead_idx].has_motion_override ? regions[lead_idx].motion_override_pct : regions[lead_idx].applied_motion_pct)
			: physics_uncensor_get_motion_intensity_f();
		float cur_sq = has_target
			? (regions[lead_idx].has_override ? regions[lead_idx].override_pct : regions[lead_idx].applied_scale_pct)
			: physics_uncensor_get_breast_intensity_f();

		if (ImGui::TreeNodeEx("Main  (4 Tested Core Controls)###sec1_main", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth))
		{
		// Surface Push Bias (+out / -in, cm) — ALL 6 regions (Breasts + Butt Up + Butt Lo!)
		float b_min = s_unlock_limits ? -20.0f : -5.0f;
		float b_max = s_unlock_limits ? 20.0f : 5.0f;
		float b_sl = std::max(b_min, std::min(b_max, cur_bias));
		bool chg_b = false;
		float new_b = cur_bias;
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##t_bias_sl", &b_sl, b_min, b_max, "%.3f cm")) { new_b = b_sl; chg_b = true; }
		ImGui::SameLine();
		if (DrawMathFloatField("##t_bias_in", cur_bias, &new_b, num_w, "%.4f")) chg_b = true;
		if (chg_b)
		{
			if (has_target && s_target_kind != PT_ALL)
			{
				for (int sl : target_slots) physics_uncensor_set_slot_bias(sl, new_b);
			}
			else
			{
				physics_uncensor_set_normal_bias_f(new_b);
				if (has_target)
					for (int sl : target_slots) physics_uncensor_set_slot_bias(sl, new_b);
			}
		}
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_t_bias", "Reset Surface Push Bias to 0.0 cm", fabsf(cur_bias) < 1e-5f))
		{
			if (has_target && s_target_kind != PT_ALL)
				for (int sl : target_slots) physics_uncensor_reset_slot_bias(sl);
			else
			{
				physics_uncensor_set_normal_bias_f(0.0f);
				for (int sl : target_slots) physics_uncensor_reset_slot_bias(sl);
			}
		}
		ImGui::SameLine();
		ImGui::Text("Surface Push Bias (+out/-in, All 6 SOFT)");
		DrawScopeTag(true, scope_tip);

		// 3D Motion Scale (%) — Loop 2 on Breasts + Branch A spring on Butt/Thigh!
		float mot_min = s_unlock_limits ? -1000.0f : -200.0f;
		float mot_max = s_unlock_limits ? 1000.0f : 400.0f;
		float mot_sl = std::max(mot_min, std::min(mot_max, cur_mot));
		bool chg_m = false;
		float new_m = cur_mot;
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##t_mot_sl", &mot_sl, mot_min, mot_max, "%.0f%%")) { new_m = mot_sl; chg_m = true; }
		ImGui::SameLine();
		if (DrawMathFloatField("##t_mot_in", cur_mot, &new_m, num_w, "%.1f")) chg_m = true;
		if (chg_m)
		{
			if (has_target && s_target_kind != PT_ALL)
			{
				for (int sl : target_slots) physics_uncensor_set_slot_motion_scale(sl, new_m);
			}
			else
			{
				physics_uncensor_set_motion_intensity_f(new_m);
				if (has_target)
					for (int sl : target_slots) physics_uncensor_set_slot_motion_scale(sl, new_m);
			}
		}
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_t_mot", "Reset 3D Motion Scale to 100%", fabsf(cur_mot - 100.0f) < 1e-3f))
		{
			if (has_target && s_target_kind != PT_ALL)
				for (int sl : target_slots) physics_uncensor_reset_slot_motion_scale(sl);
			else
			{
				physics_uncensor_set_motion_intensity_f(100.0f);
				for (int sl : target_slots) physics_uncensor_reset_slot_motion_scale(sl);
			}
		}
		ImGui::SameLine();
		ImGui::Text("3D Motion Scale (L2 Breasts + BrA Butt)");
		DrawScopeTag(true, scope_tip);

		// Contact Squish Scale (%) — Loop 1 on Breasts + BrAB on Butt/Thigh!
		float sq_min = s_unlock_limits ? -1000.0f : -400.0f;
		float sq_max = s_unlock_limits ? 1000.0f : 400.0f;
		float sq_sl = std::max(sq_min, std::min(sq_max, cur_sq));
		bool chg_s = false;
		float new_s = cur_sq;
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##t_sq_sl", &sq_sl, sq_min, sq_max, "%.0f%%")) { new_s = sq_sl; chg_s = true; }
		ImGui::SameLine();
		if (DrawMathFloatField("##t_sq_in", cur_sq, &new_s, num_w, "%.1f")) chg_s = true;
		if (chg_s)
		{
			if (has_target && s_target_kind != PT_ALL)
			{
				for (int sl : target_slots) physics_uncensor_set_slot_scale(sl, new_s);
			}
			else
			{
				physics_uncensor_set_breast_intensity_f(new_s);
				if (has_target)
					for (int sl : target_slots) physics_uncensor_set_slot_scale(sl, new_s);
			}
		}
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_t_sq", "Reset Contact Squish Scale to 100%", fabsf(cur_sq - 100.0f) < 1e-3f))
		{
			if (has_target && s_target_kind != PT_ALL)
				for (int sl : target_slots) physics_uncensor_reset_slot_scale(sl);
			else
			{
				physics_uncensor_set_breast_intensity_f(100.0f);
				for (int sl : target_slots) physics_uncensor_reset_slot_scale(sl);
			}
		}
		ImGui::SameLine();
		ImGui::Text("Contact Squish Scale (L1 + BrAB)");
		DrawScopeTag(true, scope_tip);

		// Softness Blend (+0x468) — master KTGL softness curve (All 6 SOFT: Breasts + Butt Up + Butt Lo!)
		float soft_v = 0.0f, soft_orig = 0.0f;
		bool soft_mod = false;
		bool soft_ok = (lead_idx >= 0) && physics_uncensor_read_slot_param(regions[lead_idx].slot, 0x468, &soft_v, &soft_orig, &soft_mod);
		float sf_min = s_unlock_limits ? -1.0f : 0.0f;
		float sf_max = s_unlock_limits ? 5.0f : 2.0f;
		float sf_sl = std::max(sf_min, std::min(sf_max, soft_v));
		if (!soft_ok) ImGui::BeginDisabled();
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##t_soft_sl", &sf_sl, sf_min, sf_max, soft_ok ? "%.3f" : "n/a"))
		{
			for (int sl : target_slots)
				physics_uncensor_set_slot_param(sl, 0x468, sf_sl);
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Master SoftBody+0x468 (GetParams p+0x178) softness curve.\nBrC/2D Osc (0x35b3a50): <=1 -> clamp((x+1)*0.5,0.5,1)*arg; >1 -> lerp(arg,1,atan(x-1)*2/pi).\nBrA Butt/Thigh (0x35b9cdc): scales spring return via (1-x).\norig = %.4f  cur = %.4f%s",
				(double)soft_orig, (double)soft_v, soft_mod ? "  [MODIFIED]" : "");
		ImGui::SameLine();
		float sf_typed = soft_v;
		if (DrawMathFloatField("##t_soft_in", soft_v, &sf_typed, num_w, "%.4f"))
		{
			for (int sl : target_slots)
				physics_uncensor_set_slot_param(sl, 0x468, sf_typed);
		}
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_t_soft", "Reset Softness Blend (+0x468) to original on target region(s)", !soft_ok || !soft_mod))
		{
			for (int sl : target_slots)
				physics_uncensor_reset_slot_param(sl, 0x468);
		}
		ImGui::SameLine();
		if (soft_mod)
			ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "Softness Blend (+0x468)");
		else
			ImGui::Text("Softness Blend (+0x468)");
		DrawScopeTag(true, "Saved per region_id to [ParamOverrides] in physics_rules.ini on Save Physics — auto-reapplies on battle start, reload & restart.");
		if (!soft_ok) ImGui::EndDisabled();
		ImGui::TreePop();
		}

		if (ImGui::TreeNodeEx("Extra  (Global Damping & Default Filter)###sec1_extra", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth))
		{
		// Global Velocity Damping (%)
		float damp = physics_uncensor_get_breast_damp_f();
		float d_min = s_unlock_limits ? -50.0f : 0.0f;
		float d_max = s_unlock_limits ? 150.0f : 115.0f;
		float d_sl = std::max(d_min, std::min(d_max, damp));
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##g_damp_sl", &d_sl, d_min, d_max, "%.0f%%"))
			physics_uncensor_set_breast_damp_f(d_sl);
		ImGui::SameLine();
		float d_typed = damp;
		if (DrawMathFloatField("##g_damp_in", damp, &d_typed, num_w, "%.1f"))
			physics_uncensor_set_breast_damp_f(d_typed);
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_g_damp", "Reset Velocity Damping to 100%", fabsf(damp - 100.0f) < 1e-3f))
			physics_uncensor_set_breast_damp_f(100.0f);
		ImGui::SameLine();
		ImGui::Text("Velocity Damping (Global %%)");
		DrawScopeTag(true, "Saved to [Uncensorship] breast_damp in REDELBE.ini on Save Physics.");

		// Global Raw Retention (0x4318fe0)
		float raw = st.damp_raw;
		float raw_orig = st.damp_orig;
		float r_min = s_unlock_limits ? -1.0f : 0.0f;
		float r_max = s_unlock_limits ? 1.5f : 1.05f;
		float r_sl = std::max(r_min, std::min(r_max, raw));
		ImGui::SetNextItemWidth(sl_w);
		if (ImGui::SliderFloat("##g_raw_sl", &r_sl, r_min, r_max, "%.4f"))
			physics_uncensor_set_damp_raw(r_sl);
		ImGui::SameLine();
		float r_typed = raw;
		if (DrawMathFloatField("##g_raw_in", raw, &r_typed, num_w, "%.5f"))
			physics_uncensor_set_damp_raw(r_typed);
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_g_raw", "Reset Raw Retention to vanilla (0.89)", fabsf(raw - raw_orig) < 1e-4f))
			physics_uncensor_reset_damp_raw();
		ImGui::SameLine();
		ImGui::Text("Raw Retention (Global, orig %.4f)", raw_orig);
		DrawScopeTag(true, "Saved to [Uncensorship] softbody_damp_raw in REDELBE.ini on Save Physics.");
		if (fabsf(raw) >= 1.0f)
			ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.35f, 1.0f),
				"WARNING: |Raw Retention| >= 1.0 diverges to Inf/NaN and can freeze/explode physics!");

		// Breasts Only global default filter
		bool breasts_only = physics_uncensor_get_breasts_only();
		if (ImGui::Checkbox("Breasts Only (Global Default Filter)", &breasts_only))
			physics_uncensor_set_breasts_only(breasts_only);
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_g_bo", "Reset Breasts Only to ON", breasts_only))
			physics_uncensor_set_breasts_only(true);
		ImGui::SameLine();
		ImGui::TextDisabled("Target dropdown overrides work even when ON.");
		DrawScopeTag(true, "Saved to [Uncensorship] softbody_breasts_only in REDELBE.ini on Save Physics.");
		ImGui::TreePop();
		}
	}

	// ---- Section 2: Bounce Tester & Live Telemetry ----
	ImGui::Spacing();
	if (ImGui::CollapsingHeader("2. Bounce Tester & Live Telemetry", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (lead_idx < 0)
		{
			ImGui::TextDisabled("Load a character with SOFT regions (Wardrobe / CSS / Match) to test impulses.");
		}
		else
		{
			const PhysicsRegionInfo &lead = regions[lead_idx];
			float osc_pos[3] = {}, osc_vel[3] = {}, l2_d[3] = {}, acc_mag = 0.0f, acc_dir[3] = {};
			if (physics_uncensor_read_slot_osc(lead.slot, osc_pos, osc_vel, l2_d, &acc_mag, acc_dir))
			{
				ImGui::TextDisabled("[RO] Lead s%d (id %u)  OscPos: (%.4f, %.4f, %.4f)  OscVel: (%.4f, %.4f, %.4f)",
					lead.slot, lead.region_id, osc_pos[0], osc_pos[1], osc_pos[2], osc_vel[0], osc_vel[1], osc_vel[2]);
				ImGui::TextDisabled("[RO] Frame Accel (+0x4a4): %.5f  Dir: (%.4f, %.4f, %.4f)  |  L2 Disp: (%.5f, %.5f, %.5f)",
					acc_mag, acc_dir[0], acc_dir[1], acc_dir[2], l2_d[0], l2_d[1], l2_d[2]);
			}

			float imp_max = s_unlock_limits ? 20.0f : 5.0f;
			float imp_sl = std::max(0.0f, std::min(imp_max, s_impulse_strength));
			ImGui::SetNextItemWidth(160.0f);
			if (ImGui::SliderFloat("##imp_sl", &imp_sl, 0.0f, imp_max, "%.2f"))
				s_impulse_strength = imp_sl;
			ImGui::SameLine();
			DrawMathFloatField("##imp_in", s_impulse_strength, &s_impulse_strength, 90.0f, "%.3f");
			ImGui::SameLine();
			if (DrawResetBtn("R##rst_imp", "Reset Impulse Strength to 0.50", fabsf(s_impulse_strength - 0.50f) < 1e-4f))
				s_impulse_strength = 0.50f;
			ImGui::SameLine();
			if (ImGui::SmallButton("Bounce +Y")) { for (int sl : target_slots) physics_uncensor_impulse_slot(sl, 0.0f, s_impulse_strength, 0.0f); }
			ImGui::SameLine();
			if (ImGui::SmallButton("Bounce -Y")) { for (int sl : target_slots) physics_uncensor_impulse_slot(sl, 0.0f, -s_impulse_strength, 0.0f); }
			ImGui::SameLine();
			if (ImGui::SmallButton("Sway X"))    { for (int sl : target_slots) physics_uncensor_impulse_slot(sl, s_impulse_strength, 0.0f, 0.0f); }
			ImGui::SameLine();
			if (ImGui::SmallButton("Push Z"))    { for (int sl : target_slots) physics_uncensor_impulse_slot(sl, 0.0f, 0.0f, s_impulse_strength); }
			DrawScopeTag(false, "One-shot live velocity impulse into SoftBody+0x54C..0x554 (decays naturally, not saved).");
		}
	}

	// ---- Section 3: Advanced SoftBody Parameters (98 Official GetParams) ----
	ImGui::Spacing();
	if (ImGui::CollapsingHeader("3. Advanced SoftBody Parameters (98 Official GetParams)  [SAVE]"))
	{
		ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.62f, 1.0f), "[SAVE]");
		ImGui::SameLine(0.0f, 6.0f);
		ImGui::TextDisabled("Persisted per region_id in physics_rules.ini on Save Physics — auto-reapplies on battle start, reload & restart.");
		if (lead_idx < 0)
		{
			ImGui::TextDisabled("Load a character with SOFT regions to inspect and edit its 98 parameters.");
		}
		else
		{
			const PhysicsRegionInfo &lead = regions[lead_idx];
			char lead_buf[24];
			const char *lead_name = SoftRegionLabel(lead.region_id, lead_buf, sizeof(lead_buf));

			ImGui::Checkbox("Only Solver-Used (verified)", &s_only_solver_used);
			ImGui::SameLine();
			ImGui::Checkbox("Hide Zero", &s_hide_zero_params);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(160.0f);
			ImGui::InputTextWithHint("##pfilt", "Filter name / offset...", s_param_filter, sizeof(s_param_filter));
			ImGui::SameLine();
			if (ImGui::Button("Reset All 98 (Target)"))
			{
				for (int sl : target_slots)
					physics_uncensor_reset_all_slot_params(sl);
			}
			ImGui::TextDisabled("Editing %d target region(s); showing values from s%d (%u:%s, ptr 0x%llx).",
				(int)target_slots.size(), lead.slot, lead.region_id, lead_name, (unsigned long long)lead.ptr);

			std::string filt_lower(s_param_filter);
			for (char &c : filt_lower)
				c = (char)std::tolower((unsigned char)c);

			int param_count = 0;
			const SoftParamDef *defs = physics_uncensor_get_param_defs(&param_count);

			static const char *kGroupTitles[5] = {
				"Core Solver & Limits (13)",
				"2D Osc, Pose & Limits Lo: +0x340..+0x388 (19)",
				"Limits Hi, Sway & Blend: +0x38C..+0x3E0 (21)",
				"3D Lattice Matrix & Deform: +0x3E4..+0x43C (22)",
				"Ext, Softness, Collision & Globals (23)"
			};

			auto CountSubParams = [&](int g, bool want_main, int *out_vis, int *out_mod) {
				int vis = 0, mod_c = 0;
				for (int i = 0; i < param_count; i++)
				{
					if (defs[i].group != g) continue;
					if ((defs[i].is_main != 0) != want_main) continue;
					if (s_only_solver_used && !defs[i].used_in_solver) continue;
					if (!MatchesParamFilter(defs[i], filt_lower.c_str())) continue;
					float val = 0.0f, orig = 0.0f;
					bool mod = false;
					if (!physics_uncensor_read_slot_param(lead.slot, defs[i].offset, &val, &orig, &mod)) continue;
					if (s_hide_zero_params && !mod && val == 0.0f && orig == 0.0f) continue;
					vis++;
					if (mod) mod_c++;
				}
				*out_vis = vis;
				*out_mod = mod_c;
			};

			auto DrawParamTable = [&](const char *tbl_id, int g, bool want_main) {
				if (ImGui::BeginTable(tbl_id, 4,
					ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_Resizable))
				{
					ImGui::TableSetupColumn("Offset / Name", ImGuiTableColumnFlags_WidthFixed, 238.0f);
					ImGui::TableSetupColumn("Slider", ImGuiTableColumnFlags_WidthStretch, 175.0f);
					ImGui::TableSetupColumn("Value (Math)", ImGuiTableColumnFlags_WidthFixed, 118.0f);
					ImGui::TableSetupColumn("R", ImGuiTableColumnFlags_WidthFixed, 28.0f);
					ImGui::TableHeadersRow();

					for (int i = 0; i < param_count; i++)
					{
						const SoftParamDef &d = defs[i];
						if (d.group != g) continue;
						if ((d.is_main != 0) != want_main) continue;
						if (s_only_solver_used && !d.used_in_solver) continue;
						if (!MatchesParamFilter(d, filt_lower.c_str())) continue;

						float cur_v = 0.0f, orig_v = 0.0f;
						bool is_mod = false;
						if (!physics_uncensor_read_slot_param(lead.slot, d.offset, &cur_v, &orig_v, &is_mod)) continue;
						if (s_hide_zero_params && !is_mod && cur_v == 0.0f && orig_v == 0.0f) continue;

						ImGui::PushID((int)d.offset);
						ImGui::TableNextRow();

						ImGui::TableSetColumnIndex(0);
						if (is_mod)
							ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.32f, 1.0f), "0x%03X %s", (unsigned)d.offset, d.name);
						else if (!d.used_in_solver)
							ImGui::TextDisabled("0x%03X %s", (unsigned)d.offset, d.name);
						else
							ImGui::Text("0x%03X %s", (unsigned)d.offset, d.name);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip("%s\nSoftBody+0x%03X  |  param+0x%03X  |  %s  |  %s\norig = %.6g   cur = %.6g   range = [%.4g .. %.4g]%s\n[SAVE] Saved per region_id to physics_rules.ini on Save Physics.",
								d.hint, (unsigned)d.offset, (unsigned)d.param_off,
								d.used_in_solver ? "SOLVER-USED" : "unused/int",
								d.is_main ? "MAIN (Tested)" : "EXTRA",
								(double)orig_v, (double)cur_v, (double)d.ui_min, (double)d.ui_max,
								is_mod ? "  [MODIFIED]" : "");
						ImGui::SameLine();
						ImGui::TextColored(ImVec4(0.32f, 0.85f, 0.62f, 1.0f), "[SAVE]");

						ImGui::TableSetColumnIndex(1);
						float lo = d.ui_min;
						float hi = d.ui_max;
						if (s_unlock_limits)
						{
							float mid = 0.5f * (lo + hi);
							float half = 0.5f * (hi - lo) * 4.0f;
							lo = mid - half;
							hi = mid + half;
						}
						if (cur_v < lo && !is_mod) lo = cur_v * (cur_v < 0 ? 1.5f : 0.5f);
						if (cur_v > hi && !is_mod) hi = cur_v * (cur_v > 0 ? 1.5f : 0.5f);
						float v_sl = std::max(lo, std::min(hi, cur_v));
						const char *pfmt = (hi - lo <= 0.2f) ? "%.5f" : ((hi - lo >= 200.0f) ? "%.1f" : "%.4f");
						ImGui::SetNextItemWidth(-FLT_MIN);
						if (ImGui::SliderFloat("##psl", &v_sl, lo, hi, pfmt))
						{
							for (int sl : target_slots)
								physics_uncensor_set_slot_param(sl, d.offset, v_sl);
						}

						ImGui::TableSetColumnIndex(2);
						float v_typed = cur_v;
						if (DrawMathFloatField("##pin", cur_v, &v_typed, 112.0f, "%.5f"))
						{
							for (int sl : target_slots)
								physics_uncensor_set_slot_param(sl, d.offset, v_typed);
						}

						ImGui::TableSetColumnIndex(3);
						char tip[96];
						snprintf(tip, sizeof(tip), "Reset 0x%03X (%s) to orig %.6g on target region(s)",
							(unsigned)d.offset, d.name, (double)orig_v);
						if (DrawResetBtn("R##prst", tip, !is_mod))
						{
							for (int sl : target_slots)
								physics_uncensor_reset_slot_param(sl, d.offset);
						}

						ImGui::PopID();
					}
					ImGui::EndTable();
				}
			};

			for (int g = 0; g < 5; g++)
			{
				int main_vis = 0, main_mod = 0, ext_vis = 0, ext_mod = 0;
				CountSubParams(g, true,  &main_vis, &main_mod);
				CountSubParams(g, false, &ext_vis,  &ext_mod);
				int visible_in_grp = main_vis + ext_vis;
				int mod_in_grp = main_mod + ext_mod;
				if ((filt_lower[0] != '\0' || s_only_solver_used) && visible_in_grp == 0)
					continue;

				char hdr[128];
				if (mod_in_grp > 0)
					snprintf(hdr, sizeof(hdr), "%s  [%d shown, %d mod]###sb_grp_%d", kGroupTitles[g], visible_in_grp, mod_in_grp, g);
				else
					snprintf(hdr, sizeof(hdr), "%s  [%d shown]###sb_grp_%d", kGroupTitles[g], visible_in_grp, g);

				ImGuiTreeNodeFlags hflags = (g == 0 || filt_lower[0] != '\0') ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
				if (!ImGui::CollapsingHeader(hdr, hflags))
					continue;

				if (main_vis > 0)
				{
					char mhdr[96], mtbl[32];
					if (main_mod > 0)
						snprintf(mhdr, sizeof(mhdr), "Main (Tested)  [%d shown, %d mod]###sb_m_%d", main_vis, main_mod, g);
					else
						snprintf(mhdr, sizeof(mhdr), "Main (Tested)  [%d shown]###sb_m_%d", main_vis, g);
					snprintf(mtbl, sizeof(mtbl), "##sb_tbl_m_%d", g);
					if (ImGui::TreeNodeEx(mhdr, ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth))
					{
						DrawParamTable(mtbl, g, true);
						ImGui::TreePop();
					}
				}
				if (ext_vis > 0)
				{
					char ehdr[96], etbl[32];
					if (ext_mod > 0)
						snprintf(ehdr, sizeof(ehdr), "Extra  [%d shown, %d mod]###sb_e_%d", ext_vis, ext_mod, g);
					else
						snprintf(ehdr, sizeof(ehdr), "Extra  [%d shown]###sb_e_%d", ext_vis, g);
					snprintf(etbl, sizeof(etbl), "##sb_tbl_e_%d", g);
					ImGuiTreeNodeFlags eflags = ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_SpanAvailWidth |
						(filt_lower[0] != '\0' ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
					if (ImGui::TreeNodeEx(ehdr, eflags))
					{
						DrawParamTable(etbl, g, false);
						ImGui::TreePop();
					}
				}
			}
		}
	}

	// ---- Section 4: Uncensorship ----
	ImGui::Spacing();
	if (ImGui::CollapsingHeader("4. Uncensorship", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("Hook:");
		ImGui::SameLine();
		DrawColoredBadge(st.uncensor_ok ? "BreakBlow OK" : "BreakBlow OFF",
			st.uncensor_ok ? ImVec4(0.32f, 0.72f, 0.42f, 1.0f) : ImVec4(0.75f, 0.30f, 0.30f, 1.0f));

		bool unc_blow = physics_uncensor_get_uncensor_blow();
		if (ImGui::Checkbox("Uncensor Break Blow Close-ups (MAR / HON / NIC / SNK / MNT)", &unc_blow))
			physics_uncensor_set_uncensor_blow(unc_blow);
		ImGui::SameLine();
		if (DrawResetBtn("R##rst_unc", "Reset Break Blow uncensor to OFF", !unc_blow))
			physics_uncensor_set_uncensor_blow(false);
		DrawScopeTag(true, "Saved to [Uncensorship] uncensor_loli_blow in REDELBE.ini on Save Physics.");
		ImGui::TextDisabled("Click Save Physics (or enable Auto Save) to persist to [Uncensorship] in REDELBE\\REDELBE.ini.");
	}
}

static void RenderHudCameraTab()
{
	static std::vector<UiLayoutEntry> s_layouts;
	static uint32_t s_act_count = 0;
	static uint32_t s_vis_count = 0;
	static bool s_has_snap = false;
	static char s_dump_status[256] = {};
	static char s_layout_filter[32] = {};
	static bool s_only_active = true;

	UiHudState hs{};
	ui_get_hud_state(&hs);
	bool hud_hidden = hs.hud_hidden;
	int hide_mode = hs.hide_mode;
	bool play_beep = hs.hide_beep;
	bool hide_nameplate = hs.hide_nameplate;
	bool hide_sys_banner = hs.hide_sys_banner;
	bool hide_css_backdrop = hs.hide_css_backdrop;
	bool hide_bg_black = hs.hide_bg_black;
	bool hide_stat_bars = hs.hide_stat_bars;
	bool skip_sys = hs.skip_system_layouts;
	int min_z = hs.min_z_to_hide;
	bool has_lo = hs.has_layout_object;

	if (ImGui::CollapsingHeader("Slot Info Captions", ImGuiTreeNodeFlags_DefaultOpen))
	{
		bool si_css = layer2_get_slot_info_css();
		bool si_sss = layer2_get_slot_info_sss();
		if (ImGui::Checkbox("Show Slot Info in Character Select (CSS)", &si_css))
			layer2_set_slot_info_css(si_css);
		ImGui::SameLine();
		if (ImGui::Checkbox("Show Slot Info in Stage Select (SSS)", &si_sss))
			layer2_set_slot_info_sss(si_sss);
		ImGui::TextDisabled("Shows equipped slot, cross-slot donor (Work), active Costume/Hair/Face mod, and Extras.");
	}

	ImGui::Spacing();
	if (ImGui::CollapsingHeader("Hide HUD", ImGuiTreeNodeFlags_DefaultOpen))
	{
		ImGui::Text("Status:");
		ImGui::SameLine();
		if (hud_hidden)
			DrawColoredBadge("HIDDEN", ImVec4(0.95f, 0.38f, 0.38f, 1.0f));
		else
			DrawColoredBadge("VISIBLE", ImVec4(0.40f, 0.90f, 0.55f, 1.0f));

		if (!has_lo)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("(Layout manager not initialized yet)");
		}

		if (hud_hidden)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.24f, 0.56f, 0.34f, 1.0f));
			if (ImGui::Button("Show HUD  (F5)", ImVec2(145.0f, 0.0f)))
				ui_set_hud_hidden(false, false);
			ImGui::PopStyleColor();
		}
		else
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.21f, 0.32f, 1.0f));
			if (ImGui::Button("Hide HUD  (F5)", ImVec2(145.0f, 0.0f)))
				ui_set_hud_hidden(true, false);
			ImGui::PopStyleColor();
		}
		ImGui::SameLine();
		if (ImGui::Button("Screenshot Mode", ImVec2(135.0f, 0.0f)))
		{
			ui_set_hud_hidden(true, false);
			extra_overlay_set_open(false);
		}
		ImGui::SameLine();
		if (ImGui::Button("Restore All", ImVec2(100.0f, 0.0f)))
			ui_restore_all_layouts();
		ImGui::SameLine();
		if (ImGui::Button("Reload Lists", ImVec2(100.0f, 0.0f)))
			ui_reload_hud_lists();
		ImGui::SameLine();
		if (ImGui::Button("Dump Active", ImVec2(100.0f, 0.0f)))
		{
			char path[MAX_PATH] = {};
			uint32_t act = 0;
			if (ui_dump_active_to_file(path, sizeof(path), &act))
				snprintf(s_dump_status, sizeof(s_dump_status), "Saved %u active layouts -> %s", (unsigned)act, path);
			else
				snprintf(s_dump_status, sizeof(s_dump_status), "Failed to write layout_dump.txt");
		}
		if (s_dump_status[0] != '\0')
			ImGui::TextDisabled("%s", s_dump_status);

		if (ImGui::RadioButton("Smart Curated (Battle + CSS/SSS/Wardrobe)", hide_mode == UI_HIDE_CURATED))
			ui_set_hide_mode(UI_HIDE_CURATED);
		ImGui::SameLine();
		if (ImGui::RadioButton("Battle Only", hide_mode == UI_HIDE_BATTLE))
			ui_set_hide_mode(UI_HIDE_BATTLE);
		ImGui::SameLine();
		if (ImGui::RadioButton("All Safe", hide_mode == UI_HIDE_ALL_SAFE))
			ui_set_hide_mode(UI_HIDE_ALL_SAFE);

		if (hide_mode != UI_HIDE_BATTLE)
		{
			if (ImGui::Checkbox("Hide Background (Black Screen Cutout)", &hide_bg_black))
				ui_set_hide_bg_black(hide_bg_black);
			ImGui::SameLine();
			if (ImGui::Checkbox("Hide System Banner (0xd006f918)", &hide_sys_banner))
				ui_set_hide_sys_banner(hide_sys_banner);
			if (ImGui::Checkbox("Hide CSS Stage Blur (0xaf19c6ae)", &hide_css_backdrop))
				ui_set_hide_css_backdrop(hide_css_backdrop);
			ImGui::SameLine();
			if (ImGui::Checkbox("Hide 0xbbf9987c (hides chars + names!)", &hide_nameplate))
				ui_set_hide_nameplate(hide_nameplate);
			if (ImGui::Checkbox("Hide 0xa37fad03 (hides CSS char!)", &hide_stat_bars))
				ui_set_hide_stat_bars(hide_stat_bars);
		}
		if (hide_mode == UI_HIDE_ALL_SAFE)
		{
			if (ImGui::Checkbox("Skip system (b3b)", &skip_sys))
				ui_set_skip_system_layouts(skip_sys);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(110.0f);
			if (ImGui::InputInt("Min Z", &min_z))
			{
				if (min_z < 1) min_z = 1;
				ui_set_min_z_to_hide(min_z);
			}
		}

		if (ImGui::Checkbox("Beep on F5", &play_beep))
			ui_set_hide_beep(play_beep);
		ImGui::SameLine();
		if (ImGui::SmallButton("Clear Pins"))
			ui_clear_pins();
		ImGui::SameLine();
		ImGui::TextDisabled("Protected: 0x16d94687 (backdrop, prevents black screen)");
	}

	ImGui::Spacing();
	if (ImGui::CollapsingHeader("Advanced Layout Snapshot (Manual Only)"))
	{
		if (ImGui::Button("Refresh Snapshot"))
		{
			ui_snapshot_layouts(s_layouts, &s_act_count, &s_vis_count);
			s_has_snap = true;
		}
		if (s_has_snap)
		{
			ImGui::SameLine();
			ImGui::Text("Total: %u | Active: %u | Active+Visible: %u",
				(unsigned)s_layouts.size(), (unsigned)s_act_count, (unsigned)s_vis_count);
			ImGui::Checkbox("Active only", &s_only_active);
			ImGui::SameLine();
			ImGui::SetNextItemWidth(180.0f);
			ImGui::InputTextWithHint("##LayoutFilter", "Filter hex hash...", s_layout_filter, sizeof(s_layout_filter));

			char filt[32];
			size_t flen = 0;
			for (; s_layout_filter[flen] && flen + 1 < sizeof(filt); flen++)
				filt[flen] = (char)std::tolower((unsigned char)s_layout_filter[flen]);
			filt[flen] = '\0';

			if (ImGui::BeginTable("##LayoutsTbl", 7,
				ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
				ImVec2(0.0f, 220.0f)))
			{
				ImGui::TableSetupScrollFreeze(0, 1);
				ImGui::TableSetupColumn("Hash", ImGuiTableColumnFlags_WidthFixed, 96.0f);
				ImGui::TableSetupColumn("Z", ImGuiTableColumnFlags_WidthFixed, 62.0f);
				ImGui::TableSetupColumn("N", ImGuiTableColumnFlags_WidthFixed, 34.0f);
				ImGui::TableSetupColumn("Flags", ImGuiTableColumnFlags_WidthFixed, 54.0f);
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 92.0f);
				ImGui::TableSetupColumn("Keep", ImGuiTableColumnFlags_WidthFixed, 44.0f);
				ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableHeadersRow();

				for (const auto &e : s_layouts)
				{
					if (s_only_active && !e.active && !e.hidden_by_us && !e.manual_hidden && !e.pinned_visible)
						continue;
					char hbuf[16];
					snprintf(hbuf, sizeof(hbuf), "0x%08x", e.hash);
					if (filt[0] && std::strstr(hbuf, filt) == nullptr)
						continue;

					ImGui::TableNextRow();
					ImGui::PushID((int)e.hash);
					ImGui::TableSetColumnIndex(0); ImGui::TextUnformatted(hbuf);
					ImGui::TableSetColumnIndex(1); ImGui::Text("0x%04x", e.z_order);
					ImGui::TableSetColumnIndex(2); ImGui::TextDisabled("%u", e.instances);
					ImGui::TableSetColumnIndex(3);
					ImGui::Text("%c%c%c%c", e.active ? 'A' : '-', e.visible ? 'V' : '-', e.paused ? 'P' : '-', e.system_flag ? 'S' : '-');
					ImGui::TableSetColumnIndex(4);
					if (e.pinned_visible) DrawColoredBadge("Pinned", ImVec4(0.42f, 0.78f, 0.98f, 1.0f));
					else if (e.manual_hidden) DrawColoredBadge("ManHide", ImVec4(0.95f, 0.56f, 0.25f, 1.0f));
					else if (e.hidden_by_us) DrawColoredBadge("HudHide", ImVec4(0.95f, 0.38f, 0.38f, 1.0f));
					else if (e.active && e.visible) DrawColoredBadge("Active", ImVec4(0.40f, 0.90f, 0.55f, 1.0f));
					else ImGui::TextDisabled("Off");
					ImGui::TableSetColumnIndex(5);
					bool pin = e.pinned_visible;
					if (ImGui::Checkbox("##Pin", &pin))
					{
						ui_set_layout_pinned(e.hash, pin);
						ui_snapshot_layouts(s_layouts, &s_act_count, &s_vis_count);
					}
					ImGui::TableSetColumnIndex(6);
					bool mh = e.manual_hidden;
					if (ImGui::SmallButton(mh ? "Show" : "Hide"))
					{
						ui_set_layout_manual_hidden(e.hash, !mh);
						ui_snapshot_layouts(s_layouts, &s_act_count, &s_vis_count);
					}
					ImGui::SameLine();
					if (ImGui::SmallButton("Copy"))
						ImGui::SetClipboardText(hbuf);
					ImGui::PopID();
				}
				ImGui::EndTable();
			}
		}
		else
		{
			ImGui::SameLine();
			ImGui::TextDisabled("Click Refresh Snapshot only when needed (no auto-polling).");
		}
	}

	ImGui::Spacing();
	camera_tool_render_imgui();
}

static void RenderColorEditorTab()
{
	int modCount = RedelbeMatTex_CE_GetModCount();
	if (modCount <= 0)
	{
		ImGui::TextDisabled("No ColorMask mods (_kidsmask.g1t + [Color.N]) are currently cached.");
		ImGui::TextDisabled("Add _kidsmask.g1t + [ColorMask]/[Color.1] to a mod's mod.ini and restart.");
		return;
	}

	if (!g_ce_inited)
	{
		g_ce_inited = true;
		char firstRel[512] = {};
		if (RedelbeMatTex_CE_GetModRel(0, firstRel, sizeof(firstRel)))
			CeOpenMod(firstRel, 0);
	}

	ImGui::AlignTextToFramePadding();
	ImGui::Text("Mod:");
	ImGui::SameLine();
	std::string curLabel = g_ce_mod_orig_name.empty() ? "(select mod)" : g_ce_mod_orig_name;
	ImGui::SetNextItemWidth(-120.0f);
	if (ImGui::BeginCombo("##CeModSel", curLabel.c_str(), ImGuiComboFlags_HeightLarge))
	{
		for (int i = 0; i < modCount; i++)
		{
			char relBuf[512] = {};
			if (!RedelbeMatTex_CE_GetModRel(i, relBuf, sizeof(relBuf))) continue;
			std::string relLc = CeToLower(relBuf);
			std::string disp = CeFindOrigModName(relLc);
			bool sel = (g_ce_open && g_ce_mod_rel == relLc);
			if (ImGui::Selectable(disp.c_str(), sel) && !sel)
				CeOpenMod(relBuf, 0);
			if (sel) ImGui::SetItemDefaultFocus();
		}
		ImGui::EndCombo();
	}
	ImGui::SameLine();
	if (ImGui::Button("Revert INI", ImVec2(104.0f, 0.0f)) && !g_ce_mod_rel.empty())
		CeOpenMod(g_ce_mod_rel, g_ce_preset_idx, true);

	if (!g_ce_open)
	{
		if (!g_ce_last_err.empty())
			ImGui::TextColored(ImVec4(0.95f, 0.40f, 0.40f, 1.0f), "%s", g_ce_last_err.c_str());
		return;
	}

	int alphaLocked = 1, gBlend = 0, gRfr = 0, presetCount = 0, cachedCount = 0, matCount = 0;
	int hasScratch = RedelbeMatTex_CE_HasLiveScratch();
	char iniPath[512] = {};
	RedelbeMatTex_CE_GetMeta(&alphaLocked, &gBlend, &gRfr, &presetCount, &cachedCount, &matCount, iniPath, sizeof(iniPath));
	if (g_ce_preset_idx >= presetCount) g_ce_preset_idx = (presetCount > 0) ? (presetCount - 1) : 0;
	if (g_ce_loaded_preset_idx != g_ce_preset_idx) CeSyncPresetNameBuf();

	ImGui::Separator();

	ImGui::AlignTextToFramePadding();
	ImGui::Text("Preset:");
	ImGui::SameLine();
	int pIniIdx = 0, pBlendOv = -1, pRfrOv = -1, pHasSw = 0, pIsCached = 0;
	uint32_t pSwRgb = 0x808080u;
	char pNameBuf[128] = {};
	RedelbeMatTex_CE_GetPreset(g_ce_preset_idx, &pIniIdx, pNameBuf, sizeof(pNameBuf), &pBlendOv, &pRfrOv, &pHasSw, &pSwRgb, &pIsCached);

	char curPrev[192];
	snprintf(curPrev, sizeof(curPrev), "%d/%d: %s%s", g_ce_preset_idx + 1, presetCount, pNameBuf, pIsCached ? "" : (hasScratch ? " [Live]" : " [Restart]"));
	ImGui::SetNextItemWidth(250.0f);
	if (ImGui::BeginCombo("##CePresetSel", curPrev, ImGuiComboFlags_HeightLarge))
	{
		for (int i = 0; i < presetCount; i++)
		{
			int ii = 0, bo = -1, ro = -1, hs = 0, ic = 0;
			uint32_t sw = 0;
			char nb[128] = {};
			if (!RedelbeMatTex_CE_GetPreset(i, &ii, nb, sizeof(nb), &bo, &ro, &hs, &sw, &ic)) continue;
			ImGui::PushID(i);
			ImVec4 swc(((sw >> 16) & 0xFFu) / 255.0f, ((sw >> 8) & 0xFFu) / 255.0f, (sw & 0xFFu) / 255.0f, 1.0f);
			ImGui::ColorButton("##psw", swc, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoPicker, ImVec2(14.0f, 14.0f));
			ImGui::SameLine(0.0f, 6.0f);
			char lbl[192];
			snprintf(lbl, sizeof(lbl), "%d/%d: %s%s", i + 1, presetCount, nb, ic ? "" : (hasScratch ? " [Live]" : " [Restart]"));
			bool sel = (i == g_ce_preset_idx);
			if (ImGui::Selectable(lbl, sel))
			{
				g_ce_preset_idx = i;
				CeSyncPresetNameBuf();
				if (ic || hasScratch)
				{
					layer2_overlay_set_mod_color(g_ui_player, g_ce_mod_orig_name, i);
					g_force_refresh = true;
				}
			}
			if (sel) ImGui::SetItemDefaultFocus();
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
	ImGui::SameLine();
	if (ImGui::Button("+ Add", ImVec2(54.0f, 0.0f)))
	{
		int ni = RedelbeMatTex_CE_AddPreset(-1);
		if (ni >= 0) { g_ce_preset_idx = ni; g_ce_dirty = true; CeSyncPresetNameBuf(); g_ce_status = hasScratch ? "Added live preset (Apply Live or pick in dropdown; Save mod.ini to persist)." : "Added preset (Save + restart to activate new slot)."; }
	}
	ImGui::SameLine();
	if (ImGui::Button("Dup", ImVec2(44.0f, 0.0f)))
	{
		int ni = RedelbeMatTex_CE_AddPreset(g_ce_preset_idx);
		if (ni >= 0) { g_ce_preset_idx = ni; g_ce_dirty = true; CeSyncPresetNameBuf(); g_ce_status = hasScratch ? "Duplicated live preset (Apply Live or pick in dropdown; Save mod.ini to persist)." : "Duplicated preset (Save + restart to activate new slot)."; }
	}
	ImGui::SameLine();
	ImGui::BeginDisabled(presetCount <= 1);
	if (ImGui::Button("Del", ImVec2(44.0f, 0.0f)))
	{
		if (RedelbeMatTex_CE_DeletePreset(g_ce_preset_idx))
		{
			if (g_ce_preset_idx > 0) g_ce_preset_idx--;
			g_ce_dirty = true;
			CeSyncPresetNameBuf();
			g_ce_status = hasScratch ? "Deleted preset live (remaining presets use scratch slots; Save mod.ini to persist)." : "Deleted preset (Save + restart to remove slot from cache).";
		}
	}
	ImGui::EndDisabled();

	if (presetCount > 0)
	{
		ImGui::AlignTextToFramePadding();
		ImGui::Text("Name:");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(220.0f);
		if (ImGui::InputText("##CeName", g_ce_name_buf, sizeof(g_ce_name_buf)))
		{
			RedelbeMatTex_CE_SetPreset(g_ce_preset_idx, g_ce_name_buf, pBlendOv, pRfrOv, pHasSw, pSwRgb);
			g_ce_dirty = true;
		}
		ImGui::SameLine(0.0f, 12.0f);
		bool hasSw = (pHasSw != 0);
		if (ImGui::Checkbox("Custom Swatch", &hasSw))
		{
			RedelbeMatTex_CE_SetPreset(g_ce_preset_idx, g_ce_name_buf, pBlendOv, pRfrOv, hasSw ? 1 : 0, pSwRgb);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}
		if (hasSw)
		{
			ImGui::SameLine();
			float swf[3] = { ((pSwRgb >> 16) & 0xFFu) / 255.0f, ((pSwRgb >> 8) & 0xFFu) / 255.0f, (pSwRgb & 0xFFu) / 255.0f };
			ImGui::SetNextItemWidth(130.0f);
			if (ImGui::ColorEdit3("##CeSw", swf, ImGuiColorEditFlags_NoInputs))
			{
				uint32_t nr = ((uint32_t)std::lround(std::max(0.0f, std::min(1.0f, swf[0])) * 255.0f) << 16) |
				              ((uint32_t)std::lround(std::max(0.0f, std::min(1.0f, swf[1])) * 255.0f) << 8) |
				              ((uint32_t)std::lround(std::max(0.0f, std::min(1.0f, swf[2])) * 255.0f));
				RedelbeMatTex_CE_SetPreset(g_ce_preset_idx, g_ce_name_buf, pBlendOv, pRfrOv, 1, nr);
				g_ce_dirty = true;
			}
			if (ImGui::IsItemDeactivatedAfterEdit() && g_ce_auto_apply && pIsCached)
				CeDoApplyLive();
		}

		static const char *kBlendItems[] = { "Multiply", "Colorize", "Replace" };
		static const char *kBlendOvItems[] = { "Inherit", "Multiply", "Colorize", "Replace" };
		static const char *kRfrItems[] = { "Metal Only", "All" };
		static const char *kRfrOvItems[] = { "Inherit", "Metal Only", "All" };

		ImGui::AlignTextToFramePadding();
		ImGui::Text("Global:");
		ImGui::SameLine();
		ImGui::SetNextItemWidth(98.0f);
		if (ImGui::Combo("##CeGBlend", &gBlend, kBlendItems, 3))
		{
			RedelbeMatTex_CE_SetMeta(alphaLocked, gBlend, gRfr);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(98.0f);
		if (ImGui::Combo("##CeGRfr", &gRfr, kRfrItems, 2))
		{
			RedelbeMatTex_CE_SetMeta(alphaLocked, gBlend, gRfr);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}
		ImGui::SameLine(0.0f, 12.0f);
		bool aLock = (alphaLocked != 0);
		if (ImGui::Checkbox("Alpha Lock", &aLock))
		{
			RedelbeMatTex_CE_SetMeta(aLock ? 1 : 0, gBlend, gRfr);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}

		ImGui::AlignTextToFramePadding();
		ImGui::Text("Preset:");
		ImGui::SameLine();
		int bSel = pBlendOv + 1;
		ImGui::SetNextItemWidth(98.0f);
		if (ImGui::Combo("##CePBlend", &bSel, kBlendOvItems, 4))
		{
			RedelbeMatTex_CE_SetPreset(g_ce_preset_idx, g_ce_name_buf, bSel - 1, pRfrOv, pHasSw, pSwRgb);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}
		ImGui::SameLine();
		int rSel = pRfrOv + 1;
		ImGui::SetNextItemWidth(98.0f);
		if (ImGui::Combo("##CePRfr", &rSel, kRfrOvItems, 3))
		{
			RedelbeMatTex_CE_SetPreset(g_ce_preset_idx, g_ce_name_buf, pBlendOv, rSel - 1, pHasSw, pSwRgb);
			g_ce_dirty = true;
			if (g_ce_auto_apply && pIsCached) CeDoApplyLive();
		}
	}

	ImGui::Checkbox("Show unused mask zones", &g_ce_show_unused_zones);
	ImGui::SameLine(0.0f, 16.0f);
	ImGui::Checkbox("Apply edits to all materials", &g_ce_apply_all_mats);

	ImGui::Separator();

	static const char *kZoneNames[4] = { "c01 (R)", "c02 (K)", "c03 (G)", "c04 (B)" };
	static const ImVec4 kZoneCols[4] = {
		ImVec4(0.95f, 0.30f, 0.30f, 1.0f),
		ImVec4(0.55f, 0.55f, 0.60f, 1.0f),
		ImVec4(0.30f, 0.90f, 0.45f, 1.0f),
		ImVec4(0.35f, 0.55f, 0.98f, 1.0f)
	};
	static const char *kTgtNames[4] = { "alb", "rfr", "emi", "mm1_arr0" };

	if (ImGui::BeginChild("##CeTableWrap", ImVec2(0.0f, -60.0f), false))
	{
		if (ImGui::BeginTable("##CeRulesTbl", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY))
		{
			ImGui::TableSetupScrollFreeze(0, 1);
			ImGui::TableSetupColumn("Material", ImGuiTableColumnFlags_WidthStretch, 1.4f);
			ImGui::TableSetupColumn("Zone", ImGuiTableColumnFlags_WidthFixed, 72.0f);
			ImGui::TableSetupColumn("Map", ImGuiTableColumnFlags_WidthFixed, 76.0f);
			ImGui::TableSetupColumn("On", ImGuiTableColumnFlags_WidthFixed, 34.0f);
			ImGui::TableSetupColumn("Color (Picker / #Hex)", ImGuiTableColumnFlags_WidthStretch, 1.8f);
			ImGui::TableSetupColumn("Space / Scale", ImGuiTableColumnFlags_WidthFixed, 128.0f);
			ImGui::TableHeadersRow();

			bool triggerAuto = false;
			for (int mi = 0; mi < matCount; mi++)
			{
				char mShort[128] = {};
				uint32_t mw = 0, mh = 0, usedBits = 0, tgtBits = 0;
				int pkRfr = 0;
				if (!RedelbeMatTex_CE_GetMaterial(mi, mShort, sizeof(mShort), &mw, &mh, &usedBits, &tgtBits, &pkRfr)) continue;

				for (int z = 0; z < 4; z++)
				{
					bool zUsed = ((usedBits & (1u << z)) != 0);
					if (!zUsed && !g_ce_show_unused_zones)
					{
						bool anyRule = false;
						for (int t = 0; t < 4; t++)
						{
							if (!(tgtBits & (1u << t))) continue;
							float dummy[4]; float ds = 1.0f; int dl = 0, da = 0, dc = 0;
							if (RedelbeMatTex_CE_GetRule(g_ce_preset_idx, mi, z, t, dummy, &ds, &dl, &da, &dc) && da)
							{ anyRule = true; break; }
						}
						if (!anyRule) continue;
					}

					for (int t = 0; t < 4; t++)
					{
						if (!(tgtBits & (1u << t))) continue;
						bool isPk = (t == 1 && pkRfr != 0);
						float rgba[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
						float scale = 1.0f;
						int isLin = 0, active = 0, cachedDisk = 0;
						RedelbeMatTex_CE_GetRule(g_ce_preset_idx, mi, z, t, rgba, &scale, &isLin, &active, &cachedDisk);

						if (t > 0 && !active && !g_ce_show_unused_zones) continue;

						ImGui::PushID((mi << 8) | (z << 4) | t);
						ImGui::TableNextRow();

						ImGui::TableSetColumnIndex(0);
						ImGui::AlignTextToFramePadding();
						ImGui::TextUnformatted(mShort);
						if (!cachedDisk && active)
						{
							ImGui::SameLine();
							ImGui::TextColored(hasScratch ? ImVec4(0.45f, 0.85f, 0.98f, 1.0f) : ImVec4(0.98f, 0.72f, 0.30f, 1.0f), hasScratch ? "[L]" : "[R]");
							if (ImGui::IsItemHovered())
								ImGui::SetTooltip(hasScratch ? "Live scratch slot: applies immediately with zero restart." : "New map rule: Save + restart required to register cache slot.");
						}

						ImGui::TableSetColumnIndex(1);
						ImGui::AlignTextToFramePadding();
						ImGui::TextColored(zUsed ? kZoneCols[z] : ImVec4(0.45f, 0.45f, 0.48f, 1.0f), "%s", kZoneNames[z]);

						ImGui::TableSetColumnIndex(2);
						ImGui::AlignTextToFramePadding();
						if (isPk) ImGui::TextDisabled("%s (Pk)", kTgtNames[t]);
						else ImGui::TextUnformatted(kTgtNames[t]);

						ImGui::TableSetColumnIndex(3);
						ImGui::BeginDisabled(isPk);
						bool actB = (active != 0);
						if (ImGui::Checkbox("##on", &actB))
						{
							if (g_ce_apply_all_mats) RedelbeMatTex_CE_SetRuleAllMats(g_ce_preset_idx, z, t, actB ? 1 : 0, rgba, scale, isLin);
							else RedelbeMatTex_CE_SetRule(g_ce_preset_idx, mi, z, t, actB ? 1 : 0, rgba, scale, isLin);
							g_ce_dirty = true;
							triggerAuto = true;
						}
						ImGui::EndDisabled();

						ImGui::TableSetColumnIndex(4);
						ImGui::BeginDisabled(isPk || !actB);
						ImGui::SetNextItemWidth(-1.0f);
						ImGuiColorEditFlags cef = ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_InputRGB | ImGuiColorEditFlags_NoLabel;
						if (ImGui::ColorEdit4("##clr", rgba, cef))
						{
							if (g_ce_apply_all_mats) RedelbeMatTex_CE_SetRuleAllMats(g_ce_preset_idx, z, t, 1, rgba, scale, isLin);
							else RedelbeMatTex_CE_SetRule(g_ce_preset_idx, mi, z, t, 1, rgba, scale, isLin);
							g_ce_dirty = true;
						}
						if (ImGui::IsItemDeactivatedAfterEdit())
							triggerAuto = true;
						ImGui::EndDisabled();

						ImGui::TableSetColumnIndex(5);
						ImGui::BeginDisabled(isPk || !actB);
						if (ImGui::Button(isLin ? "Lin" : "sRGB", ImVec2(46.0f, 0.0f)))
						{
							int nl = isLin ? 0 : 1;
							if (g_ce_apply_all_mats) RedelbeMatTex_CE_SetRuleAllMats(g_ce_preset_idx, z, t, 1, rgba, scale, nl);
							else RedelbeMatTex_CE_SetRule(g_ce_preset_idx, mi, z, t, 1, rgba, scale, nl);
							g_ce_dirty = true;
							triggerAuto = true;
						}
						if (t >= 2)
						{
							ImGui::SameLine(0.0f, 4.0f);
							ImGui::SetNextItemWidth(-1.0f);
							if (ImGui::DragFloat("##sc", &scale, 0.05f, 0.0f, 16.0f, "x%.2f"))
							{
								if (g_ce_apply_all_mats) RedelbeMatTex_CE_SetRuleAllMats(g_ce_preset_idx, z, t, 1, rgba, scale, isLin);
								else RedelbeMatTex_CE_SetRule(g_ce_preset_idx, mi, z, t, 1, rgba, scale, isLin);
								g_ce_dirty = true;
							}
							if (ImGui::IsItemDeactivatedAfterEdit())
								triggerAuto = true;
						}
						ImGui::EndDisabled();

						ImGui::PopID();
					}
				}
			}
			ImGui::EndTable();
			if (triggerAuto && g_ce_auto_apply && (pIsCached || hasScratch))
				CeDoApplyLive();
		}
	}
	ImGui::EndChild();

	ImGui::Separator();
	ImGui::BeginDisabled(!pIsCached && !hasScratch);
	ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.56f, 0.36f, 1.0f));
	if (ImGui::Button("Apply Live", ImVec2(104.0f, 0.0f)))
		CeDoApplyLive();
	ImGui::PopStyleColor();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::Checkbox("Auto-Apply", &g_ce_auto_apply);
	ImGui::SameLine(0.0f, 16.0f);
	if (ImGui::Button("Save to mod.ini", ImVec2(126.0f, 0.0f)))
	{
		char msg[256] = {};
		if (RedelbeMatTex_CE_SaveIni(msg, sizeof(msg)))
			g_ce_dirty = false;
		g_ce_status = msg;
	}
	ImGui::SameLine();
	if (ImGui::Button("Export to Colors/", ImVec2(138.0f, 0.0f)))
	{
		char msg[256] = {};
		RedelbeMatTex_CE_ExportPreset(g_ce_preset_idx, msg, sizeof(msg));
		g_ce_status = msg;
	}
	if (ImGui::IsItemHovered())
		ImGui::SetTooltip("Export this preset's .g1t files to Colors/XX_Name/ for editing in Doa6G1tStudio or shipping custom/BC7 textures.");
	if (g_ce_dirty)
	{
		ImGui::SameLine(0.0f, 12.0f);
		ImGui::TextColored(ImVec4(0.98f, 0.78f, 0.30f, 1.0f), "* Unsaved");
	}
	if (!g_ce_status.empty())
	{
		ImGui::TextDisabled("%s", g_ce_status.c_str());
	}
}

static void RenderMenuWindow()
{
	ImGui::SetNextWindowSize(ImVec2(760.0f, 560.0f), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(ImVec2(28.0f, 28.0f), ImGuiCond_FirstUseEver);

	bool window_open = true;
	if (!ImGui::Begin("REDELBE++  //  DOA6 Mod Menu", &window_open))
	{
		ImGui::End();
		if (!window_open)
			extra_overlay_set_open(false);
		return;
	}
	if (!window_open)
	{
		ImGui::End();
		extra_overlay_set_open(false);
		return;
	}

	// Player selector bar + current character readout
	auto PlayerBtn = [&](int p, const char *lbl) {
		bool active = (g_ui_player == p);
		if (active)
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.21f, 0.32f, 1.0f));
		if (ImGui::Button(lbl, ImVec2(48.0f, 0.0f)))
		{
			if (g_ui_player != p)
			{
				g_ui_player = p;
				g_extra_cat_tab = 0;
				g_force_refresh = true;
			}
		}
		if (active)
			ImGui::PopStyleColor();
	};

	PlayerBtn(0, "P1");
	ImGui::SameLine();
	PlayerBtn(1, "P2");
	ImGui::SameLine();

	if (g_player_snap.has_slot)
	{
		ImGui::AlignTextToFramePadding();
		ImGui::Text("%s  |  %s", g_player_snap.chara_code.c_str(), g_player_snap.current_costume_slot.c_str());
		if (!g_player_snap.active_costume_mod.empty() && g_player_snap.active_costume_mod != "Vanilla")
		{
			ImGui::SameLine(0.0f, 0.0f);
			DrawColoredBadge((" (" + g_player_snap.active_costume_mod + ")").c_str(), ImVec4(0.40f, 0.90f, 0.55f, 1.0f));
		}
	}
	else
	{
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("P%d: No active character in CSS", g_ui_player + 1);
	}

	float rightBtnsW = 162.0f;
	float availX = ImGui::GetWindowContentRegionMax().x;
	if (availX - ImGui::GetCursorPosX() > rightBtnsW)
	{
		ImGui::SameLine(availX - rightBtnsW);
		if (ImGui::Button("Reload", ImVec2(76.0f, 0.0f)))
		{
			layer2_overlay_request_reload(g_ui_player);
			g_force_refresh = true;
		}
		ImGui::SameLine();
		if (ImGui::Button("Close", ImVec2(76.0f, 0.0f)))
		{
			ImGui::End();
			extra_overlay_set_open(false);
			return;
		}
	}

	if (layer2_is_in_battle())
	{
		ImGui::TextColored(ImVec4(0.98f, 0.72f, 0.30f, 1.0f),
			"In Battle: CSS model reloads are paused until next character/match load.");
	}

	ImGui::Separator();

	float footerReserve = g_show_footer ? 26.0f : 0.0f;
	if (ImGui::BeginChild("##TabBody", ImVec2(0.0f, -footerReserve), false))
	{
		if (ImGui::BeginTabBar("##MainTabs", ImGuiTabBarFlags_None))
		{
			if (ImGui::BeginTabItem("Character"))
			{
				g_active_tab = 0;
				RenderCharacterTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Extras"))
			{
				g_active_tab = 1;
				RenderExtrasTab();
				ImGui::EndTabItem();
			}
			{
				ImGuiTabItemFlags ceFlags = g_ce_focus_tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
				g_ce_focus_tab = false;
				if (ImGui::BeginTabItem("Color Editor", nullptr, ceFlags))
				{
					g_active_tab = 7;
					RenderColorEditorTab();
					ImGui::EndTabItem();
				}
			}
			if (ImGui::BeginTabItem("All Mods"))
			{
				g_active_tab = 2;
				RenderAllModsTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Stages"))
			{
				g_active_tab = 3;
				RenderStagesTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Physics"))
			{
				g_active_tab = 4;
				RenderPhysicsTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("HUD & Camera"))
			{
				g_active_tab = 5;
				RenderHudCameraTab();
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Settings"))
			{
				g_active_tab = 6;
				RenderSettingsTab();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
	}
	ImGui::EndChild();

	if (g_show_footer)
	{
		ImGui::Separator();
		ImGui::TextDisabled("Insert / F11: Toggle Menu  |  Catalog: %u mods  |  Dear ImGui %s",
			(unsigned)g_catalog_snap.size(), IMGUI_VERSION);
	}

	if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
		extra_overlay_set_open(false);

	ImGui::End();
}

static HRESULT STDMETHODCALLTYPE Present_Patched(IDXGISwapChain *sc, UINT SyncInterval, UINT Flags)
{
	if (sc && !g_swapchain)
	{
		g_swapchain = sc;
		EnsureWndProcHooked(sc);
	}
	camera_tool_tick(g_hwnd);
	if (g_menu_enabled && sc)
	{
		if (g_overlay_open.load() && InitImGuiResources(sc))
		{
			UINT bbIdx = 0, vpW = 0, vpH = 0;
			if (EnsureRenderTarget(sc, bbIdx, vpW, vpH) && vpW > 0 && vpH > 0)
			{
				g_last_vp_w = vpW;
				g_last_vp_h = vpH;

				RefreshSnapshotsIfNeeded();

				std::lock_guard<std::recursive_mutex> lk(g_imgui_mutex);
				if (g_imgui_inited.load())
				{
					WaitForFrame(bbIdx);
					g_cmd_alloc[bbIdx]->Reset();
					g_cmd_list->Reset(g_cmd_alloc[bbIdx], nullptr);

					ImGui_ImplDX12_NewFrame();
					ImGui_ImplWin32_NewFrame();

					ImGuiIO &io = ImGui::GetIO();
					io.MouseDrawCursor = true;
					if (io.DisplaySize.x > 0.0f && io.DisplaySize.y > 0.0f)
					{
						io.DisplayFramebufferScale = ImVec2(
							(float)vpW / io.DisplaySize.x,
							(float)vpH / io.DisplaySize.y);
					}

					ImGui::NewFrame();
					RenderMenuWindow();
					ImGui::Render();

					g_wants_keyboard.store(io.WantCaptureKeyboard || io.WantTextInput);
					g_wants_mouse.store(io.WantCaptureMouse);

					D3D12_RESOURCE_BARRIER barrier{};
					barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
					barrier.Transition.pResource = g_backbuffers[bbIdx];
					barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
					barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
					barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
					g_cmd_list->ResourceBarrier(1, &barrier);

					g_cmd_list->OMSetRenderTargets(1, &g_rtv_handles[bbIdx], FALSE, nullptr);
					ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), g_cmd_list);

					barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
					barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
					g_cmd_list->ResourceBarrier(1, &barrier);

					if (SUCCEEDED(g_cmd_list->Close()))
					{
						ID3D12CommandList *lists[] = { g_cmd_list };
						g_cmd_queue->ExecuteCommandLists(1, lists);
						ImGui_ImplDX12_SignalPendingUploads(g_cmd_queue);
						g_cmd_queue->Signal(g_fence, ++g_fence_val);
						g_frame_fence[bbIdx] = g_fence_val;
					}
				}
			}
		}
		else
		{
			g_wants_keyboard.store(false);
			g_wants_mouse.store(false);
		}
	}
	return g_orig_present(sc, SyncInterval, Flags);
}

static HRESULT STDMETHODCALLTYPE ResizeBuffers_Patched(
	IDXGISwapChain *sc, UINT BufferCount, UINT Width, UINT Height, DXGI_FORMAT NewFormat, UINT SwapChainFlags)
{
	std::lock_guard<std::recursive_mutex> lk(g_imgui_mutex);
	WaitForGpu();
	ReleaseBackBuffers();
	memset(g_frame_fence, 0, sizeof(g_frame_fence));
	return g_orig_resize_buffers(sc, BufferCount, Width, Height, NewFormat, SwapChainFlags);
}

static void HookSwapChainVtable(IDXGISwapChain *sc, IUnknown *pDevice)
{
	if (!sc)
		return;
	if (pDevice && !g_cmd_queue)
	{
		ID3D12CommandQueue *q = nullptr;
		if (SUCCEEDED(pDevice->QueryInterface(kIID_ID3D12CommandQueue, (void **)&q)) && q)
		{
			g_cmd_queue = q;
			DPRINTF("extra_overlay: captured ID3D12CommandQueue=%p.\n", g_cmd_queue);
		}
	}
	std::lock_guard<std::mutex> lk(g_hook_mutex);
	if (g_hooked_swapchain)
		return;
	void **vtbl = *(void ***)sc;
	if (!vtbl)
		return;

	bool ok1 = PatchUtils::Hook(vtbl[8], (void **)&g_orig_present, (void *)Present_Patched);
	bool ok2 = PatchUtils::Hook(vtbl[13], (void **)&g_orig_resize_buffers, (void *)ResizeBuffers_Patched);
	if (ok1 && ok2)
	{
		g_hooked_swapchain = true;
		g_swapchain = sc;
		EnsureWndProcHooked(sc);
		DPRINTF("extra_overlay: hooked DX12 IDXGISwapChain Present=%p ResizeBuffers=%p.\n", vtbl[8], vtbl[13]);
	}
	else
	{
		DPRINTF("extra_overlay: failed hooking IDXGISwapChain (ok1=%d ok2=%d).\n", (int)ok1, (int)ok2);
	}
}

static HRESULT STDMETHODCALLTYPE CreateSwapChain_Patched(
	IDXGIFactory *fac, IUnknown *pDevice, DXGI_SWAP_CHAIN_DESC *pDesc, IDXGISwapChain **ppSwapChain)
{
	HRESULT hr = g_orig_create_swapchain(fac, pDevice, pDesc, ppSwapChain);
	if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain)
		HookSwapChainVtable(*ppSwapChain, pDevice);
	return hr;
}

static HRESULT STDMETHODCALLTYPE CreateSwapChainForHwnd_Patched(
	IDXGIFactory2 *fac, IUnknown *pDevice, HWND hWnd, const DXGI_SWAP_CHAIN_DESC1 *pDesc,
	const DXGI_SWAP_CHAIN_FULLSCREEN_DESC *pFullscreenDesc, IDXGIOutput *pRestrictToOutput, IDXGISwapChain1 **ppSwapChain)
{
	HRESULT hr = g_orig_create_swapchain_hwnd(fac, pDevice, hWnd, pDesc, pFullscreenDesc, pRestrictToOutput, ppSwapChain);
	if (SUCCEEDED(hr) && ppSwapChain && *ppSwapChain)
		HookSwapChainVtable(*ppSwapChain, pDevice);
	return hr;
}

static void HookFactoryVtables(IUnknown *unkFac)
{
	if (!unkFac)
		return;
	IDXGIFactory *fac = nullptr;
	if (SUCCEEDED(unkFac->QueryInterface(kIID_IDXGIFactory, (void **)&fac)) && fac)
	{
		std::lock_guard<std::mutex> lk(g_hook_mutex);
		if (!g_hooked_factory)
		{
			void **vtbl = *(void ***)fac;
			if (vtbl && PatchUtils::Hook(vtbl[10], (void **)&g_orig_create_swapchain, (void *)CreateSwapChain_Patched))
			{
				g_hooked_factory = true;
				DPRINTF("extra_overlay: hooked IDXGIFactory::CreateSwapChain.\n");
			}
		}
		fac->Release();
	}
	IDXGIFactory2 *fac2 = nullptr;
	if (SUCCEEDED(unkFac->QueryInterface(kIID_IDXGIFactory2, (void **)&fac2)) && fac2)
	{
		std::lock_guard<std::mutex> lk(g_hook_mutex);
		if (!g_hooked_factory2)
		{
			void **vtbl2 = *(void ***)fac2;
			if (vtbl2 && PatchUtils::Hook(vtbl2[15], (void **)&g_orig_create_swapchain_hwnd, (void *)CreateSwapChainForHwnd_Patched))
			{
				g_hooked_factory2 = true;
				DPRINTF("extra_overlay: hooked IDXGIFactory2::CreateSwapChainForHwnd.\n");
			}
		}
		fac2->Release();
	}
}

static HRESULT WINAPI CreateDXGIFactory_Patched(REFIID riid, void **ppFactory)
{
	HRESULT hr = g_orig_create_dxgi_factory(riid, ppFactory);
	if (SUCCEEDED(hr) && ppFactory && *ppFactory)
		HookFactoryVtables((IUnknown *)*ppFactory);
	return hr;
}

static HRESULT WINAPI CreateDXGIFactory1_Patched(REFIID riid, void **ppFactory)
{
	HRESULT hr = g_orig_create_dxgi_factory1(riid, ppFactory);
	if (SUCCEEDED(hr) && ppFactory && *ppFactory)
		HookFactoryVtables((IUnknown *)*ppFactory);
	return hr;
}

static HRESULT WINAPI CreateDXGIFactory2_Patched(UINT Flags, REFIID riid, void **ppFactory)
{
	HRESULT hr = g_orig_create_dxgi_factory2(Flags, riid, ppFactory);
	if (SUCCEEDED(hr) && ppFactory && *ppFactory)
		HookFactoryVtables((IUnknown *)*ppFactory);
	return hr;
}

} // namespace

void extra_overlay_init(bool enable_menu)
{
	camera_tool_init();
	physics_uncensor_init();
	g_menu_enabled = enable_menu;
	if (!enable_menu)
		return;

	bool hookedAny = false;
	if (HMODULE dxgi = GetModuleHandleA("dxgi.dll"))
	{
		if (void *f0 = (void *)GetProcAddress(dxgi, "CreateDXGIFactory"))
		{
			if (PatchUtils::Hook(f0, (void **)&g_orig_create_dxgi_factory, (void *)CreateDXGIFactory_Patched))
			{
				hookedAny = true;
				DPRINTF("extra_overlay: hooked dxgi.dll!CreateDXGIFactory.\n");
			}
		}
		if (void *f2 = (void *)GetProcAddress(dxgi, "CreateDXGIFactory2"))
		{
			if (PatchUtils::Hook(f2, (void **)&g_orig_create_dxgi_factory2, (void *)CreateDXGIFactory2_Patched))
			{
				hookedAny = true;
				DPRINTF("extra_overlay: hooked dxgi.dll!CreateDXGIFactory2.\n");
			}
		}
	}
	if (HMODULE sl = GetModuleHandleA("sl.interposer.dll"))
	{
		if (void *f1 = (void *)GetProcAddress(sl, "CreateDXGIFactory1"))
		{
			if (PatchUtils::Hook(f1, (void **)&g_orig_create_dxgi_factory1, (void *)CreateDXGIFactory1_Patched))
			{
				hookedAny = true;
				DPRINTF("extra_overlay: hooked sl.interposer.dll!CreateDXGIFactory1.\n");
			}
		}
	}
	if (!hookedAny)
	{
		DPRINTF("extra_overlay: WARNING - could not hook any DXGI/Streamline factory export.\n");
	}
}

bool extra_overlay_is_open()
{
	return g_menu_enabled && g_overlay_open.load();
}

void extra_overlay_set_open(bool open)
{
	if (!g_menu_enabled)
		open = false;
	if (open && !g_overlay_open.load())
	{
		layer2_refresh_enabled_mods_ini();
		int activeP = layer2_get_active_player_index();
		if (activeP == 0 || activeP == 1)
			g_ui_player = activeP;
		g_force_refresh = true;
	}
	if (!open)
	{
		g_wants_keyboard.store(false);
		g_wants_mouse.store(false);
	}
	g_overlay_open.store(open);
}

void extra_overlay_toggle()
{
	extra_overlay_set_open(!extra_overlay_is_open());
}

bool extra_overlay_wants_keyboard()
{
	return extra_overlay_is_open() && g_wants_keyboard.load();
}

bool extra_overlay_wants_mouse()
{
	return extra_overlay_is_open() && g_wants_mouse.load();
}
