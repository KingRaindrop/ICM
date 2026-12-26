#include "draw.h"
#include <shellapi.h>
#include <utility>

namespace icm {
using namespace D2D1;
bool Canvas::init(){
    if(!d2 && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,d2.GetAddressOf()))) return false;
    if(!dw) {
        if(FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
               reinterpret_cast<IUnknown**>(dw.GetAddressOf())))) return false;
        ComPtr<IDWriteFontCollection> set;
        UINT idx{}; BOOL found{};
        if(SUCCEEDED(dw->GetSystemFontCollection(&set))) set->FindFamilyName(L"Segoe Fluent Icons",&idx,&found);
        fluent=found!=FALSE;
    }
    if(!wic) CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic));
    return true;
}

bool Canvas::attach(HWND win,float dpi){
    RECT r{};
    GetClientRect(win,&r);
    const auto sz=SizeU(r.right,r.bottom);
    if(!sz.width || !sz.height || !init()) return false;
    if(!windowTarget){
        // Avoid keeping a GPU context alive in a desktop utility.
        auto props=RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE);
        retained=SUCCEEDED(d2->CreateHwndRenderTarget(props,
            HwndRenderTargetProperties(win,sz,D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS),&windowTarget));
        if(!retained && FAILED(d2->CreateHwndRenderTarget(props,
                  HwndRenderTargetProperties(win,sz),&windowTarget))) return false;
        target=windowTarget;
    } else {
        auto old=windowTarget->GetPixelSize();
        if((old.width!=sz.width || old.height!=sz.height) && FAILED(windowTarget->Resize(sz))) {
            release();
            return false;
        }
    }
    target->SetDpi(dpi,dpi);
    return true;
}
void Canvas::release(){
    retained=formatFailed=false;
    nextIconRetry=0;
    icons.clear(); ink.Reset(); target.Reset(); windowTarget.Reset();
}
bool Canvas::begin(Color bg){
    if(!beginUpdate()) return false;
    ++fullFrame;
    frameTime=iconClock();
    nextIconRetry=0;
    target->Clear(ColorF(bg));
    return true;
}
void Canvas::clip(Box r){
    target->PushAxisAlignedClip(r,D2D1_ANTIALIAS_MODE_ALIASED);
}
void Canvas::unclip(){target->PopAxisAlignedClip();}
bool Canvas::beginUpdate(){
    if(!target) return false;
    // Acquire the target-bound brush before BeginDraw so a failed allocation
    // leaves no pending drawing session. The next paint recreates the target.
    if(!ink){
        const HRESULT created=
#ifdef ICM_PREVIEW
            std::exchange(failNextBrush,false) ? E_OUTOFMEMORY :
#endif
            target->CreateSolidColorBrush(ColorF(0u),&ink);
        if(FAILED(created) || !ink){release();return false;}
    }
#ifdef ICM_PREVIEW
    ++drawStarts;
#endif
    target->BeginDraw();
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}
bool Canvas::end(){
    // DirectWrite errors are independent of EndDraw. Always finish the draw,
    // but never reuse a frame with missing labels for incremental updates.
    if(FAILED(target->EndDraw()) || formatFailed) {release();return false;}
    return true;
}
ID2D1Brush* Canvas::brush(Color c,float alpha){
    ink->SetColor(ColorF(c,alpha));
    return ink.Get();
}
void Canvas::rect(Box r,Color c,float alpha){target->FillRectangle(r,brush(c,alpha));}
void Canvas::pill(Box r,float rad,Color c,float alpha){target->FillRoundedRectangle(RoundedRect(r,rad,rad),brush(c,alpha));}
void Canvas::border(Box r,float rad,Color c,float stroke){
    const auto a=stroke/2;
    target->DrawRoundedRectangle(RoundedRect({r.left+a,r.top+a,r.right-a,r.bottom-a},rad,rad),brush(c),stroke);
}
void Canvas::line(float x,float y,float x2,float y2,Color c,float stroke){
    target->DrawLine({x,y},{x2,y2},brush(c),stroke);
}
void Canvas::dot(float x,float y,float radius,Color c){target->FillEllipse(Ellipse({x,y},radius,radius),brush(c));}

