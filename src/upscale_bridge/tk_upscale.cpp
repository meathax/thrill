/*
 * tk_upscale.cpp — see tk_upscale.h. Built with Visual C++ by
 * tools/upscale/build_bridge.py; the game itself never compiles this file.
 */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cfloat>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_d3d.h>
#include <ffx_api.h>
#include <ffx_api_loader.h>
#include <ffx_upscale.h>
#include <dx12/ffx_api_dx12.h>

#include "tk_upscale.h"

using Microsoft::WRL::ComPtr;

namespace {
constexpr char kProject[] = "7e1f0b52-6d0c-4c57-9a7e-2f6b1d54c8a3";      /* names this game to NGX; must stay the same */
constexpr char kEngine[] = "1.0";
constexpr int kTurns = 4;                    /* command lists under way at once */
std::mutex g_mu;                             /* neither NGX nor the FidelityFX loader likes two threads */

void say(char *to, const char *fmt, ...) { va_list a; va_start(a, fmt); std::vsnprintf(to, TK_UP_TEXT, fmt, a); va_end(a); }
bool is_file(const std::wstring &p) { const DWORD a = GetFileAttributesW(p.c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
std::wstring folder(const wchar_t *dir) { wchar_t w[2048]; const DWORD n = GetFullPathNameW(dir && *dir ? dir : L".", 2048, w, nullptr); std::wstring s = n && n < 2048 ? w : L"."; while (s.size() > 3 && s.back() == L'\\') s.pop_back(); return s; }
std::wstring notes() { wchar_t w[MAX_PATH + 2] = L""; const DWORD n = GetTempPathW(MAX_PATH + 1, w); return n ? w : L"."; }

void NVSDK_CONV quiet(const char *, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {}
/* What NGX has to know before it does anything: where nvngx_dlss.dll is, and that it writes no logs. */
struct Common {
    std::wstring dir; const wchar_t *path[1]; NVSDK_NGX_FeatureCommonInfo info{};
    explicit Common(const std::wstring &d) : dir(d) {
        path[0] = dir.c_str(); info.PathListInfo.Path = path; info.PathListInfo.Length = 1;
        info.LoggingInfo.LoggingCallback = quiet; info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF; info.LoggingInfo.DisableOtherLoggingSinks = true;
    }
};

struct Ffx { ffxFunctions f{}; bool ok = false; DWORD e = 0; };
/* The loader looks for the upscaler by its bare name: it is already in memory then. Neither is ever let go. */
Ffx &ffx(const std::wstring &dir) {
    static Ffx x;
    if (x.ok) return x;
    const std::wstring up = dir + L"\\amd_fidelityfx_upscaler_dx12.dll", door = dir + L"\\amd_fidelityfx_loader_dx12.dll";
    if (!LoadLibraryExW(up.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) { x.e = GetLastError(); return x; }
    const HMODULE m = LoadLibraryExW(door.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!m) { x.e = GetLastError(); return x; }
    ffxLoadFunctions(&x.f, m);
    x.ok = x.f.CreateContext && x.f.DestroyContext && x.f.Query && x.f.Dispatch;
    return x;
}

void why_not(const NVSDK_NGX_FeatureRequirement &q, char *why) {
    const unsigned s = (unsigned)q.FeatureSupported;
    if (s & NVSDK_NGX_FeatureSupportResult_AdapterUnsupported) say(why, "Needs an NVIDIA GeForce RTX card.");
    else if (s & NVSDK_NGX_FeatureSupportResult_DriverVersionUnsupported) say(why, "Needs a newer NVIDIA driver.");
    else if (s & NVSDK_NGX_FeatureSupportResult_OSVersionBelowMinimumSupported) say(why, "Needs a newer version of Windows.");
    else say(why, "This card or its driver does not offer DLSS.");
}
bool dlss_fits(IDXGIAdapter1 *card, const std::wstring &dir, char *why) {
    DXGI_ADAPTER_DESC1 d{}; card->GetDesc1(&d);
    if (d.VendorId != 0x10DE) { say(why, "Needs an NVIDIA GeForce RTX card."); return false; }
    const Common c(dir); const std::wstring at = notes();
    NVSDK_NGX_FeatureDiscoveryInfo i{};
    i.SDKVersion = NVSDK_NGX_Version_API; i.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    i.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    i.Identifier.v.ProjectDesc = {kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngine};
    i.ApplicationDataPath = at.c_str(); i.FeatureInfo = &c.info;
    NVSDK_NGX_FeatureRequirement q{};
    const NVSDK_NGX_Result e = NVSDK_NGX_D3D12_GetFeatureRequirements(card, &i, &q);
    if (NVSDK_NGX_FAILED(e)) {
        if (e == NVSDK_NGX_Result_FAIL_FeatureNotSupported) say(why, "Needs an NVIDIA GeForce RTX card."); else say(why, "The NVIDIA driver did not answer (%08X). A newer one may help.", (unsigned)e);
        return false;
    }
    if (q.FeatureSupported != NVSDK_NGX_FeatureSupportResult_Supported) { why_not(q, why); return false; }
    return true;
}
} // namespace

struct TkUp {
    TkUpMake make{};
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> alloc[kTurns];
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence, own;          /* own: which turns the card has finished */
    HANDLE ev = nullptr;
    uint64_t turn = 0;
    ComPtr<ID3D12Resource> pic[TK_UP_PICTURES];
    bool ngx = false; NVSDK_NGX_Parameter *par = nullptr; NVSDK_NGX_Handle *dlss = nullptr;
    ffxContext fsr = nullptr; ffxFunctions f{};

    bool begin() {
        const uint64_t n = ++turn;
        if (n > kTurns && own->GetCompletedValue() < n - kTurns) {
            if (FAILED(own->SetEventOnCompletion(n - kTurns, ev)) || WaitForSingleObject(ev, 2000) != WAIT_OBJECT_0) { --turn; return false; }
        }
        ID3D12CommandAllocator *a = alloc[n % kTurns].Get();
        if (FAILED(a->Reset()) || FAILED(list->Reset(a, nullptr))) { --turn; return false; }
        return true;
    }
    bool idle() {
        const uint64_t n = turn;
        if (!own || own->GetCompletedValue() >= n) return true;
        return SUCCEEDED(own->SetEventOnCompletion(n, ev)) && WaitForSingleObject(ev, 4000) == WAIT_OBJECT_0;
    }
    ~TkUp() {
        const bool quietly = idle();
        if (!quietly) { for (auto &p : pic) p.Detach(); list.Detach(); queue.Detach(); }      /* a card that hangs: better to leak than to pull it away */
        if (quietly) {
            if (fsr) f.DestroyContext(&fsr, nullptr);
            if (dlss) NVSDK_NGX_D3D12_ReleaseFeature(dlss);
            if (par) NVSDK_NGX_D3D12_DestroyParameters(par);
            if (ngx) NVSDK_NGX_D3D12_Shutdown1(dev.Get());
        }
        if (ev) CloseHandle(ev);
    }
};

namespace {
void turn_to(TkUp &u, bool work) {
    D3D12_RESOURCE_BARRIER b[TK_UP_PICTURES] = {};
    for (int i = 0; i < TK_UP_PICTURES; ++i) {
        const D3D12_RESOURCE_STATES in = i == TK_UP_OUT ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        b[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b[i].Transition.pResource = u.pic[i].Get(); b[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b[i].Transition.StateBefore = work ? D3D12_RESOURCE_STATE_COMMON : in; b[i].Transition.StateAfter = work ? in : D3D12_RESOURCE_STATE_COMMON;
    }
    u.list->ResourceBarrier(TK_UP_PICTURES, b);
}
bool send(TkUp &u) {
    if (FAILED(u.list->Close())) return false;
    ID3D12CommandList *l[] = {u.list.Get()};
    u.queue->ExecuteCommandLists(1, l);
    return SUCCEEDED(u.queue->Signal(u.own.Get(), u.turn));
}

bool make_dlss(TkUp &u, const std::wstring &dir, char *name, char *why) {
    if (!is_file(dir + L"\\nvngx_dlss.dll")) { say(why, "nvngx_dlss.dll is missing."); return false; }
    const Common c(dir); const std::wstring at = notes();
    NVSDK_NGX_Result e = NVSDK_NGX_D3D12_Init_with_ProjectID(kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngine, at.c_str(), u.dev.Get(), &c.info);
    if (NVSDK_NGX_FAILED(e)) { say(why, e == NVSDK_NGX_Result_FAIL_FeatureNotSupported ? "Needs an NVIDIA GeForce RTX card." : "DLSS did not start (%08X).", (unsigned)e); return false; }
    u.ngx = true;
    e = NVSDK_NGX_D3D12_GetCapabilityParameters(&u.par);
    int there = 0, stale = 0;
    if (NVSDK_NGX_SUCCEED(e)) { u.par->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &stale); u.par->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &there); }
    if (!there) { say(why, stale ? "Needs a newer NVIDIA driver." : "This card or its driver does not offer DLSS."); return false; }
    static const NVSDK_NGX_PerfQuality_Value q[] = {NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_UltraPerformance};
    NVSDK_NGX_DLSS_Create_Params p{};
    p.Feature.InWidth = (unsigned)u.make.in_w; p.Feature.InHeight = (unsigned)u.make.in_h; p.Feature.InTargetWidth = (unsigned)u.make.out_w; p.Feature.InTargetHeight = (unsigned)u.make.out_h;
    p.Feature.InPerfQualityValue = q[u.make.quality];
    p.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    if (!u.begin()) { say(why, "Direct3D 12 did not answer."); return false; }
    e = NGX_D3D12_CREATE_DLSS_EXT(u.list.Get(), 1, 1, &u.dlss, u.par, &p);
    const bool sent = send(u);
    if (!sent) --u.turn;
    if (NVSDK_NGX_FAILED(e) || !sent) { say(why, "DLSS did not start at this size (%08X).", (unsigned)e); return false; }
    u.idle();
    DWORD none = 0; const std::wstring file = dir + L"\\nvngx_dlss.dll"; const DWORD n = GetFileVersionInfoSizeW(file.c_str(), &none);
    std::string raw(n, 0); VS_FIXEDFILEINFO *v = nullptr; UINT len = 0;
    if (n && GetFileVersionInfoW(file.c_str(), 0, n, raw.data()) && VerQueryValueW(raw.data(), L"\\", (void **)&v, &len) && v) std::snprintf(name, 64, "%s %u.%u.%u", u.make.quality == TK_UP_NATIVE ? "DLAA" : "DLSS", HIWORD(v->dwFileVersionMS), LOWORD(v->dwFileVersionMS), HIWORD(v->dwFileVersionLS));
    else std::snprintf(name, 64, u.make.quality == TK_UP_NATIVE ? "DLAA" : "DLSS");
    return true;
}
bool make_fsr(TkUp &u, const std::wstring &dir, char *name, char *why) {
    Ffx &x = ffx(dir);
    if (!x.ok) {
        if (!is_file(dir + L"\\amd_fidelityfx_upscaler_dx12.dll")) say(why, "The FSR files are missing.");
        else if (x.e == ERROR_MOD_NOT_FOUND) say(why, "Needs the Microsoft Visual C++ Redistributable (x64).");
        else say(why, "The FSR files cannot be loaded (%lu).", x.e);
        return false;
    }
    u.f = x.f;
    ffxCreateContextDescUpscale d{}; ffxCreateBackendDX12Desc b{}; ffxCreateContextDescUpscaleVersion v{};
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE; d.header.pNext = &b.header;
    b.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12; b.device = u.dev.Get(); b.header.pNext = &v.header;
    v.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION; v.version = FFX_UPSCALER_VERSION;
    d.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_DEPTH_INFINITE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
    d.maxRenderSize = {(uint32_t)u.make.in_w, (uint32_t)u.make.in_h}; d.maxUpscaleSize = {(uint32_t)u.make.out_w, (uint32_t)u.make.out_h};
    const ffxReturnCode_t e = u.f.CreateContext(&u.fsr, &d.header, nullptr);
    if (e != FFX_API_RETURN_OK) { u.fsr = nullptr; say(why, "FSR did not start on this card (%u).", (unsigned)e); return false; }
    ffxQueryGetProviderVersion q{}; q.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    const char *is = u.f.Query(&u.fsr, &q.header) == FFX_API_RETURN_OK ? q.versionName : nullptr;
    std::snprintf(name, 64, "FSR %s", is ? is : "");
    return true;
}
} // namespace

#define DOOR extern "C" __declspec(dllexport)

DOOR int32_t tk_up_abi(void) { return TK_UP_ABI; }

DOOR void tk_up_probe(const wchar_t *dir_, TkUpProbe *out) {
    std::lock_guard<std::mutex> l(g_mu);
    *out = {};
    const std::wstring dir = folder(dir_);
    ComPtr<IDXGIFactory4> fac;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fac)))) { say(out->dlss_why, "Direct3D 12 is not available."); say(out->fsr_why, "Direct3D 12 is not available."); return; }
    const bool nv = is_file(dir + L"\\nvngx_dlss.dll"), amd = is_file(dir + L"\\amd_fidelityfx_upscaler_dx12.dll") && is_file(dir + L"\\amd_fidelityfx_loader_dx12.dll");
    say(out->dlss_why, nv ? "Needs an NVIDIA GeForce RTX card." : "nvngx_dlss.dll is missing."); say(out->fsr_why, amd ? "Needs a card with Direct3D 12." : "The FSR files are missing.");
    ComPtr<IDXGIAdapter1> card;
    for (UINT i = 0; fac->EnumAdapters1(i, card.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d{}; card->GetDesc1(&d);
        if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        if (amd && !out->fsr && SUCCEEDED(D3D12CreateDevice(card.Get(), D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), nullptr))) out->fsr = 1;
        if (nv && !out->dlss && d.VendorId == 0x10DE) out->dlss = dlss_fits(card.Get(), dir, out->dlss_why);
    }
    if (out->dlss) out->dlss_why[0] = 0;
    if (out->fsr) out->fsr_why[0] = 0;
}

