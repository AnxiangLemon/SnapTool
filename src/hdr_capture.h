#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include <memory>
#include <new>

namespace snap::hdr {
using Microsoft::WRL::ComPtr;

// DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL (11), in units of 80 nits / 1000.
inline float White(const wchar_t* name) {
    UINT32 n=0,m=0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&n,&m)) return 1.f;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(n);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(m);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&n,paths.data(),&m,modes.data(),nullptr)) return 1.f;
    for (UINT32 i=0;i<n;++i) {
        auto& p=paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME s{};
        s.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(s),p.sourceInfo.adapterId,p.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&s.header) || lstrcmpiW(name,s.viewGdiDeviceName)) continue;
        struct Level { DISPLAYCONFIG_DEVICE_INFO_HEADER header; ULONG value; } level{};
        level.header={static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(11),sizeof(level),p.targetInfo.adapterId,p.targetInfo.id};
        if (!DisplayConfigGetDeviceInfo(&level.header) && level.value)
            return level.value/1000.f;
    }
    return 1.f;
}

struct Tables {
    float linear[65536];
    unsigned char srgb[4097];
    Tables() {
        for (int i=0;i<65536;++i) {
            int e=(i>>10)&31, f=i&1023;
            linear[i]=(i>=32768 || e==31) ? 0.f : std::ldexp(float(e?1024+f:f),e?e-25:-24);
        }
        for (int i=0;i<=4096;++i) {
            float x=i/4096.f;
            srgb[i]=static_cast<unsigned char>(255.f*(x<=.0031308f?12.92f*x:1.055f*std::pow(x,1.f/2.4f)-.055f)+.5f);
        }
    }
    uint32_t pixel(const uint16_t* p,float scale) const {
        float r=linear[p[0]],g=linear[p[1]],b=linear[p[2]];
        float peak=(std::max)(r,(std::max)(g,b))*scale;
        // Smooth shoulder with unit slope at the knee. Scale all channels together.
        if (peak>.75f) scale*=(1.f-.0625f/(peak-.5f))/peak;
        auto encode=[&](float c)->uint32_t {
            return srgb[(std::min)(4096,int(c*scale*4096.f+.5f))];
        };
        return 0xff000000u|(encode(r)<<16)|(encode(g)<<8)|encode(b);
    }
};

inline bool ApplyFrame(const uint32_t* frame,RECT area,RECT clip,uint32_t* dst) {
    if (!frame || !dst || clip.left>=clip.right || clip.top>=clip.bottom ||
        clip.left<area.left || clip.top<area.top || clip.right>area.right ||
        clip.bottom>area.bottom) return false;
    const size_t width=clip.right-clip.left;
    const size_t count=width*(clip.bottom-clip.top);
    // Ignore alpha: opaque black must also leave the GDI fallback intact.
    if (std::none_of(frame,frame+count,[](uint32_t c){return (c&0xffffffu)!=0;})) return false;
    for (int y=clip.top;y<clip.bottom;++y) {
        auto row=dst+size_t(y-area.top)*(area.right-area.left)+(clip.left-area.left);
        std::copy_n(frame+size_t(y-clip.top)*width,width,row);
    }
    return true;
}

