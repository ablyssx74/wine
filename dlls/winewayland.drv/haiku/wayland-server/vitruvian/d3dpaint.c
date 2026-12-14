/* A Windows window painted green with Direct3D 11, to see whether DXVK's pictures reach the screen.
 * x86_64-w64-mingw32-gcc -O2 -o d3dpaint.exe d3dpaint.c -ld3d11 -ldxgi -luuid */
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
#include <stdio.h>

static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

int main(void)
{
    WNDCLASSA wc = { .lpfnWndProc = proc, .hInstance = GetModuleHandleA(NULL), .lpszClassName = "paint" };
    DXGI_SWAP_CHAIN_DESC desc = { .BufferCount = 2, .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .Windowed = TRUE,
                                  .BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc.Count = 1 };
    const float green[4] = { 0.1f, 0.7f, 0.2f, 1.0f };
    IDXGISwapChain *chain;
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    ID3D11Texture2D *back;
    ID3D11RenderTargetView *view;
    MSG msg = {0};
    HRESULT hr;
    int frames = 0;

    RegisterClassA(&wc);
    desc.OutputWindow = CreateWindowA("paint", "Direct3D 11", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 150, 500, 350,
                                      NULL, NULL, wc.hInstance, NULL);
    hr = D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &desc,
                                       &chain, &device, NULL, &context);
    fprintf(stderr, "d3dpaint: create %#lx\n", (unsigned long)hr);
    if (FAILED(hr)) return 1;
    IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back);
    ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource *)back, NULL, &view);
    while (msg.message != WM_QUIT)
    {
        if (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) { DispatchMessageA(&msg); continue; }
        ID3D11DeviceContext_ClearRenderTargetView(context, view, green);
        hr = IDXGISwapChain_Present(chain, 1, 0);
        if (++frames == 1 || frames == 100) fprintf(stderr, "d3dpaint: frame %d, present %#lx\n", frames, (unsigned long)hr);
        Sleep(16);
    }
    return 0;
}