DOOR TkUp *tk_up_open(const wchar_t *dir_, const TkUpMake *make, TkUpShared *out, char why[TK_UP_TEXT]) {
    std::lock_guard<std::mutex> l(g_mu);
    *out = {}; why[0] = 0;
    if (make->quality < 0 || make->quality > TK_UP_ULTRA_PERFORMANCE || make->in_w < 32 || make->in_h < 32 || make->out_w < make->in_w || make->out_h < make->in_h) { say(why, "This size is not possible."); return nullptr; }
    const std::wstring dir = folder(dir_);
    ComPtr<IDXGIFactory4> fac; ComPtr<IDXGIAdapter1> card;
    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&fac)))) { say(why, "Direct3D 12 is not available."); return nullptr; }
    LUID id{}; std::memcpy(&id, make->luid, sizeof id);
    if (make->has_luid ? FAILED(fac->EnumAdapterByLuid(id, IID_PPV_ARGS(&card))) : FAILED(fac->EnumAdapters1(0, &card))) { say(why, "The card OpenGL draws with was not found."); return nullptr; }
    TkUp *u = new TkUp; u->make = *make;
    const auto no = [&](const char *t) { if (t) say(why, "%s", t); for (void *&h : out->picture) if (h) { CloseHandle(h); h = nullptr; } if (out->fence) { CloseHandle(out->fence); out->fence = nullptr; } delete u; return (TkUp *)nullptr; };
    if (FAILED(D3D12CreateDevice(card.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&u->dev)))) return no("Direct3D 12 is not available on this card.");
    D3D12_COMMAND_QUEUE_DESC qd{}; qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    bool ok = SUCCEEDED(u->dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&u->queue)));
    for (auto &a : u->alloc) ok = ok && SUCCEEDED(u->dev->CreateCommandAllocator(qd.Type, IID_PPV_ARGS(&a)));
    ok = ok && SUCCEEDED(u->dev->CreateCommandList(0, qd.Type, u->alloc[0].Get(), nullptr, IID_PPV_ARGS(&u->list))) && SUCCEEDED(u->list->Close());
    ok = ok && SUCCEEDED(u->dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&u->fence))) && SUCCEEDED(u->dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&u->own)));
    ok = ok && (u->ev = CreateEventW(nullptr, FALSE, FALSE, nullptr)) != nullptr;
    if (!ok) return no("Direct3D 12 did not start.");
    static const DXGI_FORMAT fmt[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT};
    for (int i = 0; i < TK_UP_PICTURES; ++i) {
        const bool o = i == TK_UP_OUT;
        D3D12_HEAP_PROPERTIES hp{}; hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D; d.Width = (UINT64)(o ? make->out_w : make->in_w); d.Height = (UINT)(o ? make->out_h : make->in_h);
        d.DepthOrArraySize = d.MipLevels = 1; d.Format = fmt[i]; d.SampleDesc.Count = 1;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | (o ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE);
        if (FAILED(u->dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &d, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&u->pic[i])))) return no("Out of video memory.");
        out->bytes[i] = u->dev->GetResourceAllocationInfo(0, 1, &d).SizeInBytes;
        if (FAILED(u->dev->CreateSharedHandle(u->pic[i].Get(), nullptr, GENERIC_ALL, nullptr, &out->picture[i]))) return no("The card cannot share pictures with OpenGL.");
    }
    if (FAILED(u->dev->CreateSharedHandle(u->fence.Get(), nullptr, GENERIC_ALL, nullptr, &out->fence))) return no("The card cannot share pictures with OpenGL.");
    if (!(make->kind == TK_UP_DLSS ? make_dlss(*u, dir, out->name, why) : make_fsr(*u, dir, out->name, why))) return no(nullptr);
    return u;
}

