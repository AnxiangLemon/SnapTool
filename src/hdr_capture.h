#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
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

// Decode non-negative scRGB channels. Negative values and NaNs are outside
// the SDR gamut; positive infinity saturates rather than turning black.
inline float DecodeHalf(uint16_t value) {
    const unsigned e = (value >> 10) & 31, f = value & 1023;
    if (value & 0x8000) return 0.f;
    if (e == 31) return f ? 0.f : 65504.f;
    if (!e) return float(f) * (1.f / 16777216.f);
    const uint32_t bits = ((e + 112u) << 23) | (f << 13);
    float result;
    std::memcpy(&result, &bits, sizeof(result));
    return result;
}

struct Tables {
    unsigned char srgb[4097];
    Tables() {
        for (int i=0;i<=4096;++i) {
            float x=i/4096.f;
            srgb[i]=static_cast<unsigned char>(255.f*(x<=.0031308f?12.92f*x:1.055f*std::pow(x,1.f/2.4f)-.055f)+.5f);
        }
    }
    uint32_t pixel(const uint16_t* p,float scale) const {
        // Preserve SDR reference white and all values below it. An 8-bit
        // SDR image has no headroom above white, so clip HDR highlights.
        auto encode=[&](uint16_t c)->uint32_t {
            const float linear=(std::min)(1.f,DecodeHalf(c)*scale);
            return srgb[int(linear*4096.f+.5f)];
        };
        return 0xff000000u|(encode(p[0])<<16)|(encode(p[1])<<8)|encode(p[2]);
    }
};

inline bool ApplyFrame(const uint32_t* frame,RECT area,RECT clip,uint32_t* dst, bool rejectBlack=true) {
    if (!frame || !dst || clip.left>=clip.right || clip.top>=clip.bottom ||
        clip.left<area.left || clip.top<area.top || clip.right>area.right ||
        clip.bottom>area.bottom) return false;
    const size_t width=clip.right-clip.left;
    const size_t count=width*(clip.bottom-clip.top);
    // Ignore alpha: opaque black must also leave the GDI fallback intact.
    if (rejectBlack && std::none_of(frame,frame+count,[](uint32_t c){return (c&0xffffffu)!=0;})) return false;
    for (int y=clip.top;y<clip.bottom;++y) {
        auto row=dst+size_t(y-area.top)*(area.right-area.left)+(clip.left-area.left);
        std::copy_n(frame+size_t(y-clip.top)*width,width,row);
    }
    return true;
}

inline bool BlackClip(const uint32_t* pixels, RECT area, RECT clip) {
    for (int y=clip.top;y<clip.bottom;++y) {
        const auto row=pixels+size_t(y-area.top)*(area.right-area.left)+(clip.left-area.left);
        if (std::any_of(row,row+(clip.right-clip.left),[](uint32_t c){return (c&0xffffffu)!=0;})) return false;
    }
    return true;
}

enum class FrameResult { Ready, Waiting, Failed };

inline FrameResult OnNoDesktopUpdate(bool valid) {
    return valid ? FrameResult::Ready : FrameResult::Waiting;
}

enum class BatchDecision { Publish, WaitReadback, RetryBase, FinishPartial, Fail };

inline BatchDecision DecideBatch(bool established,bool pending,bool missing,
                                 bool finishFirst,bool expired,bool cachedReadbackGrace=false) {
    if (!pending && !missing) return BatchDecision::Publish;
    if (established && expired) return BatchDecision::Fail;
    if (!established && finishFirst) {
        // An output with usable history may have just queued a fresh GPU
        // copy at the first-frame deadline. Give that copy a short grace
        // period instead of discarding the entire previously usable output.
        if (pending && cachedReadbackGrace) return BatchDecision::WaitReadback;
        return BatchDecision::FinishPartial;
    }
    return pending ? BatchDecision::WaitReadback : BatchDecision::RetryBase;
}

// One duplication and staging texture per intersecting HDR monitor. A frame
// is only published after its readback completes; timeouts reuse the cache.
class OutputCapture {
public:
    RECT clip{};
    DXGI_OUTPUT_DESC1 desc{};
    bool batchReady=false;
    bool batchMissing=false;
    bool enabled=false;
    bool hdr=false;
    ComPtr<IDXGIOutput6> output;
    OutputCapture()=default;
    OutputCapture(OutputCapture&&)=default;
    ~OutputCapture() { if (pending_ && dup_) dup_->ReleaseFrame(); }

    bool Pending() const { return pending_; }
    bool Valid() const { return valid_; }

