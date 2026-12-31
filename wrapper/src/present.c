/* Shows the game's 640x480 picture (screen.c) scaled into our window with Direct3D 11, or GDI.

   A thread of ours looks at the picture every few ms and shows it when it changed, scaled to the window's client area keeping
   4:3 (black bars). Settings, LionKingActivityCenter.ini [Display]: Filter = sharp (default: square pixels, only the borders
   between them blended) | smooth | nearest; IntegerScale = 1: whole multiples only; Renderer = gpu | gdi. */
#define COBJMACROS
#include "common.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <stdlib.h>
#include <string.h>

enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_NEAREST };

static struct {
    int filter;
    BOOL integer_scale;
    BOOL gpu;
} cfg = { FILTER_SHARP, FALSE, TRUE };

static HWND g_hwnd;
static DWORD *g_frame;               /* our copy of the picture, GAME_W x GAME_H BGRA (present thread only) */
static HANDLE g_wake;
static volatile LONG g_dirty, g_updates, g_presents;

void present_config(void)
{
    char buf[32];
    setting_str("Display", "Filter", "sharp", buf, sizeof buf);
    cfg.filter = !lstrcmpiA(buf, "smooth") ? FILTER_SMOOTH : !lstrcmpiA(buf, "nearest") ? FILTER_NEAREST : FILTER_SHARP;
    cfg.integer_scale = setting_int("Display", "IntegerScale", 0) != 0;
    setting_str("Display", "Renderer", "gpu", buf, sizeof buf);
    cfg.gpu = lstrcmpiA(buf, "gdi") != 0;
    log_line("display: filter %s, integer scale %d, %s",
             cfg.filter == FILTER_SMOOTH ? "smooth" : cfg.filter == FILTER_NEAREST ? "nearest" : "sharp",
             cfg.integer_scale, cfg.gpu ? "Direct3D 11" : "GDI");
}

/* The picture's rectangle in a client area of w x h: as large as fits, 4:3, centred. */
static RECT fit(int aw, int ah)
{
    int w, h, k = min(aw / GAME_W, ah / GAME_H);
    if (cfg.integer_scale && k >= 1) {
        w = GAME_W * k;
        h = GAME_H * k;
    } else if (aw * 3 > ah * 4) {
        h = ah;
        w = ah * 4 / 3;
    } else {
        w = aw;
        h = aw * 3 / 4;
    }
    RECT r = { (aw - w) / 2, (ah - h) / 2, (aw - w) / 2 + w, (ah - h) / 2 + h };
    return r;
}

void present_dest(HWND hwnd, RECT *r)
{
    RECT c;
    GetClientRect(hwnd, &c);
    *r = fit(c.right, c.bottom);
}

/* ---- Direct3D 11 ---- */