DOOR int32_t tk_up_run(TkUp *u, const TkUpFrame *t) {
    std::lock_guard<std::mutex> l(g_mu);
    if (!u || FAILED(u->dev->GetDeviceRemovedReason()) || !u->begin()) return 0;
    turn_to(*u, true);
    bool ok;
    if (u->dlss) {
        NVSDK_NGX_D3D12_DLSS_Eval_Params p{};
        p.Feature.pInColor = u->pic[TK_UP_COLOUR].Get(); p.Feature.pInOutput = u->pic[TK_UP_OUT].Get(); p.pInDepth = u->pic[TK_UP_DEPTH].Get(); p.pInMotionVectors = u->pic[TK_UP_MOTION].Get();
        p.InJitterOffsetX = t->jitter_x; p.InJitterOffsetY = t->jitter_y; p.InRenderSubrectDimensions = {(unsigned)u->make.in_w, (unsigned)u->make.in_h};
        p.InReset = t->reset; p.InMVScaleX = p.InMVScaleY = 1; p.InPreExposure = p.InExposureScale = 1; p.InFrameTimeDeltaInMsec = t->dt_ms;
        ok = NVSDK_NGX_SUCCEED(NGX_D3D12_EVALUATE_DLSS_EXT(u->list.Get(), u->dlss, u->par, &p));
    } else {
        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE; d.commandList = u->list.Get();
        d.color = ffxApiGetResourceDX12(u->pic[TK_UP_COLOUR].Get()); d.depth = ffxApiGetResourceDX12(u->pic[TK_UP_DEPTH].Get()); d.motionVectors = ffxApiGetResourceDX12(u->pic[TK_UP_MOTION].Get());
        d.output = ffxApiGetResourceDX12(u->pic[TK_UP_OUT].Get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.jitterOffset = {t->jitter_x, t->jitter_y}; d.motionVectorScale = {1, 1};
        d.renderSize = {(uint32_t)u->make.in_w, (uint32_t)u->make.in_h}; d.upscaleSize = {(uint32_t)u->make.out_w, (uint32_t)u->make.out_h};
        d.frameTimeDelta = t->dt_ms; d.preExposure = 1; d.reset = t->reset != 0; d.cameraNear = FLT_MAX; d.cameraFar = TK_UP_NEAR; d.cameraFovAngleVertical = t->fov_y; d.viewSpaceToMetersFactor = 1;
        ok = u->f.Dispatch(&u->fsr, &d.header) == FFX_API_RETURN_OK;
    }
    turn_to(*u, false);
    if (!ok) { u->list->Close(); u->queue->Signal(u->own.Get(), u->turn); return 0; }
    if (FAILED(u->queue->Wait(u->fence.Get(), t->ready))) { u->list->Close(); u->queue->Signal(u->own.Get(), u->turn); return 0; }
    if (!send(*u)) { u->queue->Signal(u->own.Get(), u->turn); return 0; }
    return SUCCEEDED(u->queue->Signal(u->fence.Get(), t->done));
}

DOOR void tk_up_close(TkUp *u) { std::lock_guard<std::mutex> l(g_mu); delete u; }

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
