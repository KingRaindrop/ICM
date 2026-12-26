#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <map>
#include <string>
#include <string_view>

namespace icm {
using Microsoft::WRL::ComPtr;
using Color = unsigned;
using Box = D2D1_RECT_F;
inline Box box(float x, float y, float w, float h) { return {x,y,x+w,y+h}; }
inline float width(Box r) { return r.right-r.left; }
inline float height(Box r) { return r.bottom-r.top; }
inline bool inside(Box r,float x,float y) { return x>=r.left && x<r.right && y>=r.top && y<r.bottom; }
enum Align {Left, Center, Right};

struct Theme {
    Color bg, surface, field, text, muted, divider, outline, primary, onPrimary, selected, onSelected;
    Color live, liveBg, blue, blueBg, red, redBg, warn, warnBg, hover;
};
constexpr Theme light{
    0xf7f6fd,0xffffff,0xefedf6,0x1d1b26,0x625f71,0xe9e6f0,0xcac5d6,
    0x6347b8,0xffffff,0xe9e1ff,0x442594,0x007359,0xd5f6e9,0x28599e,0xdceaff,
    0xb3261e,0xffe0dc,0x905226,0xffebd8,0xf3effc
};
constexpr Theme dark{
    0x15141b,0x201f28,0x2c2a35,0xebe8f3,0xbeb9cb,0x37343f,0x534e60,
    0xcabaFF,0x331779,0x49357c,0xede6ff,0x87e2c0,0x133f36,0xa4c8ff,0x233b5e,
    0xffb4ad,0x592c30,0xffbc80,0x503620,0x322e42
};

// Segoe Fluent Icons ships with Windows 11. MDL2 provides the Windows 10 fallback.
namespace glyph {
    constexpr auto link=L"\xE71B", apps=L"\xECA5", shield=L"\xEA18", settings=L"\xE713",
        search=L"\xE721", refresh=L"\xE72C", pause=L"\xE769", play=L"\xE768", check=L"\xE73E",
        down=L"\xE70D", up=L"\xE70E", previous=L"\xE76B", next=L"\xE76C", close=L"\xE711",
        copy=L"\xE8C8", more=L"\xE712", globe=L"\xE774", pc=L"\xE7F4", info=L"\xE946",
        tray=L"\xE896", remove=L"\xE74D", disconnect=L"\xE71A", block=L"\xE733",
        list=L"\xE8FD", filter=L"\xE71C", moon=L"\xE708", sun=L"\xE706", power=L"\xE7E8",
        back=L"\xE72B", folder=L"\xE8B7", clock=L"\xE823", connect=L"\xE968";
}

class Canvas {
    ComPtr<ID2D1Factory> d2;
    ComPtr<IDWriteFactory> dw;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<ID2D1HwndRenderTarget> windowTarget;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<ID2D1SolidColorBrush> ink;
    std::map<int,ComPtr<IDWriteTextFormat>> fonts;
    struct CachedIcon {
        ComPtr<ID2D1Bitmap> bitmap;
        ULONGLONG used{},failedFrame{},nextExtract{};
        unsigned extractFailures{};
    };
    std::map<std::wstring,CachedIcon> icons;
    unsigned long long iconUse{},fullFrame{};
    ULONGLONG frameTime{},nextIconRetry{};
    ULONGLONG iconClock() const;
    void scheduleIconRetry(ULONGLONG when);
    bool fluent{},retained{},formatFailed{};
    ID2D1Brush* brush(Color c,float alpha=1);
    bool init();
    void type(std::wstring_view s,Box r,int size,Color c,Align a,bool bold,bool symbol);
public:
    bool attach(HWND win,float dpi);
    void release();
    [[nodiscard]] bool begin(Color bg);
    bool canPatch() const { return retained && target && (!nextIconRetry || iconClock()<nextIconRetry); }
    [[nodiscard]] bool beginUpdate();
    void clip(Box r);
    void unclip();
    bool end();
    void rect(Box r,Color c,float alpha=1);
    void pill(Box r,float radius,Color c,float alpha=1);
    void border(Box r,float radius,Color c,float stroke=1);
    void line(float x,float y,float x2,float y2,Color c,float stroke=1);
    void dot(float x,float y,float radius,Color c);
    void text(std::wstring_view s,Box r,int size,Color c,Align a=Left,bool bold=false) { type(s,r,size,c,a,bold,false); }
    void icon(const wchar_t* s,Box r,int size,Color c) { type(s,r,size,c,Center,false,true); }
    bool appIcon(const std::wstring& path,Box r);
    void logo(Box r,Color primary);
#ifdef ICM_PREVIEW
    bool failNextBrush{},failNextFormat{},failNextIcon{};
    ULONGLONG iconTestTime{};
    bool failExtraction{};
    unsigned extractions{};
    unsigned drawStarts{};
    ComPtr<IWICBitmap> preview;
    bool offscreen(UINT w,UINT h,float dpi=96);
    bool save(const wchar_t* file);
#endif
};
}