static const char shader_src[] =
    "cbuffer c : register(b0) { float2 tex_size; float2 scale; int filter; int3 pad; };\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp_linear : register(s0);\n"
    "SamplerState smp_point : register(s1);\n"
    "struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "V vs(uint id : SV_VertexID) {\n"
    "    V o; float2 t = float2(id & 1, id >> 1);\n"
    "    o.pos = float4(t.x * 2 - 1, 1 - t.y * 2, 0, 1); o.uv = t; return o;\n"
    "}\n"
    /* sharp bilinear: each texel stays a flat square, only the border pixels between texels are blended */
    "float4 ps(V i) : SV_Target {\n"
    "    if (filter == 1) return float4(tex.Sample(smp_linear, i.uv).rgb, 1);\n"
    "    if (filter == 2) return float4(tex.Sample(smp_point, i.uv).rgb, 1);\n"
    "    float2 texel = i.uv * tex_size;\n"
    "    float2 d = frac(texel) - 0.5;\n"
    "    float2 range = 0.5 - 0.5 / scale;\n"
    "    float2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    return float4(tex.Sample(smp_linear, (floor(texel) + f) / tex_size).rgb, 1);\n"
    "}\n";

typedef struct { float tex_w, tex_h, scale_x, scale_y; int filter, pad[3]; } Consts;

static struct {
    BOOL failed;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swap;
    ID3D11RenderTargetView *rtv;
    int swap_w, swap_h;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11SamplerState *smp[2];
    ID3D11Buffer *cbuf;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
} gpu;

static ID3DBlob *compile(pD3DCompile fn, const char *entry, const char *profile)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = fn(shader_src, sizeof shader_src - 1, "present.hlsl", NULL, NULL, entry, profile,
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) log_line("GPU: shader %s does not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
    if (err) ID3D10Blob_Release(err);
    return SUCCEEDED(hr) ? code : NULL;
}

static BOOL gpu_setup(void)
{
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 }, got;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   ARRAYSIZE(levels), D3D11_SDK_VERSION, &gpu.dev, &got, &gpu.ctx);
    if (FAILED(hr)) {
        log_line("GPU: no Direct3D 11 device (0x%08lx)", (unsigned long)hr);
        return FALSE;
    }
    IDXGIDevice *dxdev = NULL;
    IDXGIAdapter *adapter = NULL;
    DXGI_ADAPTER_DESC ad = { 0 };
    if (SUCCEEDED(ID3D11Device_QueryInterface(gpu.dev, &IID_IDXGIDevice, (void **)&dxdev)) &&
        SUCCEEDED(IDXGIDevice_GetAdapter(dxdev, &adapter))) {
        IDXGIAdapter_GetDesc(adapter, &ad);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&gpu.factory);
    }
    if (adapter) IDXGIAdapter_Release(adapter);
    if (dxdev) IDXGIDevice_Release(dxdev);
    if (!gpu.factory) return FALSE;

    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    pD3DCompile fn = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    if (!fn) {
        log_line("GPU: d3dcompiler_47.dll not available");
        return FALSE;
    }
    ID3DBlob *vs = compile(fn, "vs", "vs_4_0"), *ps = compile(fn, "ps", "ps_4_0");
    BOOL ok = vs && ps &&
              SUCCEEDED(ID3D11Device_CreateVertexShader(gpu.dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &gpu.vs)) &&
              SUCCEEDED(ID3D11Device_CreatePixelShader(gpu.dev, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &gpu.ps));
    if (vs) ID3D10Blob_Release(vs);
    if (ps) ID3D10Blob_Release(ps);
    if (!ok) return FALSE;

    for (int i = 0; i < 2; i++) {
        D3D11_SAMPLER_DESC sd = { i ? D3D11_FILTER_MIN_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP,
                                  D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, { 0 }, 0, D3D11_FLOAT32_MAX };
        if (FAILED(ID3D11Device_CreateSamplerState(gpu.dev, &sd, &gpu.smp[i]))) return FALSE;
    }
    D3D11_BUFFER_DESC bd = { sizeof(Consts), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
    if (FAILED(ID3D11Device_CreateBuffer(gpu.dev, &bd, NULL, &gpu.cbuf))) return FALSE;
    D3D11_TEXTURE2D_DESC td = { GAME_W, GAME_H, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
    if (FAILED(ID3D11Device_CreateTexture2D(gpu.dev, &td, NULL, &gpu.tex)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(gpu.dev, (ID3D11Resource *)gpu.tex, NULL, &gpu.srv)))
        return FALSE;
    log_line("GPU: %ls, feature level %x", ad.Description, got);
    return TRUE;
}

static BOOL gpu_ready(void)
{
    if (gpu.ps && gpu.srv) return TRUE;
    if (gpu.failed || !cfg.gpu) return FALSE;
    if (!gpu_setup()) {
        log_line("GPU: setup failed: showing frames with GDI");
        gpu.failed = TRUE;
        return FALSE;
    }
    return TRUE;
}

static BOOL swap_ready(int w, int h)
{
    if (!gpu.swap) {
        DXGI_SWAP_CHAIN_DESC1 d = { w, h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                                    DXGI_SCALING_NONE, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_IGNORE, 0 };
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(gpu.factory, (IUnknown *)gpu.dev, g_hwnd, &d, NULL, NULL, &gpu.swap);
        if (FAILED(hr)) {
            log_line("GPU: no swap chain (0x%08lx): showing frames with GDI", (unsigned long)hr);
            gpu.failed = TRUE;
            return FALSE;
        }
        IDXGIFactory2_MakeWindowAssociation(gpu.factory, g_hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    } else if (w != gpu.swap_w || h != gpu.swap_h) {
        if (gpu.rtv) ID3D11RenderTargetView_Release(gpu.rtv);
        gpu.rtv = NULL;
        ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 0, NULL, NULL);
        IDXGISwapChain1_ResizeBuffers(gpu.swap, 0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    }
    gpu.swap_w = w;
    gpu.swap_h = h;
    if (!gpu.rtv) {
        ID3D11Texture2D *bb = NULL;
        IDXGISwapChain1_GetBuffer(gpu.swap, 0, &IID_ID3D11Texture2D, (void **)&bb);
        if (bb) {
            ID3D11Device_CreateRenderTargetView(gpu.dev, (ID3D11Resource *)bb, NULL, &gpu.rtv);
            ID3D11Texture2D_Release(bb);
        }
    }
    return gpu.rtv != NULL;
}

static BOOL gpu_show(const RECT *client, const RECT *dst)
{
    if (!gpu_ready() || !swap_ready(client->right, client->bottom)) return FALSE;
    ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.tex, 0, NULL, g_frame, GAME_W * 4, 0);
    int dw = dst->right - dst->left, dh = dst->bottom - dst->top;
    Consts c = { (float)GAME_W, (float)GAME_H, (float)dw / GAME_W, (float)dh / GAME_H, cfg.filter };
    if (cfg.filter == FILTER_SHARP && (dw < GAME_W || dh < GAME_H)) c.filter = FILTER_SMOOTH; /* shrinking: average */
    ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.cbuf, 0, NULL, &c, 0, 0);
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 1, &gpu.rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(gpu.ctx, gpu.rtv, black);
    D3D11_VIEWPORT vp = { (float)dst->left, (float)dst->top, (float)dw, (float)dh, 0, 1 };
    ID3D11DeviceContext_RSSetViewports(gpu.ctx, 1, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(gpu.ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(gpu.ctx, NULL);
    ID3D11DeviceContext_VSSetShader(gpu.ctx, gpu.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(gpu.ctx, gpu.ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(gpu.ctx, 0, 1, &gpu.cbuf);
    ID3D11DeviceContext_PSSetSamplers(gpu.ctx, 0, 2, gpu.smp);
    ID3D11DeviceContext_PSSetShaderResources(gpu.ctx, 0, 1, &gpu.srv);
    ID3D11DeviceContext_Draw(gpu.ctx, 4, 0);
    HRESULT hr = IDXGISwapChain1_Present(gpu.swap, 1, 0); /* waits for the vsync: on our thread only */
    if (FAILED(hr)) {
        static BOOL said;
        if (!said) log_line("GPU: Present failed (0x%08lx)", (unsigned long)hr);
        said = TRUE;
    }
    return TRUE;
}

static void gdi_show(const RECT *rc, const RECT *dst)
{
    BITMAPINFOHEADER bi = { sizeof bi, GAME_W, -GAME_H, 1, 32, BI_RGB };
    HDC dc = GetDC(g_hwnd);
    HBRUSH black = GetStockObject(BLACK_BRUSH);
    RECT bars[4] = {
        { 0, 0, rc->right, dst->top }, { 0, dst->bottom, rc->right, rc->bottom },
        { 0, dst->top, dst->left, dst->bottom }, { dst->right, dst->top, rc->right, dst->bottom },
    };
    for (int i = 0; i < 4; i++) if (!IsRectEmpty(&bars[i])) FillRect(dc, &bars[i], black);
    SetStretchBltMode(dc, cfg.filter == FILTER_SMOOTH ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(dc, 0, 0, NULL);
    StretchDIBits(dc, dst->left, dst->top, dst->right - dst->left, dst->bottom - dst->top, 0, 0, GAME_W, GAME_H,
                              g_frame, (BITMAPINFO *)&bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(g_hwnd, dc);
}

/* Tests: with LKAC_SHOTS=n in the environment, every n ms the shown picture is saved as shots\<ms>.bmp in the
   top folder, so tests see the game on their hidden desktop. */
static void save_shot_if_due(void)
{
    static DWORD every, start, next;
    if (!every) {
        char v[16];
        every = GetEnvironmentVariableA("LKAC_SHOTS", v, sizeof v) ? max(100, atoi(v)) : MAXDWORD;
        start = GetTickCount();
        next = start + every;
    }
    if (every == MAXDWORD || (LONG)(GetTickCount() - next) < 0) return;
    next = GetTickCount() + every;
    char path[MAX_PATH], name[32];
    root_path(path, "shots");
    CreateDirectoryA(path, NULL);
    wsprintfA(name, "shots\\%06lu.bmp", GetTickCount() - start);
    root_path(path, name);
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    BITMAPINFOHEADER ih = { sizeof ih, GAME_W, -GAME_H, 1, 32, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof ih + GAME_W * GAME_H * 4, 0, 0, sizeof fh + sizeof ih };
    DWORD n;
    WriteFile(f, &fh, sizeof fh, &n, NULL);
    WriteFile(f, &ih, sizeof ih, &n, NULL);
    WriteFile(f, g_frame, GAME_W * GAME_H * 4, &n, NULL);
    CloseHandle(f);
}

static void show(void)
{
    if (!IsWindowVisible(g_hwnd) || IsIconic(g_hwnd)) return;
    RECT rc, dst;
    GetClientRect(g_hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    dst = fit(rc.right, rc.bottom);
    if (!gpu_show(&rc, &dst)) gdi_show(&rc, &dst);
    g_presents++;
}

static DWORD WINAPI present_thread(void *arg)
{
    BITMAPINFOHEADER bi = { sizeof bi, GAME_W, -GAME_H, 1, 32, BI_RGB };
    const size_t size = (size_t)GAME_W * GAME_H * 4;
    DWORD stats = GetTickCount(), *bits = NULL;
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bmp = CreateDIBSection(dc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    (void)arg;
    if (!bmp) {
        log_line("screen: no %dx%d bitmap", GAME_W, GAME_H);
        return 1;
    }
    SelectObject(dc, bmp);
    while (IsWindow(g_hwnd)) {
        WaitForSingleObject(g_wake, 10);
        BOOL dirty = InterlockedExchange(&g_dirty, 0);
        if (screen_capture(dc) && memcmp(bits, g_frame, size)) {
            memcpy(g_frame, bits, size);
            g_updates++;
            dirty = TRUE;
        }
        save_shot_if_due();
        if (dirty) show();
        if (GetTickCount() - stats >= 2000) { /* statistics for the log */
            log_debug("2 s: %ld pictures from the game, %ld shown", InterlockedExchange(&g_updates, 0),
                      InterlockedExchange(&g_presents, 0));
            stats = GetTickCount();
        }
    }
    return 0;
}

void present_start(HWND hwnd)
{
    g_hwnd = hwnd;
    if (g_wake) return;
    g_frame = calloc((size_t)GAME_W * GAME_H, 4);
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, present_thread, NULL, 0, NULL));
}

void present_dirty(void)
{
    if (!g_wake) return;
    InterlockedExchange(&g_dirty, 1);
    SetEvent(g_wake);
}