    void Disable() {
        if (pending_ && dup_) dup_->ReleaseFrame();
        pending_=false;
        valid_=false;
        enabled=false;
        stage_.Reset();
        dup_.Reset();
        context_.Reset();
        device_.Reset();
        pixels_.reset();
    }

    bool MatchesDisplay() const {
        DXGI_OUTPUT_DESC1 d{};
        if (FAILED(output->GetDesc1(&d)) || !d.AttachedToDesktop ||
            !EqualRect(&d.DesktopCoordinates,&desc.DesktopCoordinates) ||
            d.Rotation!=desc.Rotation || d.ColorSpace!=desc.ColorSpace) return false;
        return !hdr || White(desc.DeviceName)==white_;
    }

    bool Init(IDXGIAdapter* adapter, decltype(&D3D11CreateDevice) create, bool allocate) {
        white_ = White(desc.DeviceName);
        if (!allocate) return false;
        if (FAILED(create(adapter,D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,
                          device_.GetAddressOf(),nullptr,context_.GetAddressOf()))) return false;
        const DXGI_FORMAT formats[]={DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_B8G8R8A8_UNORM};
        if (FAILED(output->DuplicateOutput1(device_.Get(),0,2,formats,dup_.GetAddressOf()))) return false;
        const size_t count = size_t(clip.right-clip.left)*(clip.bottom-clip.top);
        pixels_.reset(new(std::nothrow) uint32_t[count]);
        enabled=pixels_ != nullptr;
        return enabled;
    }

    FrameResult Poll(const Tables& table, const uint32_t* gdi, RECT area) {
        // A previous copy may still be queued on the GPU. Do not block the
        // window's timer thread waiting for a staging resource.
        if (pending_) return Readback(table,gdi,area);
        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> frame;
        const HRESULT hr = dup_->AcquireNextFrame(0,&info,frame.GetAddressOf());
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) return OnNoDesktopUpdate(valid_);
        if (FAILED(hr)) return FrameResult::Failed;
        if (!info.LastPresentTime.QuadPart && valid_)
            return SUCCEEDED(dup_->ReleaseFrame()) ? FrameResult::Ready : FrameResult::Failed;
        // Keep the acquired surface until its GPU copy has completed, but
        // release it immediately on pointer-only updates or validation errors.
        {
            struct Guard {
                IDXGIOutputDuplication* p;
                bool& pending;
                ~Guard(){ if (!pending) p->ReleaseFrame(); }
            } guard{dup_.Get(),pending_};
            ComPtr<ID3D11Texture2D> tex;
            if (!frame || FAILED(frame.As(&tex))) return FrameResult::Failed;
            D3D11_TEXTURE2D_DESC t{};
            tex->GetDesc(&t);
            const auto bounds=desc.DesktopCoordinates;
            const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
            const bool swap=desc.Rotation==DXGI_MODE_ROTATION_ROTATE90 || desc.Rotation==DXGI_MODE_ROTATION_ROTATE270;
            if (t.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT ||
                int(t.Width)!=(swap?h:w) || int(t.Height)!=(swap?w:h)) return FrameResult::Failed;
            if (!stage_) {
                t.Usage=D3D11_USAGE_STAGING;
                t.BindFlags=t.MiscFlags=0;
                t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
                if (FAILED(device_->CreateTexture2D(&t,nullptr,stage_.GetAddressOf()))) return FrameResult::Failed;
            }
            context_->CopyResource(stage_.Get(),tex.Get());
            pending_=true;
            context_->Flush();
        }
        return Readback(table,gdi,area);
    }

    bool Apply(RECT area, uint32_t* dst) const {
        return valid_ && ApplyFrame(pixels_.get(),area,clip,dst,false);
    }