inline bool Capture(IDXGIAdapter* adapter,IDXGIOutput6* output,const DXGI_OUTPUT_DESC1& d,
                    RECT area,RECT clip,uint32_t* dst,decltype(&D3D11CreateDevice) create) {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    if (FAILED(create(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                      device.GetAddressOf(),nullptr,ctx.GetAddressOf()))) return false;
    DXGI_FORMAT formats[]={DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_B8G8R8A8_UNORM};
    ComPtr<IDXGIOutputDuplication> dup;
    if (FAILED(output->DuplicateOutput1(device.Get(),0,2,formats,dup.GetAddressOf()))) return false;
    // Validate each monitor separately before replacing any fallback pixels.
    const size_t width=clip.right-clip.left;
    const size_t count=width*(clip.bottom-clip.top);
    std::unique_ptr<uint32_t[]> candidate(new(std::nothrow) uint32_t[count]);
    if (!candidate) return false;
    const float scale=1.f/White(d.DeviceName);
    for (int attempt=0;attempt<4;++attempt) {
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> frame;
        if (FAILED(dup->AcquireNextFrame(attempt == 0 ? 150 : 60,&info,frame.GetAddressOf()))) return false;
        struct Guard { IDXGIOutputDuplication* p; ~Guard(){p->ReleaseFrame();} } guard{dup.Get()};
        // Pointer-only updates do not guarantee a new desktop image.
        if (!info.LastPresentTime.QuadPart) continue;
        ComPtr<ID3D11Texture2D> tex,stage;
        if (FAILED(frame.As(&tex))) return false;
        D3D11_TEXTURE2D_DESC t{};
        tex->GetDesc(&t);
        if (t.Format!=formats[0]) return false;
        auto bounds=d.DesktopCoordinates;
        int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
        bool swap=d.Rotation==DXGI_MODE_ROTATION_ROTATE90 || d.Rotation==DXGI_MODE_ROTATION_ROTATE270;
        if (int(t.Width)!=(swap?h:w) || int(t.Height)!=(swap?w:h)) return false;
        t.Usage=D3D11_USAGE_STAGING;
        t.BindFlags=t.MiscFlags=0;
        t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&t,nullptr,stage.GetAddressOf()))) return false;
        ctx->CopyResource(stage.Get(),tex.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(stage.Get(),0,D3D11_MAP_READ,0,&map))) return false;
        static const Tables lut;
        for (int y=clip.top;y<clip.bottom;++y) {
            auto row=candidate.get()+size_t(y-clip.top)*width;
            for (int x=clip.left;x<clip.right;++x) {
                int a=x-bounds.left,b=y-bounds.top,u=a,v=b;
                switch (d.Rotation) {
                case DXGI_MODE_ROTATION_ROTATE90: u=b; v=w-1-a; break;
                case DXGI_MODE_ROTATION_ROTATE180: u=w-1-a; v=h-1-b; break;
                case DXGI_MODE_ROTATION_ROTATE270: u=h-1-b; v=a; break;
                default: break;
                }
                auto bytes=static_cast<const BYTE*>(map.pData)+size_t(v)*map.RowPitch+8*u;
                uint32_t color=lut.pixel(reinterpret_cast<const uint16_t*>(bytes),scale);
                *row++=color;
            }
        }
        ctx->Unmap(stage.Get(),0);
        if (ApplyFrame(candidate.get(),area,clip,dst)) return true;
    }
    return false;
}

// Keep the original top-down GDI DIB for SDR outputs and on any capture failure.
inline void Correct(uint32_t* pixels,RECT area) {
    static HMODULE dxgi=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    static HMODULE d3d=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi || !d3d) return;
    static auto factory=reinterpret_cast<decltype(&CreateDXGIFactory1)>(GetProcAddress(dxgi,"CreateDXGIFactory1"));
    static auto create=reinterpret_cast<decltype(&D3D11CreateDevice)>(GetProcAddress(d3d,"D3D11CreateDevice"));
    ComPtr<IDXGIFactory1> f;
    if (!factory || !create || FAILED(factory(IID_PPV_ARGS(f.GetAddressOf())))) return;
    for (UINT i=0;;++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(f->EnumAdapters1(i,adapter.GetAddressOf()))) break;
        for (UINT j=0;;++j) {
            ComPtr<IDXGIOutput> base;
            if (FAILED(adapter->EnumOutputs(j,base.GetAddressOf()))) break;
            ComPtr<IDXGIOutput6> out;
            DXGI_OUTPUT_DESC1 d{};
            RECT clip{};
            if (FAILED(base.As(&out)) || FAILED(out->GetDesc1(&d)) || !d.AttachedToDesktop ||
                d.ColorSpace!=DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
                !IntersectRect(&clip,&area,&d.DesktopCoordinates)) continue;
            if (!Capture(adapter.Get(),out.Get(),d,area,clip,pixels,create))
                OutputDebugStringW(L"SnapTool: HDR capture unavailable, using GDI\n");
        }
    }
}
} // namespace snap::hdr
