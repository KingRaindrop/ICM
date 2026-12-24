#pragma once
#include "draw.h"
#include <array>

namespace icm {
struct Accent {
    const wchar_t* name;
    Color light, dark;
};
// Explicit light and dark primary tones keep button labels readable. Neutral
// surfaces get a subtle tint. Connection status and danger colors stay stable.
inline constexpr std::array<Accent,16> accents{{
    {L"鸢尾紫",0x6347b8,0xcbbcff}, {L"靛蓝",0x414eb0,0xbcc3ff},
    {L"钴蓝",0x165bb5,0xa7c8ff},  {L"海湾蓝",0x006995,0x89d0ff},
    {L"湖青",0x006b79,0x7bd5e4},  {L"松石绿",0x006c61,0x73d9c5},
    {L"竹青",0x287044,0x90dba5},  {L"橄榄绿",0x556518,0xc1d77e},
    {L"琥珀",0x815805,0xffc760},  {L"落日橙",0x9b4905,0xffb77e},
    {L"陶土红",0xa03f2b,0xffaf99}, {L"石榴红",0xa4374f,0xffb1bd},
    {L"玫瑰粉",0xa33070,0xffadd9}, {L"兰花紫",0x8d3d92,0xf6aff9},
    {L"栗棕",0x805441,0xf1bba5},  {L"雾蓝灰",0x486174,0xadcbe2}
}};

constexpr Color blend(Color a,Color b,unsigned pct){
    auto channel=[=](unsigned shift){
        return ((((a>>shift)&255)*(100-pct)+((b>>shift)&255)*pct+50)/100)<<shift;
    };
    return channel(16)|channel(8)|channel(0);
}
constexpr Theme palette(unsigned index,bool night){
    const auto& a=accents[index<accents.size()?index:0];
    Theme t=night?dark:light;
    t.primary=night?a.dark:a.light;
    t.onPrimary=night?blend(0x09090c,a.light,35):0xffffff;
    t.selected=night?blend(0x18171b,a.light,58):blend(0xffffff,a.dark,44);
    t.onSelected=night?blend(0xffffff,a.dark,42):blend(0x101012,a.light,76);
    t.bg=night?blend(0x111114,a.light,8):blend(0xfafafa,a.dark,7);
    t.surface=night?blend(0x1b1b1f,a.light,9):0xffffff;
    t.field=night?blend(0x27272b,a.light,12):blend(0xf3f3f5,a.light,5);
    t.hover=night?blend(t.surface,a.light,21):blend(t.surface,a.dark,24);
    t.text=night?blend(0xf2f2f3,a.dark,10):blend(0x171719,a.light,9);
    t.divider=night?blend(0x333336,a.light,11):blend(0xeeeeee,a.light,4);
    t.outline=night?blend(0x56555b,a.light,17):blend(0xcccccf,a.light,6);
    t.muted=night?blend(0xc5c5c9,a.dark,12):blend(0x616166,a.light,11);
    return t;
}
}