private:
    FrameResult Readback(const Tables& table,const uint32_t* gdi,RECT area) {
        D3D11_MAPPED_SUBRESOURCE map{};
        const HRESULT hr=context_->Map(stage_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
        if (hr==DXGI_ERROR_WAS_STILL_DRAWING) return FrameResult::Waiting;
        pending_=false;
        if (FAILED(hr)) {
            dup_->ReleaseFrame();
            return FrameResult::Failed;
        }
        const auto bounds=desc.DesktopCoordinates;
        const int w=bounds.right-bounds.left,h=bounds.bottom-bounds.top;
        const size_t width=clip.right-clip.left;
        const float scale=1.f/white_;
        bool nonBlack=false;
        for (int y=clip.top;y<clip.bottom;++y) {
            auto row=pixels_.get()+size_t(y-clip.top)*width;
            for (int x=clip.left;x<clip.right;++x) {
                const int a=x-bounds.left,b=y-bounds.top;
                int u=a,v=b;
                switch (desc.Rotation) {
                case DXGI_MODE_ROTATION_ROTATE90: u=b; v=w-1-a; break;
                case DXGI_MODE_ROTATION_ROTATE180: u=w-1-a; v=h-1-b; break;
                case DXGI_MODE_ROTATION_ROTATE270: u=h-1-b; v=a; break;
                default: break;
                }
                auto bytes=static_cast<const BYTE*>(map.pData)+size_t(v)*map.RowPitch+8*u;
                const uint32_t color=table.pixel(reinterpret_cast<const uint16_t*>(bytes),scale);
                nonBlack |= (color&0xffffffu)!=0;
                *row++=color;
            }
        }
        context_->Unmap(stage_.Get(),0);
        if (FAILED(dup_->ReleaseFrame())) return FrameResult::Failed;
        // Some drivers initially return empty surfaces. Accept a real black
        // clip when GDI agrees, or after this output has been established.
        valid_ = valid_ || nonBlack || BlackClip(gdi,area,clip);
        return valid_ ? FrameResult::Ready : FrameResult::Waiting;
    }

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> dup_;
    ComPtr<ID3D11Texture2D> stage_;
    std::unique_ptr<uint32_t[]> pixels_;
    float white_=1.f;
    bool valid_=false;
    bool pending_=false;
};

// One session per scrolling capture or regular screenshot. Individual HDR
// outputs may fall back before the first published batch, never afterwards.
// All GPU copies in a batch share the GDI snapshot taken at its start.
class Session {
public:
    void Reset() {
        std::vector<OutputCapture>().swap(outputs_);
        factory_.Reset();
        table_.reset();
        initialized_=false;
        established_=false;
        inBatch_=false;
        partial_=false;
        firstGraceDeadline_=0;
    }

    void Prepare(RECT area) {
        if (initialized_) return;
        initialized_=true;
        area_=area;
        Init();
    }

    bool NeedsBaseFrame() const { return !inBatch_; }
    bool HasHdr() const {
        return std::any_of(outputs_.begin(),outputs_.end(),[](const OutputCapture& o){return o.enabled;});
    }
    bool Partial() const { return partial_; }

    FrameResult Correct(uint32_t* pixels, RECT area, bool finishFirst=false) {
        Prepare(area);
        if (!EqualRect(&area,&area_) || !DisplayCurrent()) return FrameResult::Failed;
        if (!inBatch_) {
            inBatch_=true;
            batchStart_=GetTickCount64();
        }
        const auto now=GetTickCount64();
        if (!established_ && finishFirst && !firstGraceDeadline_)
            firstGraceDeadline_=now+100;
        bool pending=false,missing=false,cachedPending=false;
        for (auto& output : outputs_) {
            if (!output.enabled) continue;
            if (!output.batchReady && !output.batchMissing) {
                // At the first-frame deadline, do not start new work on
                // a monitor that has never supplied an image. A monitor
                // with usable history is polled just once for this batch
                // to avoid publishing a stale image after a new update.
                if (!established_ && finishFirst && !output.Pending() && !output.Valid()) {
                    output.batchMissing=true;
                    missing=true;
                    continue;
                }
                const auto result=output.Poll(*table_,pixels,area);
                if (result==FrameResult::Failed) {
                    if (established_) return FrameResult::Failed;
                    output.Disable();
                    partial_=true;
                    continue;
                }
                output.batchReady=result==FrameResult::Ready;
                output.batchMissing=result==FrameResult::Waiting && !output.Pending();
            }
            pending |= output.Pending();
            cachedPending |= output.Pending() && output.Valid();
            missing |= output.batchMissing;
        }

        switch (DecideBatch(established_,pending,missing,finishFirst,
                            GetTickCount64()-batchStart_>=1000,
                            cachedPending && GetTickCount64()<firstGraceDeadline_)) {
        case BatchDecision::Fail:
            return FrameResult::Failed;
        case BatchDecision::FinishPartial:
            // At startup, keep successful monitors corrected even when
            // another monitor never supplies a usable first frame.
            for (auto& output: outputs_) {
                if (output.enabled && !output.batchReady) {
                    output.Disable();
                    partial_=true;
                }
            }
            break;
        case BatchDecision::RetryBase:
            // Missing first image, no pending GPU copies: try a fresh batch.
            EndBatch();
            return FrameResult::Waiting;
        case BatchDecision::WaitReadback:
            // Do not overwrite the original GDI snapshot until copies finish.
            return FrameResult::Waiting;
        case BatchDecision::Publish:
            break;
        }
        for (auto& output: outputs_)
            if (output.enabled && !output.Apply(area,pixels)) return FrameResult::Failed;
        EndBatch();
        established_=true;
        return FrameResult::Ready;
    }

private:
    void EndBatch() {
        inBatch_=false;
        for (auto& output: outputs_) {
            output.batchReady=false;
            output.batchMissing=false;
        }
    }

