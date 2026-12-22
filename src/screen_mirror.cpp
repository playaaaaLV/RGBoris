#include "screen_mirror.h"

#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl.h>

#include <algorithm>

#include "util.h"

using Microsoft::WRL::ComPtr;

namespace mirror {
namespace {

struct State {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> mips;  // the screen and its smaller copies, down to the one read back
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11Texture2D> staging[2];  // read back a frame late, so the CPU never waits for the GPU
    bool pending[2] = {};
    int next = 0;
    UINT level = 0, w = 0, h = 0;
};
State s;
std::vector<uint8_t> last;  // kept across reopening, so a lost screen holds its last colours
int lastW = 0, lastH = 0;
ULONGLONG retryAt = 0;
bool failedLogged = false;

bool Open() {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    ComPtr<IDXGIAdapter1> adapter;
    // Until the first failure of any kind, not only "no more": another error would leave a null adapter to call.
    for (UINT a = 0; SUCCEEDED(factory->EnumAdapters1(a, &adapter)) && adapter; ++a) {
        ComPtr<IDXGIOutput> out;
        for (UINT o = 0; SUCCEEDED(adapter->EnumOutputs(o, &out)) && out; ++o) {
            DXGI_OUTPUT_DESC od{};
            MONITORINFO mi{sizeof mi};
            if (FAILED(out->GetDesc(&od)) || !od.AttachedToDesktop || !GetMonitorInfoW(od.Monitor, &mi) ||
                !(mi.dwFlags & MONITORINFOF_PRIMARY))
                continue;
            if (FAILED(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                         nullptr, 0, D3D11_SDK_VERSION, &s.dev, nullptr, &s.ctx)))
                return false;
            HRESULT hr = E_FAIL;
            ComPtr<IDXGIOutput5> out5;
            if (SUCCEEDED(out.As(&out5))) {  // 8-bit even on an HDR screen
                DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
                hr = out5->DuplicateOutput1(s.dev.Get(), 0, 1, formats, &s.dup);
            }
            ComPtr<IDXGIOutput1> out1;
            if (FAILED(hr) && SUCCEEDED(out.As(&out1))) hr = out1->DuplicateOutput(s.dev.Get(), &s.dup);
            if (FAILED(hr)) {
                if (!failedLogged) Log("Screen mirror: cannot read the screen (0x%08lx)", (unsigned long)hr);
                failedLogged = true;
                return false;
            }
            DXGI_OUTDUPL_DESC dd{};
            s.dup->GetDesc(&dd);
            UINT W = dd.ModeDesc.Width, H = dd.ModeDesc.Height;
            s.level = 0;
            while ((W >> (s.level + 1)) >= 48) ++s.level;
            s.w = std::max(1u, W >> s.level);
            s.h = std::max(1u, H >> s.level);
            D3D11_TEXTURE2D_DESC td{};
            td.Width = W;
            td.Height = H;
            td.MipLevels = s.level + 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            if (FAILED(s.dev->CreateTexture2D(&td, nullptr, &s.mips)) ||
                FAILED(s.dev->CreateShaderResourceView(s.mips.Get(), nullptr, &s.srv)))
                return false;
            td.Width = s.w;
            td.Height = s.h;
            td.MipLevels = 1;
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.MiscFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            for (auto& t : s.staging)
                if (FAILED(s.dev->CreateTexture2D(&td, nullptr, &t))) return false;
            Log("Screen mirror: %ux%u screen read as %ux%u", W, H, s.w, s.h);
            failedLogged = false;
            return true;
        }
    }
    return false;
}

bool Last(std::vector<uint8_t>& px, int& w, int& h) {
    if (last.empty()) return false;
    px = last;
    w = lastW;
    h = lastH;
    return true;
}

}  // namespace

void Close() { s = State{}; }

bool Grab(std::vector<uint8_t>& px, int& w, int& h) {
    if (!s.dup) {
        ULONGLONG now = GetTickCount64();
        if (now < retryAt) return Last(px, w, h);
        retryAt = now + 1000;
        if (!Open()) {
            Close();
            return Last(px, w, h);
        }
    }
    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> res;
    HRESULT hr = s.dup->AcquireNextFrame(0, &fi, &res);
    if (hr != DXGI_ERROR_WAIT_TIMEOUT) {  // timeout: the screen has not changed
        if (FAILED(hr)) {  // lost (resolution change, secure desktop...): opened again on the next call
            Log("Screen mirror: screen lost (0x%08lx)", (unsigned long)hr);
            Close();
            retryAt = 0;
            return Last(px, w, h);
        }
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(res.As(&tex))) {
            s.ctx->CopySubresourceRegion(s.mips.Get(), 0, 0, 0, 0, tex.Get(), 0, nullptr);
            s.ctx->GenerateMips(s.srv.Get());
            s.ctx->CopySubresourceRegion(s.staging[s.next].Get(), 0, 0, 0, 0, s.mips.Get(), s.level, nullptr);
            s.pending[s.next] = true;
            s.next ^= 1;
            s.ctx->Flush();  // send it to the GPU now: the copy is read back on a later call without waiting
        }
        s.dup->ReleaseFrame();
    }
    for (int k = 0; k < 2; ++k) {  // the older copy first, so the newer one wins
        int i = (s.next + k) & 1;
        if (!s.pending[i]) continue;
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(s.ctx->Map(s.staging[i].Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) continue;
        last.resize((size_t)s.w * s.h * 4);
        for (UINT y = 0; y < s.h; ++y) memcpy(&last[(size_t)y * s.w * 4], (const uint8_t*)m.pData + (size_t)y * m.RowPitch, s.w * 4);
        s.ctx->Unmap(s.staging[i].Get(), 0);
        s.pending[i] = false;
        lastW = (int)s.w;
        lastH = (int)s.h;
    }
    return Last(px, w, h);
}

}  // namespace mirror