void Canvas::type(std::wstring_view s,Box r,int size,Color c,Align a,bool bold,bool symbol){
    if(s.empty() || width(r)<2 || height(r)<2) return;
    auto& f=fonts[size*100+10*int(a)+int(bold)+2*int(symbol)];
    if(!f){
        const auto name=symbol?(fluent?L"Segoe Fluent Icons":L"Segoe MDL2 Assets"):L"Segoe UI";
        const HRESULT created=
#ifdef ICM_PREVIEW
            std::exchange(failNextFormat,false) ? E_OUTOFMEMORY :
#endif
            dw->CreateTextFormat(name,nullptr,bold?DWRITE_FONT_WEIGHT_SEMI_BOLD:DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,DWRITE_FONT_STRETCH_NORMAL,float(size),L"zh-CN",&f);
        if(FAILED(created) || !f){f.Reset();formatFailed=true;return;}
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetTextAlignment(a==Center?DWRITE_TEXT_ALIGNMENT_CENTER:
                             a==Right?DWRITE_TEXT_ALIGNMENT_TRAILING:DWRITE_TEXT_ALIGNMENT_LEADING);
        if(!symbol){
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER,0,0};
            ComPtr<IDWriteInlineObject> dots;
            dw->CreateEllipsisTrimmingSign(f.Get(),&dots);
            f->SetTrimming(&trim,dots.Get());
        }
    }
    target->DrawTextW(s.data(),static_cast<UINT32>(s.size()),f.Get(),r,brush(c),D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

ULONGLONG Canvas::iconClock() const {
#ifdef ICM_PREVIEW
    if(iconTestTime)return iconTestTime;
#endif
    return GetTickCount64();
}
void Canvas::scheduleIconRetry(ULONGLONG when){
    if(!nextIconRetry || when<nextIconRetry)nextIconRetry=when;
}
bool Canvas::appIcon(const std::wstring& path,Box r){
    if(!wic || path.size()<4 || path[1]!=L':' || path[2]!=L'\\') return false;
    // Keep other on-screen icons when a new application enters a full cache.
    if(icons.size()>=160 && !icons.contains(path)){
        auto stale=icons.begin();
        for(auto item=icons.begin();item!=icons.end();++item)
            if(item->second.used<stale->second.used) stale=item;
        icons.erase(stale);
    }
    auto [it,inserted]=icons.try_emplace(path);
    it->second.used=++iconUse;
    auto& bmp=it->second.bitmap;
    if(!bmp){
        // Retry a transient failure once, after a full redraw has started.
        // Rows in the current frame and its patches keep the same fallback.
        auto& cached=it->second;
        auto& failed=cached.failedFrame;
        // A file lock and an EXE without icons can look identical. Try again
        // only on a later full frame, with two bounded, spaced attempts.
        if(cached.nextExtract){
            if(frameTime<cached.nextExtract){
                scheduleIconRetry(cached.nextExtract);
                return false;
            }
            cached.nextExtract=0;
        }else if(!inserted && (!failed || failed==fullFrame)) return false;
        failed=0;
        wchar_t drive[]={path[0],L':',L'\\',0};
        if(GetDriveTypeW(drive)!=DRIVE_FIXED) return false;
        HICON h{};
        const auto extracted=
#ifdef ICM_PREVIEW
            (++extractions,failExtraction)?0u:
#endif
            ExtractIconExW(path.c_str(),0,&h,nullptr,1);
        if(extracted==1 && h){
            ComPtr<IWICBitmap> image;
            ComPtr<IWICBitmapSource> converted;
            auto status=wic->CreateBitmapFromHICON(h,&image);
            if(SUCCEEDED(status))
                status=WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA,image.Get(),&converted);
            if(SUCCEEDED(status))
                status=
#ifdef ICM_PREVIEW
                    std::exchange(failNextIcon,false) ? E_OUTOFMEMORY :
#endif
                    target->CreateBitmapFromWicBitmap(converted.Get(),&bmp);
            DestroyIcon(h);
            if(inserted && (status==E_OUTOFMEMORY || status==D2DERR_RECREATE_TARGET))
                failed=fullFrame;
        }else if(++cached.extractFailures<=2){
            cached.nextExtract=iconClock()+(cached.extractFailures==1?1000:5000);
            scheduleIconRetry(cached.nextExtract);
        }
        if(!bmp) return false;
    }
    target->DrawBitmap(bmp.Get(),r);
    return true;
}
void Canvas::logo(Box r,Color primary){
    const float u=width(r)/40;
    auto x=[&](float v){return r.left+v*u;};
    auto y=[&](float v){return r.top+v*u;};
    pill(r,12*u,primary);
    for(float v:{11.f,29.f}){
        line(x(11),y(20),x(28),y(v),0xffffff,2.9f*u);
        dot(x(28),y(v),4.7f*u,0xffffff);
    }
    dot(x(11),y(20),4.7f*u,0xaef5dc);
}

#ifdef ICM_PREVIEW
bool Canvas::offscreen(UINT w,UINT h,float dpi){
    release();
    if(!init() || !wic) return false;
    if(FAILED(wic->CreateBitmap(w,h,GUID_WICPixelFormat32bppBGR,WICBitmapCacheOnLoad,&preview))) return false;
    auto props=RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
               PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_IGNORE),dpi,dpi);
    retained=SUCCEEDED(d2->CreateWicBitmapRenderTarget(preview.Get(),props,&target));
    return retained;
}
bool Canvas::save(const wchar_t* file){
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format=GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(wic->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(file,GENERIC_WRITE)) &&
           SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng,nullptr,&enc)) &&
           SUCCEEDED(enc->Initialize(stream.Get(),WICBitmapEncoderNoCache)) &&
           SUCCEEDED(enc->CreateNewFrame(&frame,nullptr)) && SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) && SUCCEEDED(frame->WriteSource(preview.Get(),nullptr)) && SUCCEEDED(frame->Commit()) && SUCCEEDED(enc->Commit());
}
#endif
}