    bool DisplayCurrent() {
        if (factory_ && !factory_->IsCurrent()) return false;
        // Validate color and layout at each new batch. A pending batch
        // already owns its old GDI snapshot and old white reference.
        if (established_ && !inBatch_) {
            for (const auto& output: outputs_)
                if (!output.MatchesDisplay()) return false;
        }
        return true;
    }

    void Init() {
        static HMODULE dxgi=LoadLibraryExW(L"dxgi.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        static HMODULE d3d=LoadLibraryExW(L"d3d11.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dxgi || !d3d) return;
        static auto factory=reinterpret_cast<decltype(&CreateDXGIFactory1)>(reinterpret_cast<void*>(GetProcAddress(dxgi,"CreateDXGIFactory1")));
        static auto create=reinterpret_cast<decltype(&D3D11CreateDevice)>(reinterpret_cast<void*>(GetProcAddress(d3d,"D3D11CreateDevice")));
        if (!factory || !create || FAILED(factory(IID_PPV_ARGS(factory_.GetAddressOf())))) return;
        for (UINT i=0;;++i) {
            ComPtr<IDXGIAdapter1> adapter;
            const auto a=factory_->EnumAdapters1(i,adapter.GetAddressOf());
            if (a==DXGI_ERROR_NOT_FOUND || FAILED(a)) break;
            for (UINT j=0;;++j) {
                ComPtr<IDXGIOutput> base;
                const auto b=adapter->EnumOutputs(j,base.GetAddressOf());
                if (b==DXGI_ERROR_NOT_FOUND || FAILED(b)) break;
                OutputCapture capture;
                auto& d=capture.desc;
                if (FAILED(base.As(&capture.output)) || FAILED(capture.output->GetDesc1(&d)) ||
                    !d.AttachedToDesktop || !IntersectRect(&capture.clip,&area_,&d.DesktopCoordinates)) continue;
                capture.hdr=d.ColorSpace==DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                if (capture.hdr) {
                    if (!table_) table_.reset(new(std::nothrow) Tables);
                    if (!capture.Init(adapter.Get(),create,table_!=nullptr)) {
                        capture.Disable();
                        partial_=true;
                    }
                }
                outputs_.push_back(std::move(capture));
            }
        }
    }

    RECT area_{};
    ComPtr<IDXGIFactory1> factory_;
    std::vector<OutputCapture> outputs_;
    std::unique_ptr<Tables> table_;
    ULONGLONG batchStart_=0,firstGraceDeadline_=0;
    bool initialized_=false,established_=false,inBatch_=false,partial_=false;
};

// Preserve the chosen backend after publishing a first scroll frame. Even
// GDI-only captures stop on display changes instead of mixing color spaces.
class ScrollPolicy {
public:
    enum class Mode { Starting, Gdi, Hdr, Failed };
    Mode mode=Mode::Starting;
    FrameResult Accept(FrameResult result, bool hasHdr) {
        if (mode==Mode::Failed) return FrameResult::Failed;
        if (result==FrameResult::Ready) {
            if ((mode==Mode::Hdr && !hasHdr) || (mode==Mode::Gdi && hasHdr)) {
                mode=Mode::Failed;
                return FrameResult::Failed;
            }
            mode=hasHdr ? Mode::Hdr : Mode::Gdi;
            return result;
        }
        if (result==FrameResult::Waiting) return result;
        mode=Mode::Failed;
        return FrameResult::Failed;
    }
};

// Start this session before the GDI snapshot. The caller synchronizes with
// DWM once, then first-frame acquisition gets a separate bounded deadline.
// No previously captured desktop is returned for a new screenshot.
inline void Correct(Session& session,uint32_t* pixels,RECT area) {
    const auto deadline=GetTickCount64()+250;
    FrameResult result;
    do {
        result=session.Correct(pixels,area,GetTickCount64()>=deadline);
        if (result!=FrameResult::Waiting) break;
        Sleep(5);
    } while (true);
    if (result==FrameResult::Ready && session.HasHdr())
        OutputDebugStringW(session.Partial() ? L"SnapTool: HDR capture partially corrected with DXGI\n"
                                             : L"SnapTool: HDR capture corrected with DXGI\n");
    else if (result!=FrameResult::Ready || session.Partial())
        OutputDebugStringW(L"SnapTool: HDR capture unavailable, using GDI\n");
}
} // namespace snap::hdr
