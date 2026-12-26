// Match the production target: Win32 min/max macros must not shadow std::min/max.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "psd_quick_edit.h"
#include "psd_text_core.h"
#include "psd_layer_view_preferences.h"
#include "psd_preview_occlusion.h"
#include "psd_viewport_compositor.h"
#include "image_replace_win.h"
#include "psd_batch_package.h"
#include "text_rasterizer_win.h"
#include <dwrite.h>
#include "../../../src/performance_metrics.h"
#include "../../../src/editor_shell_theme.h"
#include "../../../src/ui/numeric_scrub_edit.h"
#include <commctrl.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <dwmapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <oleidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <mutex>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <vector>

namespace {
void a16(std::vector<uint8_t>& o, uint16_t v){
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    o.push_back(static_cast<uint8_t>(v & 0xffu));
}
void a32(std::vector<uint8_t>& o, uint32_t v){
    o.push_back(static_cast<uint8_t>((v >> 24) & 0xffu));
    o.push_back(static_cast<uint8_t>((v >> 16) & 0xffu));
    o.push_back(static_cast<uint8_t>((v >> 8) & 0xffu));
    o.push_back(static_cast<uint8_t>(v & 0xffu));
}
void str(std::vector<uint8_t>& o, const char* s){ while(*s) o.push_back(static_cast<uint8_t>(*s++)); }
void u16be(std::vector<uint8_t>& o, const std::u16string& s){ for(char16_t c:s){ o.push_back(static_cast<uint8_t>((c>>8)&255)); o.push_back(static_cast<uint8_t>(c&255)); } }
std::vector<uint8_t> engineLiteral(const std::u16string& s){
    std::vector<uint8_t> raw{0xfe,0xff}; u16be(raw,s); std::vector<uint8_t> out;
    for(auto c:raw){ if(c=='('||c==')'||c=='\\') out.push_back('\\'); out.push_back(c); }
    return out;
}
void block(std::vector<uint8_t>& o, const char* key, const std::vector<uint8_t>& d, std::size_t alignment=2){
    str(o,"8BIM"); str(o,key); a32(o,static_cast<uint32_t>(d.size())); o.insert(o.end(),d.begin(),d.end());
    const std::size_t pad = alignment <= 1 ? 0 : (alignment - (d.size() % alignment)) % alignment;
    for(std::size_t i=0;i<pad;++i) o.push_back(0);
}
std::vector<uint8_t> makeTySh(const std::u16string& text, const std::u16string& primaryFont, uint32_t textIndex, bool identityTransform = false){
    std::vector<uint8_t> t(56,0);
    if(identityTransform){
        // Big-endian doubles xx=yy=1. A zero scale is deliberately rejected
        // by the production text rasterizer as a degenerate transform.
        t[2]=t[26]=0x3f; t[3]=t[27]=0xf0;
    }
    str(t,"Txt TEXT"); a32(t,static_cast<uint32_t>(text.size()+1)); u16be(t,text); a16(t,0);
    std::vector<uint8_t> e;
    str(e,"/EngineDict << /Editor << /Text ("); auto et=engineLiteral(text + u"\r"); e.insert(e.end(),et.begin(),et.end());
    str(e,") >> /ParagraphRun << /RunLengthArray [ "); str(e,std::to_string(text.size()+1).c_str());
    str(e," ] /RunArray [ << /ParagraphSheet << /Properties << /Justification 0 >> >> >> ] >> >> ");
    str(e,"/StyleRun << /RunLengthArray [ "); str(e,std::to_string(text.size()+1).c_str());
    str(e," ] /RunArray [ << /StyleSheet << /StyleSheetData << /Font 0 /FontSize 24.0 /AutoLeading false /Leading 30.0 /FillColor << /Type 1 /Values [ 1 1 1 1 ] >> >> >> >> ] >> >> ");
    str(e,"/Rendered << /Shapes << /Children [ << /ShapeType 1 /Cookie << /Photoshop << /BoxBounds [ 0.0 0.0 200.0 100.0 ] >> >> >> ] >> >> ");
    str(e,"/ResourceDict << /FontSet [ << /Name (");
    auto fn=engineLiteral(primaryFont); e.insert(e.end(),fn.begin(),fn.end());
    str(e,") /Script 0 /FontType 2 /Synthetic 0 >> << /Name (");
    auto unused=engineLiteral(u"AdobeHeitiStd-Regular"); e.insert(e.end(),unused.begin(),unused.end());
    str(e,") /Script 0 /FontType 2 /Synthetic 0 >> ] /TheNormalStyleSheet 0 /StyleSheetSet [ << /StyleSheetData << /Font 0 >> >> ] >> ");
    str(e,"/DocumentResources << /FontSet [ << /Name (");
    e.insert(e.end(),fn.begin(),fn.end());
    str(e,") /Script 0 /FontType 2 /Synthetic 0 >> << /Name (");
    e.insert(e.end(),unused.begin(),unused.end());
    str(e,") /Script 0 /FontType 2 /Synthetic 0 >> ] >> >>");
    str(t,"TextIndexlong"); a32(t,textIndex);
    str(t,"EngineDatatdta"); a32(t,static_cast<uint32_t>(e.size())); t.insert(t.end(),e.begin(),e.end());
    return t;
}

std::vector<uint8_t> makeLayerRecord(const char* name, const std::vector<uint8_t>& tysh){
    std::vector<uint8_t> rec;
    for(int i=0;i<4;++i)a32(rec,0);
    a16(rec,0);
    str(rec,"8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
    std::vector<uint8_t> extra; a32(extra,0); a32(extra,0);
    const std::size_t nameLen=std::char_traits<char>::length(name);
    extra.push_back(static_cast<uint8_t>(nameLen)); for(std::size_t i=0;i<nameLen;++i) extra.push_back(static_cast<uint8_t>(name[i]));
    while(extra.size()%4) extra.push_back(0);
    block(extra,"TySh",tysh,2);
    a32(rec,static_cast<uint32_t>(extra.size())); rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}

std::vector<uint8_t> txt2FontResource(const std::u16string& name){
    std::vector<uint8_t> o;
    str(o,"<< /0 << /99 /CoolTypeFont /0 << /0 (");
    auto n=engineLiteral(name); o.insert(o.end(),n.begin(),n.end());
    str(o,") /2 1 >> >> >>");
    return o;
}
std::vector<uint8_t> txt2TextObject(const std::u16string& text, int fontIndex){
    const auto full=text+u"\r";
    std::vector<uint8_t> o;
    str(o,"<< /0 << /0 ("); auto t=engineLiteral(full); o.insert(o.end(),t.begin(),t.end());
    str(o,") /5 << /0 [ << /0 << /0 << >> >> /1 "); str(o,std::to_string(full.size()).c_str());
    str(o," >> ] >> /6 << /0 [ << /0 << /0 << /6 << /0 "); str(o,std::to_string(fontIndex).c_str());
    str(o," /1 24.0 >> >> >> /1 "); str(o,std::to_string(full.size()).c_str());
    str(o," >> ] >> /10 << >> >> /1 << /0 [ << /0 0 >> ] /2 [ << /99 /PC /5 0 >> ] >> >>");
    return o;
}
std::vector<uint8_t> makeTxt2(){
    std::vector<uint8_t> o;
    str(o," /98 << /0 7 >> /0 << /1 << /0 [ ");
    for(const auto& name:{std::u16string(u"ArialMT"),std::u16string(u"AdobeHeitiStd-Regular"),std::u16string(u"TimesNewRomanPSMT")}){
        auto f=txt2FontResource(name); o.insert(o.end(),f.begin(),f.end()); o.push_back(' ');
    }
    str(o,"] >> >> /1 << /0 << >> /1 [ ");
    auto a=txt2TextObject(u"Hello",0); o.insert(o.end(),a.begin(),a.end()); o.push_back(' ');
    auto b=txt2TextObject(u"Other",2); o.insert(o.end(),b.begin(),b.end());
    str(o," ] >>");
    return o;
}
std::vector<uint8_t> makeNamedTxt2(const std::u16string& text){
    const auto full=text+u"\r";
    std::vector<uint8_t> o;
    str(o," /TextObjects [ << /Model << /Text (");
    auto value=engineLiteral(full); o.insert(o.end(),value.begin(),value.end());
    str(o,") /ParagraphRun << /RunArray [ << /Length ");
    str(o,std::to_string(full.size()).c_str());
    str(o," >> ] >> /StyleRun << /RunArray [ << /Length ");
    str(o,std::to_string(full.size()).c_str());
    str(o," >> ] >> >> >> ]");
    return o;
}
std::vector<uint8_t> makeRasterLayerRecord(const char* name, const std::vector<uint8_t>& tysh, int w, int h);
std::vector<uint8_t> makeNamedTxt2Psd(){
    constexpr int w=8,h=4;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,100); a32(b,100); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto rec=makeRasterLayerRecord("NamedText",makeTySh(u"Hello",u"ArialMT",0),w,h);
    std::vector<uint8_t> li; a16(li,1); li.insert(li.end(),rec.begin(),rec.end());
    for(int c=0;c<4;++c){
        a16(li,0);
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) li.push_back(c==0 && x>=1 && x<=6 && y>=1 && y<=2 ? 255 : 0);
    }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    auto txt2=makeNamedTxt2(u"Hello"); block(lm,"Txt2",txt2,4);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    a16(b,0);
    for(int c=0;c<4;++c) for(int y=0;y<100;++y) for(int x=0;x<100;++x)
        b.push_back(c==3 ? 255 : static_cast<uint8_t>(40+c*40));
    return b;
}
std::vector<uint8_t> makePsd(){
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,3); a32(b,100); a32(b,100); a16(b,8); a16(b,3);
    a32(b,0);
    a32(b,0);

    auto recA=makeLayerRecord("TextA", makeTySh(u"Hello", u"ArialMT", 0));
    auto recB=makeLayerRecord("TextB", makeTySh(u"Other", u"TimesNewRomanPSMT", 1));
    std::vector<uint8_t> li; a16(li,2); li.insert(li.end(),recA.begin(),recA.end()); li.insert(li.end(),recB.begin(),recB.end()); if(li.size()&1)li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    block(lm,"Patt",{},4);
    auto txt2=makeTxt2(); block(lm,"Txt2",txt2,4);
    std::vector<uint8_t> lnk2{9,8,7,6}; block(lm,"lnk2",lnk2,4);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    a16(b,0);
    return b;
}

std::vector<uint8_t> makeRasterLayerRecord(const char* name, const std::vector<uint8_t>& tysh, int w, int h){
    std::vector<uint8_t> rec;
    a32(rec,10); a32(rec,20); a32(rec,static_cast<uint32_t>(10+h)); a32(rec,static_cast<uint32_t>(20+w));
    a16(rec,4);
    const uint32_t rawLen = static_cast<uint32_t>(2 + w*h);
    for(int16_t id : {int16_t(-1),int16_t(0),int16_t(1),int16_t(2)}){
        a16(rec,static_cast<uint16_t>(id));
        a32(rec,rawLen);
    }
    str(rec,"8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
    std::vector<uint8_t> extra; a32(extra,0); a32(extra,0);
    const std::size_t nameLen=std::char_traits<char>::length(name);
    extra.push_back(static_cast<uint8_t>(nameLen)); for(std::size_t i=0;i<nameLen;++i) extra.push_back(static_cast<uint8_t>(name[i]));
    while(extra.size()%4) extra.push_back(0);
    block(extra,"TySh",tysh,2);
    a32(rec,static_cast<uint32_t>(extra.size())); rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}
std::vector<uint8_t> makePlainRasterLayerRecord(const char* name, int w, int h, bool smart,
    uint32_t lockFlags, bool shape, uint8_t clipping, const std::vector<uint8_t>& extraBlocks);

std::vector<uint8_t> makeRasterPsd(bool twoTextLayers = false, bool batchImages = false){
    constexpr int w=8,h=4;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,100); a32(b,100); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto firstTySh=makeTySh(u"Hello",u"ArialMT",0,twoTextLayers);
    firstTySh[1]=1;
    auto rec=makeRasterLayerRecord("RasterText",firstTySh,w,h);
    auto background=makePlainRasterLayerRecord("Background",100,100,false,0,false,0,{});
    std::fill_n(background.begin(),16,uint8_t{0}); background[11]=100; background[15]=100;
    std::vector<uint8_t> li; a16(li,static_cast<uint16_t>(2 + (twoTextLayers ? 1 : 0) + (batchImages ? 4 : 0)));
    li.insert(li.end(),background.begin(),background.end());
    li.insert(li.end(),rec.begin(),rec.end());
    if(twoTextLayers){
        auto secondTySh=makeTySh(u"Other",u"TimesNewRomanPSMT",1,true);
        secondTySh[1]=1;
        const auto second=makeRasterLayerRecord("OtherText",secondTySh,w,h);
        li.insert(li.end(),second.begin(),second.end());
    }
    if (batchImages) {
        for (const char* name : {"BatchImageA", "BatchImageB", "BatchImageC", "BatchLocked"}) {
            const uint32_t lock = std::string(name) == "BatchLocked" ? 2u : 0u;
            const auto image = makePlainRasterLayerRecord(name, w, h, false, lock, false, 0, {});
            li.insert(li.end(), image.begin(), image.end());
        }
    }
    for (const uint8_t value : std::array<uint8_t,4>{255,40,80,120}) {
        a16(li,0); li.insert(li.end(),100u*100u,value);
    }
    for(int layer=0;layer<(twoTextLayers ? 2 : 1);++layer) for(int c=0;c<4;++c){
        a16(li,0);
        for(int y=0;y<h;++y){
            for(int x=0;x<w;++x){
                uint8_t v=0;
                if(c==0 && x>=1 && x<=6 && y>=1 && y<=2) v=255;
                li.push_back(v);
            }
        }
    }
    if (batchImages) {
        for (int layer = 0; layer < 4; ++layer) for (int channel = 0; channel < 4; ++channel) {
            a16(li, 0);
            const uint8_t value = channel == 0 ? 255 : static_cast<uint8_t>(30 + layer * 50 + channel * 10);
            li.insert(li.end(), w * h, value);
        }
    }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    auto txt2=makeTxt2(); block(lm,"Txt2",txt2,4);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    // The saved merge contains the original text over the image background.
    // The last plane is auxiliary for a positive layer count.
    a16(b,0);
    for(int c=0;c<4;++c){
        for(int y=0;y<100;++y){
            for(int x=0;x<100;++x){
                const bool glyph = x>=21 && x<=26 && y>=11 && y<=12;
                uint8_t v = c==3 ? 255 : glyph ? 0 : static_cast<uint8_t>((c+1)*40);
                b.push_back(v);
            }
        }
    }
    return b;
}

std::vector<uint8_t> makeRasterLayerRecord16(const char* name, const std::vector<uint8_t>& tysh, int w, int h){
    std::vector<uint8_t> rec;
    a32(rec,10); a32(rec,20); a32(rec,static_cast<uint32_t>(10+h)); a32(rec,static_cast<uint32_t>(20+w));
    a16(rec,4);
    const uint32_t rawLen = static_cast<uint32_t>(2 + w*h*2);
    for(int16_t id : {int16_t(-1),int16_t(0),int16_t(1),int16_t(2)}){
        a16(rec,static_cast<uint16_t>(id));
        a32(rec,rawLen);
    }
    str(rec,"8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
    std::vector<uint8_t> extra; a32(extra,0); a32(extra,0);
    const std::size_t nameLen=std::char_traits<char>::length(name);
    extra.push_back(static_cast<uint8_t>(nameLen)); for(std::size_t i=0;i<nameLen;++i) extra.push_back(static_cast<uint8_t>(name[i]));
    while(extra.size()%4) extra.push_back(0);
    block(extra,"TySh",tysh,2);
    a32(rec,static_cast<uint32_t>(extra.size())); rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}

std::vector<uint8_t> makeRasterPsd16(){
    constexpr int w=8,h=4;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,100); a32(b,100); a16(b,16); a16(b,3);
    a32(b,0); a32(b,0);
    auto rec=makeRasterLayerRecord16("RasterText16",makeTySh(u"Hello",u"ArialMT",0),w,h);
    std::vector<uint8_t> li; a16(li,1); li.insert(li.end(),rec.begin(),rec.end());
    for(int c=0;c<4;++c){
        a16(li,0);
        for(int y=0;y<h;++y){
            for(int x=0;x<w;++x){
                uint8_t v=0;
                if(c==0 && x>=1 && x<=6 && y>=1 && y<=2) v=255;
                // 16-bit big-endian v*257 => [v,v].
                li.push_back(v); li.push_back(v);
            }
        }
    }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    auto txt2=makeTxt2(); block(lm,"Txt2",txt2,4);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    // Composite bytes are not needed by the 16-bit text-raster test because
    // embedded-thumbnail refresh intentionally remains 8-bit-only.
    a16(b,0);
    return b;
}

std::vector<uint8_t> makePlainRasterLayerRecord(const char* name, int w, int h, bool smart=false,
    uint32_t lockFlags=0, bool shape=false, uint8_t clipping=0, const std::vector<uint8_t>& extraBlocks={}){
    std::vector<uint8_t> rec;
    a32(rec,5); a32(rec,6); a32(rec,static_cast<uint32_t>(5+h)); a32(rec,static_cast<uint32_t>(6+w));
    a16(rec,4);
    const uint32_t rawLen = static_cast<uint32_t>(2 + w*h);
    for(int16_t id : {int16_t(-1),int16_t(0),int16_t(1),int16_t(2)}){
        a16(rec,static_cast<uint16_t>(id)); a32(rec,rawLen);
    }
    str(rec,"8BIMnorm"); rec.push_back(255); rec.push_back(clipping); rec.push_back(0); rec.push_back(0);
    std::vector<uint8_t> extra; a32(extra,0); a32(extra,0);
    const std::size_t nameLen=std::char_traits<char>::length(name);
    extra.push_back(static_cast<uint8_t>(nameLen));
    for(std::size_t i=0;i<nameLen;++i) extra.push_back(static_cast<uint8_t>(name[i]));
    while(extra.size()%4) extra.push_back(0);
    if(smart) block(extra,"SoLd",std::vector<uint8_t>{1,2,3,4},2);
    if(shape){
        block(extra,"SoCo",std::vector<uint8_t>{1},2);
        block(extra,"vmsk",std::vector<uint8_t>{1,2,3,4},2);
    }
    if(lockFlags!=0){
        std::vector<uint8_t> lspfData;
        a32(lspfData, lockFlags);
        block(extra,"lspf",lspfData,2);
    }
    extra.insert(extra.end(), extraBlocks.begin(), extraBlocks.end());
    a32(rec,static_cast<uint32_t>(extra.size())); rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}
std::vector<uint8_t> makeClippedImagesPsd(){
    constexpr int docW=20,docH=20;
    constexpr int bw=4,bh=3,cw=2,ch=1;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,docH); a32(b,docW); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto base=makePlainRasterLayerRecord("Base",bw,bh);
    auto child=makePlainRasterLayerRecord("Clipped",cw,ch,false,0,false,1);
    std::vector<uint8_t> li; a16(li,2); li.insert(li.end(),base.begin(),base.end()); li.insert(li.end(),child.begin(),child.end());
    // Channel image data follows the layer record order (base, clipped child).
    const int dims[2][2]={{bw,bh},{cw,ch}};
    for(int layer=0;layer<2;++layer) for(int c=0;c<4;++c){
        a16(li,0);
        for(int y=0;y<dims[layer][1];++y) for(int x=0;x<dims[layer][0];++x)
            li.push_back(c==0?255:static_cast<uint8_t>(30+c*40+layer*10));
    }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    a16(b,0);
    for(int c=0;c<4;++c) for(int y=0;y<docH;++y) for(int x=0;x<docW;++x)
        b.push_back(c==3?255:static_cast<uint8_t>(70+c*30));
    return b;
}
std::vector<uint8_t> makePlainRasterPsd(bool smart=false, bool mergedRle=false, uint32_t lockFlags=0,
    bool shape=false, const std::vector<uint8_t>& extraBlocks={}){
    constexpr int w=4,h=3;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,20); a32(b,20); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto rec=makePlainRasterLayerRecord("Photo",w,h,smart,lockFlags,shape,0,extraBlocks);
    std::vector<uint8_t> li; a16(li,1); li.insert(li.end(),rec.begin(),rec.end());
    for(int c=0;c<4;++c){
        a16(li,0);
        for(int y=0;y<h;++y) for(int x=0;x<w;++x) li.push_back(c==0?255:static_cast<uint8_t>(30+c*40));
    }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    if (!mergedRle) {
        a16(b,0);
        for(int c=0;c<4;++c) for(int y=0;y<20;++y) for(int x=0;x<20;++x) b.push_back(c==3?255:100);
    } else {
        a16(b,1);
        // PSD v1 merged-image RLE has one 16-bit PackBits byte count per
        // channel/row. A constant 20-byte row is encoded as {-19, value}.
        for(int c=0;c<4;++c) for(int y=0;y<20;++y) a16(b,2);
        for(int c=0;c<4;++c) for(int y=0;y<20;++y) {
            b.push_back(static_cast<uint8_t>(static_cast<int8_t>(-19)));
            b.push_back(c==3?255:100);
        }
    }
    return b;
}

std::vector<uint8_t> makeEmbeddedSmartObjectViewportPsd() {
    const auto header = [](uint16_t channels, uint32_t width, uint32_t height) {
        std::vector<uint8_t> bytes;
        str(bytes, "8BPS"); a16(bytes, 1); bytes.insert(bytes.end(), 6, 0);
        a16(bytes, channels); a32(bytes, height); a32(bytes, width);
        a16(bytes, 8); a16(bytes, 3); a32(bytes, 0); a32(bytes, 0);
        return bytes;
    };
    const auto appendU64 = [](std::vector<uint8_t>& bytes, uint64_t value) {
        a32(bytes, static_cast<uint32_t>(value >> 32u));
        a32(bytes, static_cast<uint32_t>(value));
    };
    auto source = header(3, 4, 3);
    a32(source, 0); a16(source, 0);
    for (const uint8_t value : {uint8_t{70}, uint8_t{110}, uint8_t{150}})
        source.insert(source.end(), 12, value);

    std::vector<uint8_t> descriptor;
    str(descriptor, "IdntTEXT"); a32(descriptor, 2); u16be(descriptor, std::u16string{u'S', 0});
    str(descriptor, "TrnfVlLs"); a32(descriptor, 8);
    for (const double value : {6.0, 5.0, 10.0, 5.0, 10.0, 8.0, 6.0, 8.0}) {
        str(descriptor, "doub"); appendU64(descriptor, std::bit_cast<uint64_t>(value));
    }
    str(descriptor, "Wdthdoub"); appendU64(descriptor, std::bit_cast<uint64_t>(4.0));
    str(descriptor, "Hghtdoub"); appendU64(descriptor, std::bit_cast<uint64_t>(3.0));
    std::vector<uint8_t> blocks;
    block(blocks, "SoLd", descriptor);
    std::vector<uint8_t> layerInfo;
    a16(layerInfo, 3);
    for (const char* name : {"First instance", "Second instance", "Different cache"}) {
        const auto record = makePlainRasterLayerRecord(name, 4, 3, false, 0, false, 0, blocks);
        layerInfo.insert(layerInfo.end(), record.begin(), record.end());
    }
    for (const uint8_t red : {uint8_t{70}, uint8_t{70}, uint8_t{71}}) {
        for (const uint8_t value : {uint8_t{255}, red, uint8_t{110}, uint8_t{150}}) {
            a16(layerInfo, 0);
            layerInfo.insert(layerInfo.end(), 12, value);
        }
    }
    std::vector<uint8_t> linkedRecord;
    str(linkedRecord, "liFD"); a32(linkedRecord, 4);
    linkedRecord.insert(linkedRecord.end(), {1, 'S'});
    a32(linkedRecord, 1); u16be(linkedRecord, u"x");
    str(linkedRecord, "8BPS8BIM"); appendU64(linkedRecord, source.size());
    linkedRecord.push_back(0);
    linkedRecord.insert(linkedRecord.end(), source.begin(), source.end());
    std::vector<uint8_t> linkedLayers;
    appendU64(linkedLayers, linkedRecord.size());
    linkedLayers.insert(linkedLayers.end(), linkedRecord.begin(), linkedRecord.end());
    while (linkedLayers.size() % 4u) linkedLayers.push_back(0);

    std::vector<uint8_t> layerAndMask;
    a32(layerAndMask, static_cast<uint32_t>(layerInfo.size()));
    layerAndMask.insert(layerAndMask.end(), layerInfo.begin(), layerInfo.end());
    a32(layerAndMask, 0); block(layerAndMask, "lnk2", linkedLayers, 4);
    auto document = header(3, 20, 20);
    a32(document, static_cast<uint32_t>(layerAndMask.size()));
    document.insert(document.end(), layerAndMask.begin(), layerAndMask.end());
    a16(document, 0);
    document.insert(document.end(), 20u * 20u * 3u, 0);
    return document;
}

std::vector<uint8_t> makeLayerModelPsd() {
    const auto nonRaster = [](const char* name, const std::vector<uint8_t>& blocks) {
        std::vector<uint8_t> layer(16, 0);
        a16(layer, 0);
        str(layer, "8BIMnorm");
        layer.insert(layer.end(), {255, 0, 0, 0});
        std::vector<uint8_t> extra(8, 0);
        const auto size = std::char_traits<char>::length(name);
        extra.push_back(static_cast<uint8_t>(size));
        extra.insert(extra.end(), name, name + size);
        while (extra.size() % 4) extra.push_back(0);
        extra.insert(extra.end(), blocks.begin(), blocks.end());
        a32(layer, static_cast<uint32_t>(extra.size()));
        layer.insert(layer.end(), extra.begin(), extra.end());
        return layer;
    };
    std::vector<uint8_t> marker;
    block(marker, "lsct", {0, 0, 0, 3});
    const auto end = nonRaster("</Layer group>", marker);
    const auto base = makePlainRasterLayerRecord("Base", 2, 1);
    const auto clipped = makePlainRasterLayerRecord("Clipped", 2, 1, false, 0, false, 1);
    marker.clear();
    block(marker, "lsct", {0, 0, 0, 1, '8', 'B', 'I', 'M', 'p', 'a', 's', 's'});
    std::vector<uint8_t> vectorMask;
    a32(vectorMask, 3);
    a32(vectorMask, 2); // unlinked
    a16(vectorMask, 0); a16(vectorMask, 1);
    vectorMask.insert(vectorMask.end(), 22, 0);
    a16(vectorMask, 1); a32(vectorMask, 0xff800000u);
    vectorMask.insert(vectorMask.end(), 20, 0);
    a16(vectorMask, 8); a16(vectorMask, 1);
    vectorMask.insert(vectorMask.end(), 22, 0);
    block(marker, "vmsk", vectorMask);
    block(marker, "iOpa", {128});
    block(marker, "lfx2", {'8', 'B', 'I', 'M', 'D', 'r', 'S', 'h'});
    const auto group = nonRaster("Group", marker);
    std::vector<uint8_t> extra;
    block(extra, "lyid", {0, 0, 0, 42});
    block(extra, "zzzz", {0xde, 0xad, 0xbe});
    extra.back() = 0xa5;
    const auto empty = nonRaster("Empty", extra);
    std::vector<uint8_t> li;
    a16(li, 5);
    for (const auto* layer : {&end, &base, &clipped, &group, &empty})
        li.insert(li.end(), layer->begin(), layer->end());
    for (unsigned channel = 0; channel < 8; ++channel) {
        a16(li, 0);
        li.push_back(channel % 4 == 0 ? 18 : 90);
        li.push_back(channel % 4 == 0 ? 220 : 90);
    }
    if (li.size() % 2) li.push_back(0);
    std::vector<uint8_t> lm;
    a32(lm, static_cast<uint32_t>(li.size()));
    lm.insert(lm.end(), li.begin(), li.end());
    a32(lm, 0);
    std::vector<uint8_t> file;
    str(file, "8BPS");
    a16(file, 1);
    file.insert(file.end(), 6, 0);
    a16(file, 3);
    a32(file, 20);
    a32(file, 20);
    a16(file, 8);
    a16(file, 3);
    a32(file, 0);
    a32(file, 0);
    a32(file, static_cast<uint32_t>(lm.size()));
    file.insert(file.end(), lm.begin(), lm.end());
    a16(file, 0);
    file.insert(file.end(), 20 * 20 * 3, 100);
    return file;
}

// An exact two-layer RGB fixture, with a nonuniform background and glyph RGB.
std::vector<uint8_t> makeTextTranslationPsd(bool mismatch = false, bool locked = false) {
    constexpr int w=32, h=24, tw=8, th=4;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0);
    a16(b,3); a32(b,h); a32(b,w); a16(b,8); a16(b,3); a32(b,0); a32(b,0);
    auto tysh=makeTySh(u"Move",u"ArialMT",0,true); tysh[1]=1;
    auto text=makeRasterLayerRecord("MoveText",tysh,tw,th);
    auto bg=makePlainRasterLayerRecord("Background",w,h);
    // Replace the fixture helper's offset rectangle with the full canvas.
    std::fill_n(bg.begin(),16,uint8_t{0}); bg[11]=h; bg[15]=w;
    std::vector<uint8_t> li; a16(li,2); li.insert(li.end(),bg.begin(),bg.end()); li.insert(li.end(),text.begin(),text.end());
    auto glyph=[](int c,int x,int y)->uint8_t { return c==0 ? (x>=1 && x<=6 && y>=1 && y<=2 ? 255 : 0) : static_cast<uint8_t>(20+c*30+x*7+y); };
    auto background=[](int c,int x,int y)->uint8_t { return c==0 ? 255 : static_cast<uint8_t>((c*20+x*3+y*7)&255); };
    for(int c=0;c<4;++c) { a16(li,0); for(int y=0;y<h;++y) for(int x=0;x<w;++x) li.push_back(background(c,x,y)); }
    for(int c=0;c<4;++c) { a16(li,0); for(int y=0;y<th;++y) for(int x=0;x<tw;++x) li.push_back(glyph(c,x,y)); }
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    if(locked) block(lm,"Txt2",makeTxt2(),4); // unsynchronized document text metadata must gate movement
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end()); a16(b,0);
    for(int c=1;c<=3;++c) for(int y=0;y<h;++y) for(int x=0;x<w;++x) {
        const int gx=x-20, gy=y-10;
        uint8_t value=background(c,x,y);
        if(gx>=0 && gx<tw && gy>=0 && gy<th && glyph(0,gx,gy)) value=glyph(c,gx,gy);
        if(mismatch && c==1 && x==21 && y==11) value^=0x40;
        b.push_back(value);
    }
    return b;
}

void write(const std::filesystem::path&p,const std::vector<uint8_t>&d){std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(d.data()),d.size());}

void TestLayerModel() {
    using Operation = psdtext::LayerOperation;
    const auto in = std::filesystem::temp_directory_path() / "psd_layer_model_in.psd";
    const auto out = std::filesystem::temp_directory_path() / "psd_layer_model_out.psd";
    write(in, makeLayerModelPsd());
    auto document = psdtext::Document::load(in);
    const auto base = document.layerRecordInfo(1);
    const auto child = document.layerRecordInfo(2);
    const auto group = document.layerRecordInfo(3);
    const auto empty = document.layerRecordInfo(4);
    assert(base.parent_index == 3u && child.parent_index == 3u);
    assert(!base.clipping_base_index && child.clipping_base_index == 1u);
    assert(base.has_alpha && base.bounds.left == 6 && base.bounds.right == 8);
    assert(group.kind == psdtext::LayerKind::Group && group.blend_mode == "pass");
    assert(group.fill_opacity == 128 && group.has_vector_mask && group.has_layer_effects);
    const auto metadata = document.layerMetadata(3);
    assert(metadata.vector_mask && metadata.vector_mask->valid && !metadata.vector_mask->linked_to_layer);
    assert(metadata.vector_mask->initial_fill && metadata.vector_mask->paths.size() == 1);
    assert(metadata.vector_mask->paths[0].knots[0].coordinates[0] == -0.5);
    assert((metadata.effect_names == std::vector<std::string>{"Drop Shadow"}));
    assert(empty.kind == psdtext::LayerKind::Empty && empty.photoshop_id == 42u && empty.stable_id == 43);
    assert(empty.image_index);
    const auto rgba = document.imageLayerRawRaster(*base.image_index);
    assert(rgba && rgba->rgba[3] == 18 && rgba->rgba[7] == 220);
    const auto groupTargets = document.operationTargets(3, Operation::MoveGroup);
    const auto linkedTargets = document.operationTargets(1, Operation::MoveLinked);
    assert((groupTargets == std::vector<std::size_t>{3, 1, 2}));
    assert((linkedTargets == std::vector<std::size_t>{1, 2}));
    std::string reason;
    assert(document.operationCovers(1, Operation::MoveLinked, linkedTargets, linkedTargets, reason));
    assert(!document.operationCovers(1, Operation::MoveLinked, linkedTargets, {1, 2, 4}, reason));
    assert(!reason.empty());
    const auto import = document.operationCapability(4, Operation::ImportContent);
    assert(import.canPreview && import.canCommitEdit && import.canSavePSD && import.canExportFlattened);
    assert(document.operationCapability(4, Operation::Rename).canCommitEdit);
    const auto scale = document.operationCapability(4, Operation::TextGeometryScale);
    assert(!scale.canPreview && !scale.canCommitEdit && !scale.canSavePSD && !scale.canExportFlattened);
    assert(!scale.commitReason.empty());
    assert(!document.operationCapability(4, Operation::MoveContainer).canCommitEdit);
    document.setImageLayerName(*empty.image_index, "Imported");
    const psdtext::LayerBounds importBounds{0, -1, 1, 1};
    document.setImageLayerBounds(*empty.image_index, importBounds.top, importBounds.left,
                                 importBounds.bottom, importBounds.right);
    const psdtext::ImageRaster importedPixels{2, 1, {20, 30, 40, 50, 60, 70, 80, 90}};
    document.setImageRaster(*empty.image_index, importedPixels);
    assert(document.operationCapability(4, Operation::MoveContainer).canCommitEdit);
    auto merged = document.mergedCompositePreview(0, reason);
    assert(merged && merged->rgb[0] == 100 && merged->rgb[3] == 100);
    assert(psdtext::CompositeImportedTopLayer(*merged, importedPixels, importBounds, 255, 1.0, 1.0));
    assert(merged->rgb[0] == 86 && merged->rgb[1] == 89 && merged->rgb[2] == 93 && merged->rgb[3] == 100);
    bool rejected = false;
    try {
        document.saveAs(out, {}, true);
    } catch (const std::exception& e) {
        rejected = std::string_view(e.what()).find("requires a refreshed merged composite") != std::string_view::npos;
    }
    assert(rejected && !std::filesystem::exists(out));
    const auto encoder = [](const std::vector<uint8_t>&, uint32_t, uint32_t) {
        return std::vector<uint8_t>{0xff, 0xd8, 0xff, 0xd9};
    };
    const auto report = document.saveAs(out, encoder, true, &*merged);
    assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
    const auto saved = psdtext::Document::load(out);
    const auto imported = saved.layerRecordInfo(4);
    assert(imported.name_utf8 == "Imported" && imported.stable_id == empty.stable_id);
    assert(imported.kind == psdtext::LayerKind::Raster && imported.has_alpha);
    assert(imported.bounds.top == 0 && imported.bounds.left == -1);
    assert(saved.mergedCompositePreview(0, reason)->rgb == merged->rgb);
    assert(saved.imageLayerRawRaster(*imported.image_index)->rgba == importedPixels.rgba);
    const auto& blocks = saved.layerAdditionalBlocks(4);
    const auto unknown = std::find_if(blocks.begin(), blocks.end(), [](const auto& entry) { return entry.key == "zzzz"; });
    assert(unknown != blocks.end() && unknown->signature == "8BIM" && unknown->length_bytes == 4);
    assert((unknown->data == std::vector<uint8_t>{0xde, 0xad, 0xbe}));
    assert((unknown->padding == std::vector<uint8_t>{0xa5}));
    std::filesystem::remove(in);
    std::filesystem::remove(out);
}

std::vector<uint8_t> read(const std::filesystem::path&p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
bool contains(const std::vector<uint8_t>&d,const std::string&s){return std::search(d.begin(),d.end(),s.begin(),s.end())!=d.end();}
bool containsBytes(const std::vector<uint8_t>&d,const std::vector<uint8_t>&s){return std::search(d.begin(),d.end(),s.begin(),s.end())!=d.end();}

// Full-resolution visual save uses one RGB raster for both merged pixels and
// thumbnail input. Verify raw/RLE files independently of the Win32 renderer.
void testRefreshedMergedComposite(const std::filesystem::path& in,
                                  const std::filesystem::path& out) {
    const auto originalBytes = read(in);
    auto document = psdtext::Document::load(in);
    assert(document.supportsCompositeRefresh());
    std::string note;
    auto full = document.mergedCompositePreview(0, note);
    assert(full && full->width == 20 && full->height == 20);
    const auto originalLayer = document.imageLayerRaster(0);
    assert(originalLayer);
    auto replacement = *originalLayer;
    for (size_t i = 0; i < replacement.rgba.size(); i += 4) {
        replacement.rgba[i] = 210;
        replacement.rgba[i + 1] = 31;
        replacement.rgba[i + 2] = 89;
    }
    document.setImageRaster(0, replacement);
    // Nonuniform full raster exercises PackBits literal and repeated rows.
    for (size_t i = 0; i < full->rgb.size(); ++i)
        full->rgb[i] = static_cast<uint8_t>((i * 17u + 29u) & 255u);
    const auto expected = full->rgb;
    bool encoded = false;
    const psdtext::JpegEncoder encoder = [&](const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
        assert(w == full->width && h == full->height && rgb == expected);
        encoded = true;
        return std::vector<uint8_t>{0xff, 0xd8, 0xff, 0xd9}; // stub; WIC JPEG exercised on Windows
    };
    const auto report = document.saveAs(out, encoder, false, &*full);
    assert(encoded && report.merged_composite_refreshed && report.thumbnail_refreshed);
    auto reopened = psdtext::Document::load(out);
    const auto actual = reopened.mergedCompositePreview(0, note);
    assert(actual && actual->rgb == expected);
    const auto savedLayer = reopened.imageLayerRaster(0);
    assert(savedLayer && savedLayer->rgba == replacement.rgba);
    const auto savedBytes = read(out);
    assert(containsBytes(savedBytes, {'8','B','I','M',0x04,0x0c}));
    // Preserve the exact original auxiliary plane (raw bytes or compressed rows).
    const size_t extraBytes = in.filename().wstring().find(L"rle") != std::wstring::npos ? 40u : 400u;
    assert(std::equal(originalBytes.end() - extraBytes, originalBytes.end(), savedBytes.end() - extraBytes));

    // Refuse non-native or transparent output and encoder failure before file creation.
    const auto rejectPath = out.parent_path() / (out.stem().wstring() + L"-reject.psd");
    std::filesystem::remove(rejectPath);
    auto expectRejected = [&](const psdtext::RgbRaster& raster, const psdtext::JpegEncoder& enc) {
        auto fresh = psdtext::Document::load(in);
        fresh.setImageRaster(0, replacement);
        bool rejected = false;
        try { fresh.saveAs(rejectPath, enc, false, &raster); }
        catch (const std::exception&) { rejected = true; }
        assert(rejected && !std::filesystem::exists(rejectPath));
    };
    auto invalid = *full;
    --invalid.width;
    expectRejected(invalid, encoder);
    invalid = *full;
    invalid.alpha.assign(static_cast<size_t>(full->width) * full->height, 255);
    invalid.alpha[0] = 0;
    expectRejected(invalid, encoder);
    expectRejected(*full, [](const auto&, uint32_t, uint32_t) { return std::vector<uint8_t>{}; });
    expectRejected(*full, {});
    std::filesystem::remove(out);
}

// S0 core regressions: named Txt2 run offsets, translation+raster bounds,
// multi-edit composite proof, and shape-layer capability classification.
void testCoreS0Part1Regressions() {
    const auto dir=std::filesystem::temp_directory_path();
    const auto namedIn=dir/"qiewer_s0_named_txt2_in.psd";
    const auto namedOut=dir/"qiewer_s0_named_txt2_out.psd";
    write(namedIn, makeNamedTxt2Psd());
    {
        auto doc=psdtext::Document::load(namedIn);
        assert(doc.textLayerCount()==1 && doc.textLayer(0).text_utf8=="Hello");
        doc.setText(0,"Longer text"); // 6 -> 12 UTF-16 units with terminal CR.
        doc.saveAs(namedOut);
        const auto saved=read(namedOut);
        const std::string paragraph="/ParagraphRun << /RunArray [ << /Length 12 >> ] >>";
        const std::string style="/StyleRun << /RunArray [ << /Length 12 >> ] >>";
        assert(contains(saved,paragraph));
        assert(contains(saved,style));
        auto reopened=psdtext::Document::load(namedOut);
        assert(reopened.textLayerCount()==1 && reopened.textLayer(0).text_utf8=="Longer text");
    }

    const auto translatedRasterIn=dir/"qiewer_s0_translation_raster_in.psd";
    const auto translatedRasterOut=dir/"qiewer_s0_translation_raster_out.psd";
    write(translatedRasterIn, makeRasterPsd());
    {
        auto doc=psdtext::Document::load(translatedRasterIn);
        assert(doc.supportsTextTranslation(0));
        doc.setTextTranslation(0,3,2);
        psdtext::RasterizedText rr;
        rr.left=30; rr.top=40; rr.right=36; rr.bottom=43;
        rr.local_ink_left=1; rr.local_ink_top=0; rr.local_ink_right=5; rr.local_ink_bottom=3;
        rr.red=12; rr.green=34; rr.blue=56; rr.line_count=2;
        rr.alpha={0,0,255,255,0,0, 0,255,255,255,255,0, 0,0,255,255,0,0};
        doc.setRasterizedText(0,std::move(rr));
        std::string note;
        auto composite=doc.editedTextCompositePreview(0,note);
        assert(composite);
        auto unsavedDoc=doc;
        const auto report=doc.saveAs(translatedRasterOut,
            [](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};},
            false,&*composite);
        assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
        auto reopened=psdtext::Document::load(translatedRasterOut);
        const auto bounds=reopened.textLayerBounds(0);
        assert(bounds && (*bounds)[0]==42 && (*bounds)[1]==33 &&
            (*bounds)[2]==45 && (*bounds)[3]==39);
        const auto reopenedGlyph=reopened.textLayerRaster(0);
        assert(reopenedGlyph && reopenedGlyph->left==33 && reopenedGlyph->top==42 &&
            reopenedGlyph->right==39 && reopenedGlyph->bottom==45 &&
            reopenedGlyph->raster.rgba.size()==6u*3u*4u);
        const auto reopenedMerged=reopened.mergedCompositePreview(0,note);
        assert(reopenedMerged && reopenedMerged->rgb==composite->rgb);

        // Full text-domain verification must reject a corrupted multi-edit
        // composite without creating the destination.
        auto corrupted=*composite;
        corrupted.rgb[corrupted.rgb.size()/2]^=0x5A;
        const auto rejectedPath=translatedRasterOut.parent_path()/
            "qiewer_s0_translation_raster_rejected.psd";
        std::error_code ignored;
        std::filesystem::remove(rejectedPath,ignored);
        bool rejected=false;
        try {
            unsavedDoc.saveAs(rejectedPath,
                [](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};},
                false,&corrupted);
        } catch(const std::exception&) { rejected=true; }
        assert(rejected && !std::filesystem::exists(rejectedPath));
    }

    const auto mixedIn=dir/"qiewer_s0_text_image_mixed_in.psd";
    const auto mixedOut=dir/"qiewer_s0_text_image_mixed_out.psd";
    write(mixedIn, makeTextTranslationPsd());
    {
        auto doc=psdtext::Document::load(mixedIn);
        assert(doc.supportsTextTranslation(0) && doc.imageLayerCount()==1 &&
            doc.imageLayer(0).replace_supported);
        doc.setTextTranslation(0,-4,3);
        std::string note;
        auto translated=doc.editedTextCompositePreview(0,note);
        assert(translated);
        // Mixed image+text save requires the text-domain proof computed before
        // image composition. Omitting it fails closed before creating a file.
        doc.setImageLayerBounds(0,1,0,25,32);
        std::error_code ignored;
        std::filesystem::remove(mixedOut,ignored);
        bool rejected=false;
        try {
            doc.saveAs(mixedOut,
                [](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};},
                false,&*translated);
        } catch(const std::exception&) { rejected=true; }
        assert(rejected && !std::filesystem::exists(mixedOut));
    }
    {
        // Two translated text layers are a multi-edit text-domain composition.
        // Verify the complete recomputation (not a single-layer translated
        // raster), and require tampered composites to fail without publication.
        const auto two=makeRasterPsd(true);
        const auto twoIn=dir/"qiewer_s0_two_text_in.psd";
        const auto twoOut=dir/"qiewer_s0_two_text_out.psd";
        const auto twoBad=dir/"qiewer_s0_two_text_bad.psd";
        write(twoIn,two);
        auto twoDoc=psdtext::Document::load(twoIn);
        assert(twoDoc.textLayerCount()==2 && twoDoc.supportsTextTranslation(0) &&
            twoDoc.supportsTextTranslation(1));
        twoDoc.setTextTranslation(0,2,1);
        twoDoc.setTextTranslation(1,-1,-2);
        std::string note;
        auto expected=twoDoc.editedTextCompositePreview(0,note);
        assert(expected);
        auto unsavedTwo=twoDoc;
        const auto report=twoDoc.saveAs(twoOut,
            [](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};},
            false,&*expected);
        assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
        auto reopened=psdtext::Document::load(twoOut);
        auto saved=reopened.mergedCompositePreview(0,note);
        assert(saved && saved->rgb==expected->rgb);
        auto bad=*expected;
        bad.rgb[bad.rgb.size()/3]^=0x33;
        bool rejected=false;
        try {
            unsavedTwo.saveAs(twoBad,
                [](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};},
                false,&bad);
        } catch(const std::exception&) { rejected=true; }
        assert(rejected && !std::filesystem::exists(twoBad));
        std::filesystem::remove(twoIn); std::filesystem::remove(twoOut);
        std::filesystem::remove(twoBad);
    }

    const auto shapeIn=dir/"qiewer_s0_shape_in.psd";
    write(shapeIn, makePlainRasterPsd(false,false,0,true));
    {
        auto doc=psdtext::Document::load(shapeIn);
        assert(doc.imageLayerCount()==1 && doc.imageLayer(0).shape_layer);
        assert(!doc.imageLayer(0).adjustment_or_fill);
        assert(doc.layerRecordInfo(0).shape_layer && !doc.layerRecordInfo(0).adjustment_or_fill);
        assert(!doc.imageLayer(0).replace_supported);
        assert(doc.imageLayer(0).unsupported_reason.find("shape layer")!=std::string::npos);
        assert(!doc.layerRecordInfo(0).image_replace_supported);
        bool boundsRejected=false;
        try { doc.setImageLayerBounds(0,1,1,4,5); } catch(const std::exception&) { boundsRejected=true; }
        assert(boundsRejected && doc.imageLayer(0).top==5 && doc.imageLayer(0).left==6);
        psdtext::ImageRaster raster;
        raster.width=4; raster.height=3; raster.rgba.assign(48,255);
        bool rasterRejected=false;
        try { doc.setImageRaster(0,raster); } catch(const std::exception&) { rasterRejected=true; }
        assert(rasterRejected);
    }
    std::filesystem::remove(namedIn); std::filesystem::remove(namedOut);
    std::filesystem::remove(translatedRasterIn); std::filesystem::remove(translatedRasterOut);
    std::filesystem::remove(mixedIn); std::filesystem::remove(mixedOut);
    std::filesystem::remove(shapeIn);
}

void testLayerViewPreferences() {
    using namespace qiewer::psdedit;
    const LayerViewPreferences prefs{{0, {1, "price \"label\""}}, {4, {0, ""}}, {7, {-1, "产品\\名称"}}};
    const auto encoded = EncodeLayerViewPreferences("volume:object:version", 8, prefs);
    assert(encoded);
    assert(DecodeLayerViewPreferences(*encoded, "volume:object:version", 8) == prefs);
    assert(!DecodeLayerViewPreferences(*encoded, "changed", 8));
    assert(!DecodeLayerViewPreferences(*encoded, "volume:object:version", 9));
    assert(!DecodeLayerViewPreferences(*encoded + "garbage", "volume:object:version", 8));
    assert(!DecodeLayerViewPreferences("QiewerPsdLayerView1 \"id\" 8 2\n0 1 \"a\"\n0 0 \"b\"\n", "id", 8));
    assert(!EncodeLayerViewPreferences("id", 8, {{8, {1, "x"}}}));
    assert(!EncodeLayerViewPreferences("id", 8, {{0, {2, "x"}}}));
    assert(!EncodeLayerViewPreferences("id", 8, {{0, {1, std::string(513, 'x')}}}));
}

void testPreviewOcclusionGeometry() {
    using namespace qiewer::psdedit;
    const PreviewLayerBounds target{0, 0, 100, 100};
    assert(PreviewLayerBoundsOverlap(target, {50, 50, 150, 150}));
    assert(PreviewLayerBoundsOverlap(target, {-10, -10, 10, 10}));
    assert(!PreviewLayerBoundsOverlap(target, {100, 0, 200, 100}));
    assert(!PreviewLayerBoundsOverlap(target, {0, 100, 100, 200}));
    assert(!PreviewLayerBoundsOverlap(target, {10, 10, 10, 20}));
    assert(!PreviewLayerBoundsOverlap(target, {10, 10, 20, 10}));
}

void testTextTranslation() {
    const auto dir=std::filesystem::temp_directory_path();
    const auto in=dir/"qiewer_text_translation_in.psd", out=dir/"qiewer_text_translation_out.psd";
    const auto refused=dir/"qiewer_text_translation_refused.psd";
    std::filesystem::remove(refused);
    write(in,makeTextTranslationPsd());
    auto doc=psdtext::Document::load(in);
    assert(doc.supportsTextTranslation(0));
    const auto glyph=doc.textLayerRaster(0); assert(glyph);
    const auto spec=doc.renderSpec(0);
    std::string note;
    auto original=doc.mergedCompositePreview(0,note); assert(original);
    const auto proxy=doc.prepareTextTranslationProxy(0,1024u,note);
    assert(proxy && proxy->background.width==original->width && proxy->background.height==original->height);
    assert(proxy->glyph.left==glyph->left && proxy->glyph.top==glyph->top &&
        proxy->glyph.raster.rgba==glyph->raster.rgba);
    const auto reduced=doc.prepareTextTranslationProxy(0,16u,note);
    assert(reduced && reduced->background.width==16u && reduced->background.height==12u &&
        reduced->glyph.left==glyph->left && reduced->glyph.right==glyph->right);
    doc.setTextTranslation(0,-4,3);
    auto moved=doc.editedTextCompositePreview(0,note); assert(moved);
    auto pixel=[](const psdtext::RgbRaster& r,int x,int y,int c) {return r.rgb[(y*r.width+x)*3+c];};
    assert(pixel(*moved,21,11,0)==static_cast<uint8_t>(20+21*3+11*7));
    assert(pixel(*moved,17,14,0)==pixel(*original,21,11,0));
    auto downscaled=doc.editedTextCompositePreview(16,note);
    if (!downscaled || downscaled->width != 16 || downscaled->height != 12) {
        throw std::runtime_error("Bounded translated composite was " +
            (downscaled ? std::to_string(downscaled->width) + "x" + std::to_string(downscaled->height)
                        : std::string("unavailable")) + ": " + note);
    }
    bool rejected=false;
    const psdtext::JpegEncoder encoder=[](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};};
    try {doc.saveAs(refused,encoder,false,&*original);} catch(const std::exception&) {rejected=true;}
    assert(rejected && !std::filesystem::exists(refused));
    // Encoder failure happens after the serializer has built the translated
    // layer. The SAME Document must remain retryable without a double shift.
    rejected=false;
    try { doc.saveAs(refused,[](const auto&,uint32_t,uint32_t){return std::vector<uint8_t>{};},false,&*moved); }
    catch(const std::exception&) { rejected=true; }
    assert(rejected && !std::filesystem::exists(refused));
    const auto retryGlyph=doc.textLayerRaster(0);
    assert(retryGlyph && retryGlyph->left==glyph->left && retryGlyph->top==glyph->top);
    const auto retryPreview=doc.editedTextCompositePreview(0,note);
    assert(retryPreview && retryPreview->rgb==moved->rgb);
    // An occupied owned-stage path fails at the write boundary, not encoding.
    const std::vector<uint8_t> sentinel{0x51u,0x49u,0x45u};
    write(refused,sentinel);
    rejected=false;
    try { doc.saveAs(refused,encoder,true,&*moved); } catch(const std::exception&) { rejected=true; }
    assert(rejected && read(refused)==sentinel);
    std::filesystem::remove(refused);
    auto report=doc.saveAs(out,encoder,false,&*moved); assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
    auto reopened=psdtext::Document::load(out);
    const auto after=reopened.textLayerRaster(0); assert(after);
    assert(after->left==glyph->left-4 && after->top==glyph->top+3 && after->raster.rgba==glyph->raster.rgba);
    const auto afterSpec=reopened.renderSpec(0);
    assert(afterSpec.origin_x==spec.origin_x-4 && afterSpec.origin_y==spec.origin_y+3);
    assert(afterSpec.text_utf8==spec.text_utf8 && afterSpec.transform_xx==spec.transform_xx);
    const auto saved=reopened.mergedCompositePreview(0,note); assert(saved && saved->rgb==moved->rgb);
    // Successful serialization must also rebase this core object's merged
    // pixels and text records, without requiring callers to reload it manually.
    const auto liveSaved=doc.mergedCompositePreview(0,note);
    const auto liveGlyph=doc.textLayerRaster(0);
    assert(liveSaved && liveSaved->rgb==saved->rgb && liveGlyph && liveGlyph->left==after->left);
    doc.setTextTranslation(0,2,-1);
    const auto second=doc.editedTextCompositePreview(0,note); assert(second);
    doc.saveAs(refused,encoder,false,&*second);
    const auto secondReopened=psdtext::Document::load(refused);
    const auto secondGlyph=secondReopened.textLayerRaster(0);
    const auto secondMerged=secondReopened.mergedCompositePreview(0,note);
    assert(secondGlyph && secondGlyph->left==glyph->left-2 && secondGlyph->top==glyph->top+2 &&
        secondMerged && secondMerged->rgb==second->rgb);
    std::filesystem::remove(refused);
    write(in,makeTextTranslationPsd(true)); doc=psdtext::Document::load(in);
    // The gesture remains available when its source pixels cannot be proved.
    // A provisional fallback must fail save before it creates a destination.
    const auto mismatchProxy = doc.prepareTextTranslationProxy(0,1024u,note);
    assert(mismatchProxy && mismatchProxy->background.width > 0 && mismatchProxy->background.height > 0);
    doc.setTextTranslation(0,1,0);
    psdtext::TextCompositeFidelity mismatchFidelity{};
    auto mismatchMoved = doc.editedTextCompositePreview(0,note,&mismatchFidelity);
    assert(mismatchMoved && mismatchMoved->width == original->width && mismatchMoved->height == original->height);
    assert(mismatchFidelity == psdtext::TextCompositeFidelity::Provisional);
    bool mismatchRejected = false;
    try { doc.saveAs(refused,encoder,false,&*mismatchMoved); }
    catch (const std::exception& e) {
        mismatchRejected = std::string_view(e.what()).find("provisional text preview") != std::string_view::npos;
    }
    assert(mismatchRejected && !std::filesystem::exists(refused));
    write(in,makeTextTranslationPsd(false,true)); doc=psdtext::Document::load(in);
    // Txt2 documents with ordinary local text metadata remain movable; text
    // changes that would desynchronize Txt2 are still gated separately.
    assert(doc.supportsTextTranslation(0));
    doc.setTextTranslation(0,1,0);
    auto lockedMoved = doc.editedTextCompositePreview(0,note);
    assert(lockedMoved);
    doc.saveAs(refused,encoder,false,&*lockedMoved);
    {
        auto reopenedLocked = psdtext::Document::load(refused);
        const auto movedGlyph = reopenedLocked.textLayerRaster(0);
        assert(movedGlyph && movedGlyph->left == glyph->left + 1 && movedGlyph->top == glyph->top);
    }
    std::filesystem::remove(refused);
    std::filesystem::remove(in); std::filesystem::remove(out);
}

// These IDs intentionally mirror the production controls. The regression must
// enter the real WndProc WM_COMMAND path, rather than introduce a test-only
// edit/undo API or call the internal handlers directly.
constexpr int kLayerListControlId = 1001;
constexpr int kLayerSearchControlId = 1201;
constexpr int kLayerViewFilterControlId = 1212;
constexpr int kTextEditControlId = 1002;
constexpr int kLayerNameControlId = 1008;
constexpr int kImagePreviewControlId = 1107;
constexpr int kImageScaleTrackControlId = 1108;
constexpr int kToolSelectMoveControlId = 1301;
constexpr int kToolBatchControlId = 1305;
constexpr int kContainerAdjustControlId = 1315;
constexpr int kTextCancelControlId = 1310;
constexpr int kTextConfirmControlId = 1311;
constexpr int kUndoControlId = 1312;
constexpr int kRedoControlId = 1313;
constexpr int kPropertyScrollControlId = 1490;
constexpr int kContainerXControlId = 1320;
constexpr int kContainerYControlId = 1321;
constexpr int kContainerWControlId = 1322;
constexpr int kContainerHControlId = 1323;
constexpr int kImageOffsetXControlId = 1350;
constexpr int kClippingIndependentControlId = 1360;
constexpr int kClippingLinkedControlId = 1361;

std::wstring windowText(HWND hwnd) {
    if (!hwnd) return {};
    const int length = GetWindowTextLengthW(hwnd);
    if (length <= 0) return {};
    std::wstring value(static_cast<size_t>(length) + 1u, L'\0');
    const int copied = GetWindowTextW(hwnd, value.data(), length + 1);
    if (copied <= 0) return {};
    value.resize(static_cast<size_t>(copied));
    return value;
}

std::wstring listBoxText(HWND list, int row) {
    if (!list || row < 0) return {};
    const LRESULT length = SendMessageW(list, LB_GETTEXTLEN, static_cast<WPARAM>(row), 0);
    if (length == LB_ERR || length < 0) return {};
    std::wstring value(static_cast<size_t>(length) + 1u, L'\0');
    const LRESULT copied = SendMessageW(
        list, LB_GETTEXT, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(value.data()));
    if (copied == LB_ERR || copied < 0) return {};
    value.resize(static_cast<size_t>(copied));
    return value;
}

bool hasVisibleStyle(HWND hwnd) {
    return hwnd &&
           (GetWindowLongPtrW(hwnd, GWL_STYLE) & static_cast<LONG_PTR>(WS_VISIBLE)) != 0;
}

void sendCommand(HWND workspace, int controlId, int code, HWND control) {
    SendMessageW(workspace, WM_COMMAND, MAKEWPARAM(controlId, code),
                 reinterpret_cast<LPARAM>(control));
}

void selectCompleteLayerView(HWND workspace) {
    const HWND filter = GetDlgItem(workspace, kLayerViewFilterControlId);
    if (!filter || !IsWindowEnabled(filter)) throw std::runtime_error("PSD layer view filter is unavailable");
    if (SendMessageW(filter, CB_GETCURSEL, 0, 0) != 1)
        throw std::runtime_error("PSD did not default to the complete layer view");
    // Keep Complete selected. Quick edit remains available explicitly.
    sendCommand(workspace, kLayerViewFilterControlId, CBN_SELCHANGE, filter);
}

void setTextThroughProductionCommand(HWND, HWND edit, const std::wstring& value) {
    // WM_SETTEXT is not a user edit notification for this multiline control.
    // Replace the selected range through the native Edit control instead; it
    // emits the real EN_CHANGE to the workspace, so pending-state, dirty-state
    // and the debounce timer all remain owned by the production WndProc.
    SendMessageW(edit, EM_SETSEL, 0, -1);
    SendMessageW(edit, EM_REPLACESEL, TRUE,
                reinterpret_cast<LPARAM>(value.c_str()));
}

template <typename Predicate>
bool pumpUntil(Predicate&& predicate, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        MSG msg{};
        bool drained = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            drained = true;
            if (msg.message == WM_QUIT) return false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (predicate()) return true;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        if (!drained) Sleep(1);
    }
}

struct PsdQuickEditUiSession {
    HWND parent = nullptr;
    HWND workspace = nullptr;

    ~PsdQuickEditUiSession() {
        // Never leave the exact-preview producer parked in the controlled
        // pre-post seam while the process-lifetime worker is being finalized.
        qiewer::psdedit::SetControlledPreviewPostPause(false);
        if (workspace && qiewer::psdedit::IsWorkspace(workspace)) {
            qiewer::psdedit::ForceClose(workspace);
        }
        workspace = nullptr;
        if (parent && IsWindow(parent)) DestroyWindow(parent);
        parent = nullptr;
        qiewer::psdedit::ShutdownNativeExecution();
    }
};

struct ControlledPsdGuiEnvironment {
    bool hadValue = false;
    std::wstring previous;

    ControlledPsdGuiEnvironment() {
        wchar_t value[64]{};
        const DWORD length = GetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST", value,
            static_cast<DWORD>(std::size(value)));
        if (length > 0u && length < std::size(value)) {
            hadValue = true;
            previous.assign(value, length);
        }
        if (!SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1"))
            throw std::runtime_error("could not enable controlled PSD GUI mode");
        fasticc::PerformanceMetrics::Global().SetEventSink(
            [](const wchar_t* tag, const std::wstring& text) noexcept {
                try { std::wcerr << L"[" << tag << L"] " << text << L'\n'; }
                catch (...) {}
            });
    }

    ~ControlledPsdGuiEnvironment() {
        fasticc::PerformanceMetrics::Global().SetEventSink(nullptr);
        SetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST",
            hadValue ? previous.c_str() : nullptr);
    }
};

struct TestFixtureCleanup {
    std::filesystem::path path;

    ~TestFixtureCleanup() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

bool runPsdQuickEditUiHistoryRegression() {
    // CTest may set its working directory to the build tree. Keep this
    // generated fixture in the repository's allowed test_artifacts/build
    // scope, rather than using an external user fixture or changing an
    // existing fixture's behavior.
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" /
        "psd_quick_edit_ui_history_regression.psd";
    TestFixtureCleanup fixtureCleanup{fixture};
    PsdQuickEditUiSession session;

    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create test_artifacts directory");
        // The close race needs a renderable exact-preview result. The
        // structure-only makePsd fixture has no merged pixels or text rasters
        // and correctly exits the producer before its final post boundary.
        write(fixture, makeRasterPsd(true));
        if (!std::filesystem::exists(fixture))
            throw std::runtime_error("PSD UI fixture was not written");

        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(
            0, L"STATIC", L"Qiewer PSD UI self-test parent",
            WS_POPUP, 0, 0, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("hidden STATIC parent creation failed");
        ShowWindow(session.parent, SW_HIDE);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("PSD workspace Open failed");
        if (hasVisibleStyle(session.workspace))
            throw std::runtime_error("PSD workspace was revealed before early OPEN_READY");

        HWND layerList = nullptr;
        HWND textEdit = nullptr;
        const bool listReady = pumpUntil([&]() {
            layerList = GetDlgItem(session.workspace, kLayerListControlId);
            textEdit = GetDlgItem(session.workspace, kTextEditControlId);
            return layerList && textEdit &&
                   IsWindowEnabled(layerList) != FALSE;
        }, std::chrono::seconds(5));
        if (!listReady) throw std::runtime_error("PSD layer list was not ready within 5 seconds");
        selectCompleteLayerView(session.workspace);
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) < 2)
            throw std::runtime_error("Complete PSD layer view omitted fixture layers");

        // Select a real text-layer row before arming the close-race seam. The
        // production EN_CHANGE path only admits exact preview work when the
        // document has an active text layer; the initial workspace may still
        // have no selection even though its layer list is ready.
        int previewTextRow = -1;
        const int initialRowCount = static_cast<int>(
            SendMessageW(layerList, LB_GETCOUNT, 0, 0));
        for (int row = 0; row < initialRowCount; ++row) {
            if (listBoxText(layerList, row).find(L"[文字]") != std::wstring::npos) {
                previewTextRow = row;
                break;
            }
        }
        if (previewTextRow < 0)
            throw std::runtime_error("PSD layer list has no text row for exact-preview race");
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(previewTextRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        if (!pumpUntil([&]() {
                return IsWindowEnabled(textEdit) != FALSE && !windowText(textEdit).empty();
            }, std::chrono::seconds(5))) {
            throw std::runtime_error("PSD exact-preview race text layer did not become editable after preview readiness");
        }

        // Pause the real exact-preview producer immediately before its final
        // stale check/PostMessage, close the workspace, and release it only
        // after StopPreviewWorker has invalidated the generation and drained
        // the HWND queue. This is the concrete producer-paused-before-post
        // regression for the close linearization.
        ControlledPsdGuiEnvironment controlledGui;
        if (!qiewer::psdedit::SetControlledPreviewPostPause(true))
            throw std::runtime_error("PSD controlled preview pause could not be armed");
        const std::wstring closeDraft = windowText(textEdit) + L" close-race";
        setTextThroughProductionCommand(session.workspace, textEdit, closeDraft);
        if (windowText(textEdit) != closeDraft || !qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("PSD exact-preview race EN_CHANGE did not become pending/dirty");
        if (!pumpUntil([] {
                return qiewer::psdedit::ControlledPreviewPostPaused();
            }, std::chrono::seconds(5))) {
            throw std::runtime_error("PSD exact-preview producer did not reach its pre-post pause");
        }
        qiewer::psdedit::ForceClose(session.workspace);
        if (IsWindow(session.workspace))
            throw std::runtime_error("PSD ForceClose did not destroy the paused workspace");
        session.workspace = nullptr;
        if (!qiewer::psdedit::SetControlledPreviewPostPause(false) ||
            !pumpUntil([] {
                return !qiewer::psdedit::ControlledPreviewPostPaused();
            }, std::chrono::seconds(2))) {
            throw std::runtime_error("PSD exact-preview producer did not leave its pre-post pause");
        }
        if (qiewer::psdedit::ConsumeControlledPreviewPostAccepted())
            throw std::runtime_error("stale PSD exact-preview producer posted after close invalidation");

        // Reopen through the same production entry before continuing the
        // history/layout assertions below.
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("PSD workspace reopen after close race failed");
        if (!pumpUntil([&]() {
                layerList = GetDlgItem(session.workspace, kLayerListControlId);
                textEdit = GetDlgItem(session.workspace, kTextEditControlId);
                return layerList && textEdit &&
                    IsWindowEnabled(layerList) != FALSE;
            }, std::chrono::seconds(5))) {
            throw std::runtime_error("PSD workspace reopen after close race was not ready");
        }
        selectCompleteLayerView(session.workspace);

        HWND more = GetDlgItem(session.workspace,1491);
        RECT moreRect{};
        if (!more || !GetWindowRect(more,&moreRect))
            throw std::runtime_error("PSD secondary-command button is missing");
        POINT moreCenter{(moreRect.left+moreRect.right)/2,(moreRect.top+moreRect.bottom)/2};
        ScreenToClient(session.workspace,&moreCenter);
        if (ChildWindowFromPointEx(session.workspace,moreCenter,CWP_ALL)!=more)
            throw std::runtime_error("PSD secondary-command button is covered by the full-client preview");

        // Exercise the real owner-draw button subclass messages. ODS_HOTLIGHT
        // is not reliable for BS_OWNERDRAW, so this must reach WM_MOUSEMOVE /
        // WM_MOUSELEAVE on the production button before it is repainted.
        RECT moreClient{};
        if (!GetClientRect(more, &moreClient) || moreClient.right <= moreClient.left ||
            moreClient.bottom <= moreClient.top)
            throw std::runtime_error("PSD secondary-command button has no client area");
        const LPARAM morePoint = MAKELPARAM(
            (moreClient.left + moreClient.right) / 2,
            (moreClient.top + moreClient.bottom) / 2);
        const auto buttonFill = [&]() {
            HDC reference = GetDC(session.workspace);
            HDC surface = CreateCompatibleDC(reference);
            HBITMAP bitmap = CreateCompatibleBitmap(reference, moreClient.right, moreClient.bottom);
            const auto previous = SelectObject(surface, bitmap);
            DRAWITEMSTRUCT item{};
            item.CtlType = ODT_BUTTON; item.CtlID = 1491; item.hwndItem = more;
            item.hDC = surface; item.rcItem = moreClient;
            SendMessageW(session.workspace, WM_DRAWITEM, 1491, reinterpret_cast<LPARAM>(&item));
            const auto color = GetPixel(surface, 6, moreClient.bottom / 2);
            SelectObject(surface, previous); DeleteObject(bitmap); DeleteDC(surface);
            ReleaseDC(session.workspace, reference);
            return color;
        };
        SendMessageW(more, WM_MOUSELEAVE, 0, 0);
        const auto normalFill = buttonFill();
        SendMessageW(more, WM_MOUSEMOVE, 0, morePoint);
        if (buttonFill() == normalFill) throw std::runtime_error("PSD hover did not change the production button fill");
        RedrawWindow(more, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
        SendMessageW(more, WM_MOUSELEAVE, 0, 0);
        if (buttonFill() != normalFill) throw std::runtime_error("PSD mouse leave did not restore the production button fill");
        RedrawWindow(more, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);

        const int rowCount = static_cast<int>(SendMessageW(layerList, LB_GETCOUNT, 0, 0));
        int textRow = -1;
        int textRowsSeen = 0;
        for (int row = 0; row < rowCount; ++row) {
            if (listBoxText(layerList, row).find(L"[文字]") != std::wstring::npos) {
                if (++textRowsSeen == 2) {
                    textRow = row;
                    break;
                }
            }
        }
        if (textRow < 0) throw std::runtime_error("PSD layer list has no second text row");

        const int selectedTextRow = textRow;
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(selectedTextRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        const std::wstring baseline = windowText(textEdit);
        if (baseline.empty()) throw std::runtime_error("text layer baseline was not loaded");
        if (SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow)
            throw std::runtime_error("selected second text row was not retained initially");
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("fresh PSD workspace is dirty");

        // The Inspector is a real set of child HWNDs over a full-client preview
        // surface. Keep this host hidden, so hit testing must use the workspace's
        // child tree instead of WindowFromPoint (which requires a visible parent).
        if (GetDlgItem(session.workspace, 1302) || GetDlgItem(session.workspace, 1303) ||
            GetDlgItem(session.workspace, 1304))
            throw std::runtime_error("removed legacy PSD left-rail tool buttons were created");
        HWND selectTool = GetDlgItem(session.workspace, kToolSelectMoveControlId);
        HWND batchTool = GetDlgItem(session.workspace, kToolBatchControlId);
        HWND preview = GetDlgItem(session.workspace, kImagePreviewControlId);
        HWND layerNameEdit = GetDlgItem(session.workspace, kLayerNameControlId);
        if (!selectTool || !batchTool || !preview || !layerNameEdit)
            throw std::runtime_error("PSD unified-tool controls were not created");
        HWND fontCombo = GetDlgItem(session.workspace, 1003);
        if (!fontCombo || !hasVisibleStyle(layerNameEdit) || !hasVisibleStyle(fontCombo) ||
            !IsWindowEnabled(textEdit))
            throw std::runtime_error("selecting a text layer did not immediately expose text inspector controls");

        RECT originalWorkspaceClient{};
        if (!GetClientRect(session.workspace, &originalWorkspaceClient) ||
            originalWorkspaceClient.right <= originalWorkspaceClient.left ||
            originalWorkspaceClient.bottom <= originalWorkspaceClient.top)
            throw std::runtime_error("PSD workspace client rectangle is invalid");
        const std::wstring scrollDraft = baseline + L" scroll draft";
        setTextThroughProductionCommand(session.workspace, textEdit, scrollDraft);
        const bool scrollDraftDirty = qiewer::psdedit::IsDirty(session.workspace);
        if (windowText(textEdit) != scrollDraft || !scrollDraftDirty)
            throw std::runtime_error("PSD Inspector scroll draft did not become pending/dirty");
        const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(session.workspace));
        const auto logicalToDevice = [dpi](int logical) {
            return MulDiv(logical, static_cast<int>(dpi), 96);
        };
        // Keep the reproduction size in logical pixels and let the real window
        // DPI convert it once. This exercises the same low-height geometry at
        // 96, 144, and other per-monitor DPI values without changing system DPI.
        const RECT lowHeightClient{0, 0, logicalToDevice(840), logicalToDevice(510)};
        qiewer::psdedit::Resize(session.workspace, lowHeightClient);

        HWND propertyScroll = GetDlgItem(session.workspace, kPropertyScrollControlId);
        HWND bottomConfirm = GetDlgItem(session.workspace, kTextConfirmControlId);
        if (!propertyScroll || !bottomConfirm)
            throw std::runtime_error("PSD Inspector scrollbar or confirm button is missing");
        if (!hasVisibleStyle(propertyScroll) || !IsWindowEnabled(propertyScroll))
            throw std::runtime_error("PSD Inspector scrollbar is not visible and enabled at low height");

        SCROLLINFO initialScroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (!GetScrollInfo(propertyScroll, SB_CTL, &initialScroll) ||
            initialScroll.nMax <= initialScroll.nMin || initialScroll.nPage == 0)
            throw std::runtime_error("PSD Inspector scrollbar has no low-height scroll range");
        if (initialScroll.nPos != initialScroll.nMin)
            throw std::runtime_error("PSD Inspector did not start at its top scroll position");
        const int expectedScrollMaximum = std::max<int>(
            initialScroll.nMin,
            initialScroll.nMax - static_cast<int>(initialScroll.nPage) + 1);
        if (expectedScrollMaximum <= initialScroll.nMin)
            throw std::runtime_error("PSD Inspector scrollbar cannot reach its bottom");

        RECT scrollClient{};
        GetClientRect(propertyScroll, &scrollClient);
        const int scrollX = (scrollClient.left + scrollClient.right) / 2;
        SendMessageW(propertyScroll, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(scrollX, 2));
        if (GetCapture() != propertyScroll)
            throw std::runtime_error("PSD Inspector thumb drag did not capture the pointer");
        SendMessageW(propertyScroll, WM_MOUSEMOVE, MK_LBUTTON,
            MAKELPARAM(scrollX, scrollClient.bottom - 2));
        SendMessageW(propertyScroll, WM_LBUTTONUP, 0,
            MAKELPARAM(scrollX, scrollClient.bottom - 2));
        if (GetScrollPos(propertyScroll, SB_CTL) != expectedScrollMaximum || GetCapture() == propertyScroll)
            throw std::runtime_error("PSD Inspector thumb drag did not reach bottom and release capture");
        SendMessageW(session.workspace, WM_VSCROLL, SB_TOP, reinterpret_cast<LPARAM>(propertyScroll));

        RECT scrollbarScreen{};
        if (!GetWindowRect(propertyScroll, &scrollbarScreen))
            throw std::runtime_error("PSD Inspector scrollbar rectangle is unavailable");
        POINT scrollbarPoint{
            (scrollbarScreen.left + scrollbarScreen.right) / 2,
            (scrollbarScreen.top + scrollbarScreen.bottom) / 2};
        if (!ScreenToClient(session.workspace, &scrollbarPoint) ||
            ChildWindowFromPointEx(session.workspace, scrollbarPoint, CWP_ALL) != propertyScroll)
            throw std::runtime_error("PSD Inspector scrollbar is covered by the full-client preview");

        HWND scrollConfirm = GetDlgItem(session.workspace, kTextConfirmControlId);
        if (!scrollConfirm || !IsWindowEnabled(scrollConfirm))
            throw std::runtime_error("PSD pending scroll draft did not enable text confirm");

        // Focus an upper field that the bottom position must hide. The
        // production Layout path must retire that focus before hiding the HWND.
        if (!hasVisibleStyle(layerNameEdit) || !IsWindowEnabled(layerNameEdit))
            throw std::runtime_error("PSD layer-name field is not visible before Inspector scroll");
        SetFocus(layerNameEdit);
        if (GetFocus() != layerNameEdit)
            throw std::runtime_error("PSD Inspector test could not focus the upper field");

        SendMessageW(session.workspace, WM_VSCROLL, MAKEWPARAM(SB_BOTTOM, 0),
                     reinterpret_cast<LPARAM>(propertyScroll));
        SCROLLINFO bottomScroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (!GetScrollInfo(propertyScroll, SB_CTL, &bottomScroll) ||
            bottomScroll.nPos <= initialScroll.nPos ||
            bottomScroll.nPos != expectedScrollMaximum)
            throw std::runtime_error("PSD Inspector WM_VSCROLL did not reach the bottom");
        if (!hasVisibleStyle(bottomConfirm) || !IsWindowEnabled(bottomConfirm))
            throw std::runtime_error("PSD text confirm button is not reachable at Inspector bottom");
        RECT confirmScreen{};
        if (!GetWindowRect(bottomConfirm, &confirmScreen))
            throw std::runtime_error("PSD text confirm button rectangle is unavailable at Inspector bottom");
        POINT confirmPoint{
            (confirmScreen.left + confirmScreen.right) / 2,
            (confirmScreen.top + confirmScreen.bottom) / 2};
        if (!ScreenToClient(session.workspace, &confirmPoint) ||
            ChildWindowFromPointEx(session.workspace, confirmPoint,
                                   CWP_SKIPINVISIBLE | CWP_SKIPDISABLED) != bottomConfirm)
            throw std::runtime_error("PSD text confirm button is covered at Inspector bottom");
        if (GetFocus() == layerNameEdit)
            throw std::runtime_error("PSD Inspector kept focus on a hidden upper field");
        if (windowText(textEdit) != scrollDraft ||
            SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow ||
            qiewer::psdedit::IsDirty(session.workspace) != scrollDraftDirty)
            throw std::runtime_error("PSD Inspector scroll changed text, selection, or dirty state");

        SendMessageW(session.workspace, WM_VSCROLL, MAKEWPARAM(SB_TOP, 0),
                     reinterpret_cast<LPARAM>(propertyScroll));
        SCROLLINFO topScroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (!GetScrollInfo(propertyScroll, SB_CTL, &topScroll) ||
            topScroll.nPos != topScroll.nMin)
            throw std::runtime_error("PSD Inspector did not restore its top scroll position");

        // Exercise both real wheel owners. lParam must remain a screen point,
        // just as it is for a user wheel over the preview or workspace chrome.
        // The parent intentionally stays hidden: production routing must keep
        // its own current-window/enabled checks, but cannot use IsWindowVisible
        // for this child because that API includes the hidden ancestor.
        RECT propertyScreen{};
        if (!GetWindowRect(propertyScroll, &propertyScreen))
            throw std::runtime_error("PSD Inspector viewport rectangle is unavailable for wheel test");
        const LPARAM wheelPoint = MAKELPARAM(
            (propertyScreen.left + propertyScreen.right) / 2,
            (propertyScreen.top + propertyScreen.bottom) / 2);
        const WPARAM wheelDown = MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA));
        SendMessageW(preview, WM_MOUSEWHEEL, wheelDown, wheelPoint);
        SCROLLINFO previewWheelScroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (!GetScrollInfo(propertyScroll, SB_CTL, &previewWheelScroll) ||
            previewWheelScroll.nPos <= topScroll.nMin)
            throw std::runtime_error("PSD preview wheel did not route to Inspector scrolling");
        SendMessageW(session.workspace, WM_VSCROLL, MAKEWPARAM(SB_TOP, 0),
                     reinterpret_cast<LPARAM>(propertyScroll));
        SendMessageW(session.workspace, WM_MOUSEWHEEL, wheelDown, wheelPoint);
        SCROLLINFO workspaceWheelScroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        if (!GetScrollInfo(propertyScroll, SB_CTL, &workspaceWheelScroll) ||
            workspaceWheelScroll.nPos <= topScroll.nMin)
            throw std::runtime_error("PSD workspace wheel did not route to Inspector scrolling");
        SendMessageW(session.workspace, WM_VSCROLL, MAKEWPARAM(SB_TOP, 0),
                     reinterpret_cast<LPARAM>(propertyScroll));
        if (windowText(textEdit) != scrollDraft ||
            SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow ||
            qiewer::psdedit::IsDirty(session.workspace) != scrollDraftDirty)
            throw std::runtime_error("PSD Inspector wheel changed text, selection, or dirty state");

        // The rest of this regression intentionally continues with its original
        // history/close sequence at the original workspace size.
        qiewer::psdedit::Resize(session.workspace, originalWorkspaceClient);
        HWND scrollCancel = GetDlgItem(session.workspace, kTextCancelControlId);
        if (!scrollCancel || !IsWindowEnabled(scrollCancel))
            throw std::runtime_error("PSD pending scroll draft cancel button was not restored");
        sendCommand(session.workspace, kTextCancelControlId, BN_CLICKED, scrollCancel);
        if (windowText(textEdit) != baseline || qiewer::psdedit::IsDirty(session.workspace) ||
            SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow)
            throw std::runtime_error("PSD Inspector scroll draft cancel did not restore clean baseline");

        const std::wstring draft = baseline + L" draft";
        setTextThroughProductionCommand(session.workspace, textEdit, draft);
        if (windowText(textEdit) != draft || !qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("WM_COMMAND text edit did not become pending/dirty");

        HWND cancelButton = GetDlgItem(session.workspace, kTextCancelControlId);
        if (!cancelButton || !IsWindowEnabled(cancelButton))
            throw std::runtime_error("cancel button was not enabled for pending text");
        sendCommand(session.workspace, kTextCancelControlId, BN_CLICKED, cancelButton);
        if (windowText(textEdit) != baseline || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("cancel did not restore baseline text and clean state");
        if (SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow)
            throw std::runtime_error("cancel changed the selected second text row");

        setTextThroughProductionCommand(session.workspace, textEdit, draft);
        HWND confirmButton = GetDlgItem(session.workspace, kTextConfirmControlId);
        if (!confirmButton || !IsWindowEnabled(confirmButton))
            throw std::runtime_error("confirm button was not enabled for pending text");
        sendCommand(session.workspace, kTextConfirmControlId, BN_CLICKED, confirmButton);
        if (windowText(textEdit) != draft || !qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("confirm did not commit text and dirty state");

        HWND undoButton = GetDlgItem(session.workspace, kUndoControlId);
        if (!undoButton || !IsWindowEnabled(undoButton))
            throw std::runtime_error("undo button was not enabled after confirm");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undoButton);
        if (windowText(textEdit) != baseline || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("undo did not restore baseline text and clean state");
        if (SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow)
            throw std::runtime_error("undo changed the selected second text row");

        HWND redoButton = GetDlgItem(session.workspace, kRedoControlId);
        if (!redoButton || !IsWindowEnabled(redoButton))
            throw std::runtime_error("redo button was not enabled after undo");
        sendCommand(session.workspace, kRedoControlId, BN_CLICKED, redoButton);
        if (windowText(textEdit) != draft || !qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("redo did not restore committed text and dirty state");
        if (SendMessageW(layerList, LB_GETCURSEL, 0, 0) != selectedTextRow)
            throw std::runtime_error("redo changed the selected second text row");

        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undoButton);
        qiewer::psdedit::SetHostImageRect(session.workspace, RECT{80, 40, 920, 700});
        if (!qiewer::psdedit::RequestClose(session.workspace) || !IsWindow(session.workspace) ||
            !qiewer::psdedit::IsClosing(session.workspace))
            throw std::runtime_error("accepted PSD exit did not retain its window for reverse animation");
        if (qiewer::psdedit::Open(options))
            throw std::runtime_error("PSD Open created a second workspace during accepted exit");
        if (!pumpUntil([&]() { return !IsWindow(session.workspace); }, std::chrono::seconds(2)))
            throw std::runtime_error("PSD reverse animation did not complete its close");
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace || !qiewer::psdedit::RequestClose(session.workspace, false) || IsWindow(session.workspace))
            throw std::runtime_error("synchronous PSD application close did not destroy its workspace");

        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD quick-edit UI history regression failed: " << error.what() << '\n';
        return false;
    }
}

struct PendingPreviewParentState {
    WNDPROC oldProc = nullptr;
    HWND* workspace = nullptr;
    std::atomic<int> readyCount{0};
    std::atomic<bool> readyOk{false};
};

LRESULT CALLBACK PendingPreviewParentProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<PendingPreviewParentState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == qiewer::psdedit::kMessageQuickEditReady && state) {
        state->readyOk.store(lParam != 0);
        state->readyCount.fetch_add(1);
        if (lParam != 0 && state->workspace && *state->workspace && IsWindow(*state->workspace)) {
            ShowWindow(*state->workspace, SW_SHOW);
        }
        return 0;
    }
    return state && state->oldProc
        ? CallWindowProcW(state->oldProc, hwnd, msg, wParam, lParam)
        : DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool runPsdQuickEditTextTranslationRegression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" /
        "psd_quick_edit_text_translation_regression.psd";
    TestFixtureCleanup fixtureCleanup{fixture};
    PsdQuickEditUiSession session;

    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create text-translation fixture directory");
        write(fixture, makeTextTranslationPsd());

        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(
            0, L"STATIC", L"Qiewer PSD text translation self-test parent",
            WS_POPUP, 0, 0, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("text-translation parent creation failed");
        ShowWindow(session.parent, SW_HIDE);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("text-translation workspace Open failed");

        HWND layerList = nullptr;
        HWND preview = nullptr;
        HWND moreCommands = nullptr;
        HWND undo = nullptr;
        HWND redo = nullptr;
        const bool ready = pumpUntil([&]() {
            layerList = GetDlgItem(session.workspace, kLayerListControlId);
            preview = GetDlgItem(session.workspace, kImagePreviewControlId);
            moreCommands = GetDlgItem(session.workspace, 1491);
            undo = GetDlgItem(session.workspace, kUndoControlId);
            redo = GetDlgItem(session.workspace, kRedoControlId);
            return layerList && preview && moreCommands && undo && redo &&
                SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 1 &&
                IsWindowEnabled(moreCommands) != FALSE;
        }, std::chrono::seconds(5));
        if (!ready) throw std::runtime_error("text-translation PSD did not reach PreviewReady");

        int textRow = -1;
        for (int row=0; row<SendMessageW(layerList, LB_GETCOUNT, 0, 0); ++row)
            if (listBoxText(layerList, row).find(L"MoveText") != std::wstring::npos) { textRow=row; break; }
        if (textRow < 0) throw std::runtime_error("text move fixture not found");
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(textRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        const HWND feature = GetDlgItem(session.workspace, 1012);
        if (!feature || !pumpUntil([&]() {
                return windowText(feature).find(L"可移动文字") != std::wstring::npos;
            }, std::chrono::seconds(5)))
            throw std::runtime_error("worker-verified text move proxy did not become ready");
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        SendMessageW(preview, WM_KEYDOWN, VK_DOWN, 0);
        if (!pumpUntil([&]() { return qiewer::psdedit::IsDirty(session.workspace); }, std::chrono::seconds(2)))
            throw std::runtime_error("text move keys did not enter history");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text move did not undo as one gesture");
        sendCommand(session.workspace, kRedoControlId, BN_CLICKED, redo);
        if (!qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text move redo failed");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text move undo did not restore clean revision");
        // Test pointer selection with the actual canvas fit geometry.
        RECT rc{}; GetClientRect(preview, &rc);
        const int dpi=static_cast<int>(GetDpiForWindow(session.workspace));
        const int lw=MulDiv(rc.right,96,dpi), lh=MulDiv(rc.bottom,96,dpi);
        const int rail=qiewer::editorshell::kRailWidth;
        const int inspector=std::min(qiewer::editorshell::kInspectorWidth,std::max(160,lw-rail-1));
        const int left=MulDiv(rail,dpi,96), right=MulDiv(std::max(rail+1,lw-inspector),dpi,96);
        const int cw=right-left, ch=MulDiv(std::max(0,lh-qiewer::editorshell::kBottomPanelHeight),dpi,96);
        const double scale=std::min(std::max(1,cw-16)/32.0,std::max(1,ch-16)/24.0);
        const int dw=std::max(1,static_cast<int>(std::lround(32*scale))), dh=std::max(1,static_cast<int>(std::lround(24*scale)));
        const int x=left+(cw-dw)/2+static_cast<int>(std::lround(23.5*dw/32.0));
        const int y=(ch-dh)/2+static_cast<int>(std::lround(11.5*dh/24.0));
        const LPARAM hit=MAKELPARAM(x,y), moved=MAKELPARAM(x+std::max(1,dw/8),y);
        SendMessageW(preview,WM_LBUTTONDOWN,MK_LBUTTON,hit);
        SendMessageW(preview,WM_LBUTTONUP,0,hit);
        if (qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text click dirtied session");
        SendMessageW(preview,WM_LBUTTONDOWN,MK_LBUTTON,hit);
        SendMessageW(preview,WM_MOUSEMOVE,MK_LBUTTON,moved);
        SendMessageW(preview,WM_KEYDOWN,VK_ESCAPE,0);
        if (!IsWindow(session.workspace) || qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text Esc rollback failed");
        SendMessageW(preview,WM_LBUTTONDOWN,MK_LBUTTON,hit);
        SendMessageW(preview,WM_LBUTTONUP,0,moved);
        if (!qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text drag did not commit final pointer");
        sendCommand(session.workspace,kUndoControlId,BN_CLICKED,undo);
        if (qiewer::psdedit::IsDirty(session.workspace)) throw std::runtime_error("text drag Undo failed");
        if (!qiewer::psdedit::RequestClose(session.workspace,false) || IsWindow(session.workspace))
            throw std::runtime_error("text-translation workspace did not close cleanly");
        session.workspace=nullptr;
        return true;
    } catch (const std::exception& e) {
        std::cerr << "PSD text translation GUI regression failed: " << e.what() << '\n';
        return false;
    }
}

bool runPsdQuickEditImageTransactionRegression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" /
        "psd_quick_edit_image_transaction_regression.psd";
    TestFixtureCleanup fixtureCleanup{fixture};
    PsdQuickEditUiSession session;

    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create image-transaction fixture directory");
        write(fixture, makePlainRasterPsd());

        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(
            0, L"STATIC", L"Qiewer PSD image transaction self-test parent",
            WS_POPUP, 0, 0, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("image-transaction parent creation failed");
        ShowWindow(session.parent, SW_HIDE);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("image-transaction workspace Open failed");

        HWND layerList = nullptr;
        HWND preview = nullptr;
        HWND moreCommands = nullptr;
        HWND undo = nullptr;
        HWND redo = nullptr;
        const bool ready = pumpUntil([&]() {
            layerList = GetDlgItem(session.workspace, kLayerListControlId);
            preview = GetDlgItem(session.workspace, kImagePreviewControlId);
            moreCommands = GetDlgItem(session.workspace, 1491);
            undo = GetDlgItem(session.workspace, kUndoControlId);
            redo = GetDlgItem(session.workspace, kRedoControlId);
            return layerList && preview && moreCommands && undo && redo &&
                SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 1 &&
                IsWindowEnabled(moreCommands) != FALSE;
        }, std::chrono::seconds(5));
        if (!ready) throw std::runtime_error("image-transaction PSD did not reach PreviewReady");

        int imageRow = -1;
        const int rowCount = static_cast<int>(SendMessageW(layerList, LB_GETCOUNT, 0, 0));
        for (int row = 0; row < rowCount; ++row) {
            if (listBoxText(layerList, row).find(L"[图像]") != std::wstring::npos) {
                imageRow = row;
                break;
            }
        }
        if (imageRow < 0) throw std::runtime_error("image-transaction fixture has no editable image layer");
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(imageRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);

        RECT previewClient{};
        if (!GetClientRect(preview, &previewClient) ||
            previewClient.right <= 0 || previewClient.bottom <= 0)
            throw std::runtime_error("image preview client rectangle is invalid");
        // The fixture's single image layer occupies document bounds x=[6,10), y=[5,8).
        // Target its interior rather than the document center so the real canvas hit-test is exercised.
        // Layout's canvas excludes the tool rail and Inspector; use the same
        // DPI-scaled shell dimensions, not the entire preview child rectangle.
        const int dpi = static_cast<int>(GetDpiForWindow(session.workspace));
        const int logicalW = MulDiv(previewClient.right, 96, dpi);
        const int logicalH = MulDiv(previewClient.bottom, 96, dpi);
        const int rail = qiewer::editorshell::kRailWidth;
        const int inspector = std::min(qiewer::editorshell::kInspectorWidth, std::max(160, logicalW - rail - 1));
        const int canvasLeft = MulDiv(rail, dpi, 96);
        const int canvasRight = MulDiv(std::max(rail + 1, logicalW - inspector), dpi, 96);
        const int canvasHeight = MulDiv(std::max(0, logicalH - qiewer::editorshell::kBottomPanelHeight), dpi, 96);
        const int canvasWidth = canvasRight - canvasLeft;
        const double previewScale = std::min(
            static_cast<double>(std::max(1, canvasWidth - 16)) / 20.0,
            static_cast<double>(std::max(1, canvasHeight - 16)) / 20.0);
        const int drawSize = std::max(1, static_cast<int>(std::lround(20.0 * previewScale)));
        const POINT center{
            canvasLeft + (canvasWidth - drawSize) / 2 + static_cast<LONG>(std::lround(8.0 * drawSize / 20.0)),
            (canvasHeight - drawSize) / 2 + static_cast<LONG>(std::lround(6.5 * drawSize / 20.0))};
        const LPARAM centerPoint = MAKELPARAM(center.x, center.y);

        // Hide the layer by search, then click the actual canvas object. The
        // same native layer row must be revealed and selected with no mutation.
        const HWND search = GetDlgItem(session.workspace, kLayerSearchControlId);
        if (!search) throw std::runtime_error("PSD layer search control unavailable");
        setTextThroughProductionCommand(session.workspace, search, L"__Qiewer_No_Match_Phase3__");
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) != 0 ||
            SendMessageW(layerList, LB_GETCURSEL, 0, 0) != LB_ERR)
            throw std::runtime_error("PSD empty search left a selected hidden target");
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, centerPoint);
        SendMessageW(preview, WM_LBUTTONUP, 0, centerPoint);
        const int revealed = static_cast<int>(SendMessageW(layerList, LB_GETCURSEL, 0, 0));
        if (revealed < 0 || listBoxText(layerList, revealed).find(L"[图像]") == std::wstring::npos ||
            listBoxText(layerList, revealed).find(L"[定位]") == std::wstring::npos)
            throw std::runtime_error("canvas click did not reveal filtered image layer");
        setTextThroughProductionCommand(session.workspace, search, L"");
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("no-op image click created a dirty history node");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Undo after no-op image click changed the document");

        // WM_LBUTTONUP can arrive at a new position without a final WM_MOUSEMOVE.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, centerPoint);
        SendMessageW(preview, WM_LBUTTONUP, 0, MAKELPARAM(center.x + 12, center.y + 6));
        if (!qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("image mouse release lost its final displacement");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Undo did not restore the mouse-release baseline");

        // Esc cancels a partially applied drag and restores its exact baseline.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, centerPoint);
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON,
            MAKELPARAM(center.x + 12, center.y + 6));
        SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
        if (!IsWindow(session.workspace) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Esc did not cancel the active image transaction");

        // Losing capture interrupts the draft: restore baseline without a node.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, centerPoint);
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON,
            MAKELPARAM(center.x + 10, center.y + 4));
        SendMessageW(preview, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(session.parent));
        if (!IsWindow(session.workspace) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("capture loss did not cancel the active image transaction");

        // Select/Move auto-repeat remains one operation until the settle timer fires.
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        if (!pumpUntil([&]() { return qiewer::psdedit::IsDirty(session.workspace); },
                std::chrono::seconds(2)))
            throw std::runtime_error("Select/Move arrow key did not create an edit transaction");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Undo did not revert the grouped Select/Move arrow-key edit");

        // v2.1: every canvas-area wheel is presentation-only canvas zoom. It
        // must never edit layer geometry, history, dirty or revision.
        HWND selectMoveTool = GetDlgItem(session.workspace, kToolSelectMoveControlId);
        HWND batchToolBtn = GetDlgItem(session.workspace, kToolBatchControlId);
        HWND adjustBtn = GetDlgItem(session.workspace, kContainerAdjustControlId);
        HWND containerXEdit = GetDlgItem(session.workspace, kContainerXControlId);
        HWND imageOffsetXEdit = GetDlgItem(session.workspace, kImageOffsetXControlId);
        if (!selectMoveTool || !batchToolBtn || !adjustBtn || !containerXEdit || !imageOffsetXEdit)
            throw std::runtime_error("T1 unified workspace controls were not created");
        if (GetDlgItem(session.workspace, 1302) || GetDlgItem(session.workspace, 1303) ||
            GetDlgItem(session.workspace, 1304))
            throw std::runtime_error("T1 legacy tool buttons (1302/1303/1304) must not exist");
        POINT wheelPoint{previewClient.right / 2, previewClient.bottom / 2};
        if (!ClientToScreen(preview, &wheelPoint))
            throw std::runtime_error("could not resolve the PSD preview wheel position");
        const LPARAM wheelPosition = MAKELPARAM(wheelPoint.x, wheelPoint.y);

        const double zoomBefore = qiewer::psdedit::CanvasZoomScale(session.workspace);
        SendMessageW(selectMoveTool, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPosition);
        const double zoomAfterToolWheel = qiewer::psdedit::CanvasZoomScale(session.workspace);
        if (!(zoomAfterToolWheel > zoomBefore))
            throw std::runtime_error("canvas wheel over the active Select tool did not zoom the canvas");
        SendMessageW(session.workspace, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPosition);
        SendMessageW(session.workspace, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), wheelPosition);
        const double zoomAfterWorkspaceWheel = qiewer::psdedit::CanvasZoomScale(session.workspace);
        if (!(zoomAfterWorkspaceWheel > zoomAfterToolWheel))
            throw std::runtime_error("workspace-forwarded canvas wheel did not continue canvas zoom");
        (void)pumpUntil([]() { return false; }, std::chrono::milliseconds(200));
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("canvas wheel created a layer edit or history entry");

        // T1: image layer defaults to container mode; entering/exiting
        // imageContentAdjustMode via button, double-click, Enter or Esc
        // never dirties history or closes the workspace.
        const auto parseField = [](HWND field) {
            wchar_t* end = nullptr;
            return wcstod(windowText(field).c_str(), &end);
        };
        if (!hasVisibleStyle(containerXEdit) || hasVisibleStyle(imageOffsetXEdit))
            throw std::runtime_error("T1 image layer did not default to container inspector mode");
        const double baseContainerX = parseField(containerXEdit);
        SendMessageW(preview, WM_LBUTTONDBLCLK, MK_LBUTTON, centerPoint);
        if (!hasVisibleStyle(imageOffsetXEdit) || windowText(adjustBtn) != L"完成调整" ||
            qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("T1 double-click did not cleanly enter imageContentAdjustMode");
        const double baseOffsetX = parseField(imageOffsetXEdit);
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        if (!pumpUntil([&]() { return qiewer::psdedit::IsDirty(session.workspace); },
                std::chrono::seconds(2)))
            throw std::runtime_error("T1 content-adjust arrow key did not commit offsetX edit");
        if (std::fabs(parseField(imageOffsetXEdit) - baseOffsetX) < 0.5 ||
            std::fabs(parseField(containerXEdit) - baseContainerX) > 0.1)
            throw std::runtime_error("T1 content-adjust arrow key moved container instead of content offsetX");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("T1 Undo did not revert content-adjust arrow key");
        SendMessageW(preview, WM_KEYDOWN, VK_RETURN, 0);
        if (!IsWindow(session.workspace) || hasVisibleStyle(imageOffsetXEdit) ||
            windowText(adjustBtn) != L"调整容器内图片")
            throw std::runtime_error("T1 Enter did not exit imageContentAdjustMode");
        sendCommand(session.workspace, kContainerAdjustControlId, BN_CLICKED, adjustBtn);
        if (!hasVisibleStyle(imageOffsetXEdit) || windowText(adjustBtn) != L"完成调整" ||
            qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("T1 adjust button did not cleanly enter imageContentAdjustMode");
        SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
        if (!IsWindow(session.workspace) || hasVisibleStyle(imageOffsetXEdit) ||
            windowText(adjustBtn) != L"调整容器内图片")
            throw std::runtime_error("T1 Esc exited workspace instead of imageContentAdjustMode");
        SendMessageW(preview, WM_LBUTTONDBLCLK, MK_LBUTTON, centerPoint);
        SendMessageW(preview, WM_LBUTTONDBLCLK, MK_LBUTTON, centerPoint);
        if (!IsWindow(session.workspace) || hasVisibleStyle(imageOffsetXEdit) ||
            windowText(adjustBtn) != L"调整容器内图片")
            throw std::runtime_error("T1 second double-click did not exit imageContentAdjustMode");

        // Multiple thumb updates remain one draft until release. Capture loss
        // is interruption and must cancel instead of committing.
        sendCommand(session.workspace, kContainerAdjustControlId, BN_CLICKED, adjustBtn);
        HWND scaleTrack = GetDlgItem(session.workspace, kImageScaleTrackControlId);
        if (!scaleTrack) throw std::runtime_error("image scale trackbar was not created");
        if (!pumpUntil([&]() { return IsWindowEnabled(scaleTrack) != FALSE; }, std::chrono::seconds(5)))
            throw std::runtime_error("worker-prepared original-layer preview did not enable image transforms");
        SendMessageW(scaleTrack, TBM_SETPOS, TRUE, 125);
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBPOSITION, 0), reinterpret_cast<LPARAM>(scaleTrack));
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("scale thumb tracking committed before the gesture ended");
        SendMessageW(scaleTrack, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(session.parent));
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("scale capture loss committed an interrupted draft");
        SendMessageW(scaleTrack, TBM_SETPOS, TRUE, 125);
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_ENDTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        if (!qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("scale release did not commit the completed gesture");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Undo did not restore the scale release baseline");

        // WM_CANCELMODE rolls back a pending slider gesture rather than committing it.
        SendMessageW(scaleTrack, TBM_SETPOS, TRUE, 145);
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        SendMessageW(scaleTrack, WM_CANCELMODE, 0, 0);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("scale WM_CANCELMODE did not restore its baseline");

        // T5: 8-handle resize drag (Esc rollback, proportional corner resize,
        // single-axis edge resize, and single-step Undo).
        SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
        if (hasVisibleStyle(imageOffsetXEdit) || windowText(adjustBtn) != L"调整容器内图片")
            throw std::runtime_error("T5 failed to exit imageContentAdjustMode before handle resize test");
        HWND containerWEdit = GetDlgItem(session.workspace, kContainerWControlId);
        HWND containerHEdit = GetDlgItem(session.workspace, kContainerHControlId);
        if (!containerWEdit || !containerHEdit)
            throw std::runtime_error("T5 container W/H controls unavailable");
        const double baseW = parseField(containerWEdit);
        const double baseH = parseField(containerHEdit);
        const double t5Zoom = qiewer::psdedit::CanvasZoomScale(session.workspace);
        const double t5FitLeft = canvasLeft + (canvasWidth - drawSize) / 2.0;
        const double t5FitTop = (canvasHeight - drawSize) / 2.0;
        const double t5Cx = t5FitLeft + drawSize * 0.5;
        const double t5Cy = t5FitTop + drawSize * 0.5;
        const double t5DrW = std::max(1.0, static_cast<double>(std::lround(drawSize * t5Zoom)));
        const double t5DrH = std::max(1.0, static_cast<double>(std::lround(drawSize * t5Zoom)));
        const double t5DrLeft = std::lround(t5Cx - t5DrW * 0.5);
        const double t5DrTop = std::lround(t5Cy - t5DrH * 0.5);
        const POINT brHandle{
            static_cast<LONG>(std::lround(t5DrLeft + (10.0 / 20.0) * t5DrW)),
            static_cast<LONG>(std::lround(t5DrTop + (8.0 / 20.0) * t5DrH))};
        const POINT rightHandle{
            static_cast<LONG>(std::lround(t5DrLeft + (10.0 / 20.0) * t5DrW)),
            static_cast<LONG>(std::lround(t5DrTop + (6.5 / 20.0) * t5DrH))};
        const LPARAM brPt = MAKELPARAM(brHandle.x, brHandle.y);
        const LPARAM brMoved = MAKELPARAM(brHandle.x + 40, brHandle.y + 30);
        const LPARAM rPt = MAKELPARAM(rightHandle.x, rightHandle.y);
        const LPARAM rMoved = MAKELPARAM(rightHandle.x + 40, rightHandle.y);

        // Esc cancels handle resize and restores baseline W/H.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, brPt);
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, brMoved);
        SendMessageW(preview, WM_KEYDOWN, VK_ESCAPE, 0);
        if (!IsWindow(session.workspace) || qiewer::psdedit::IsDirty(session.workspace) ||
            std::fabs(parseField(containerWEdit) - baseW) > 0.1 ||
            std::fabs(parseField(containerHEdit) - baseH) > 0.1)
            throw std::runtime_error("T5 Esc did not roll back handle resize");

        // Corner handle drag scales W and H proportionally in one history entry.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, brPt);
        SendMessageW(preview, WM_LBUTTONUP, 0, brMoved);
        if (!qiewer::psdedit::IsDirty(session.workspace) ||
            !(parseField(containerWEdit) > baseW + 0.5) ||
            !(parseField(containerHEdit) > baseH + 0.5))
            throw std::runtime_error("T5 BottomRight handle drag did not scale W and H");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace) ||
            std::fabs(parseField(containerWEdit) - baseW) > 0.1 ||
            std::fabs(parseField(containerHEdit) - baseH) > 0.1)
            throw std::runtime_error("T5 single Undo did not revert corner handle resize");

        // Edge handle drag scales W only while keeping H unchanged.
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, rPt);
        SendMessageW(preview, WM_LBUTTONUP, 0, rMoved);
        if (!qiewer::psdedit::IsDirty(session.workspace) ||
            !(parseField(containerWEdit) > baseW + 0.5) ||
            std::fabs(parseField(containerHEdit) - baseH) > 0.1)
            throw std::runtime_error("T5 Right handle drag did not perform single-axis W resize");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace) ||
            std::fabs(parseField(containerWEdit) - baseW) > 0.1 ||
            std::fabs(parseField(containerHEdit) - baseH) > 0.1)
            throw std::runtime_error("T5 single Undo did not revert Right handle resize");

        if (!qiewer::psdedit::RequestClose(session.workspace, false) || IsWindow(session.workspace))
            throw std::runtime_error("image-transaction workspace did not close cleanly");
        session.workspace = nullptr;
        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD quick-edit image transaction regression failed: " << error.what() << '\n';
        return false;
    }
}

std::optional<bool> isTestWindowStationVisible() {
    USEROBJECTFLAGS flags{};
    DWORD bytesNeeded = 0;
    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &flags,
                                   sizeof(flags), &bytesNeeded)) {
        return std::nullopt;
    }
    return (flags.dwFlags & WSF_VISIBLE) != 0;
}

using fasticc::numeric_scrub::detail::IsNumericScrubWindowVisible;

void showPart1TestWindow(HWND window, const char* role, int width, int height, UINT sizingFlags) {
    const BOOL positioned = SetWindowPos(window, nullptr, 0, 0, width, height,
        sizingFlags | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    const DWORD positionError = positioned ? ERROR_SUCCESS : GetLastError();
    if (positioned && IsNumericScrubWindowVisible(window)) return;

    DWORD sessionId = 0;
    const BOOL hasSession = ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    const auto stationVisible = isTestWindowStationVisible();

    std::string details = " (windowValid=" + std::to_string(IsWindow(window) != FALSE) +
        ", windowVisibleStyle=" + std::to_string(hasVisibleStyle(window)) +
        ", sessionId=" + (hasSession ? std::to_string(sessionId) : "unknown") +
        ", stationVisible=" +
        (stationVisible ? std::to_string(*stationVisible) : "unknown") + ")";
    std::string failure = std::string("Part 1 test ") + role;
    if (!positioned) {
        failure += " SetWindowPos failed, Win32 error=" + std::to_string(positionError);
    } else {
        failure += " failed the visibility check after successful SetWindowPos";
    }
    throw std::runtime_error(failure + details);
}

bool runPsdQuickEditPart1UiRegression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" /
        "psd_quick_edit_part1_clipping_numeric_regression.psd";
    TestFixtureCleanup fixtureCleanup{fixture};
    PsdQuickEditUiSession session;
    const auto parseNumber = [](const std::wstring& text) {
        wchar_t* end=nullptr;
        return wcstod(text.c_str(),&end);
    };
    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create Part 1 GUI fixture directory");
        write(fixture, makeClippedImagesPsd());
        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(0, L"STATIC", L"Qiewer PSD Part 1 GUI self-test parent",
            WS_POPUP, 0, 0, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("Part 1 parent creation failed");
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        const fasticc::numeric_scrub::detail::ScopedNumericScrubTestHost testHost(
            isTestWindowStationVisible() == false ? session.parent : nullptr);
#endif
        const int hostDpi = static_cast<int>(std::max(96u, GetDpiForWindow(session.parent)));
        showPart1TestWindow(session.parent, "host",
            MulDiv(1024, hostDpi, 96), MulDiv(900, hostDpi, 96), 0);
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("Part 1 workspace Open failed");
        HWND layerList=nullptr, preview=nullptr, moreCommands=nullptr, undo=nullptr;
        if (!pumpUntil([&]() {
                layerList=GetDlgItem(session.workspace,kLayerListControlId);
                preview=GetDlgItem(session.workspace,kImagePreviewControlId);
                moreCommands=GetDlgItem(session.workspace,1491);
                undo=GetDlgItem(session.workspace,kUndoControlId);
                return layerList && preview && moreCommands && undo &&
                    SendMessageW(layerList,LB_GETCOUNT,0,0)>=2 && IsWindowEnabled(moreCommands);
            }, std::chrono::seconds(5)))
            throw std::runtime_error("Part 1 PSD did not reach PreviewReady");
        showPart1TestWindow(session.workspace, "workspace", 0, 0, SWP_NOSIZE);
        const HWND viewFilter=GetDlgItem(session.workspace,kLayerViewFilterControlId);
        if (!viewFilter || SendMessageW(viewFilter,CB_GETCURSEL,0,0)!=1)
            throw std::runtime_error("PSD layer panel did not default to complete layers");
        int baseRow=-1, childRow=-1;
        for(int row=0;row<static_cast<int>(SendMessageW(layerList,LB_GETCOUNT,0,0));++row){
            const auto label=listBoxText(layerList,row);
            if(label.find(L"Base")!=std::wstring::npos && label.find(L"剪贴到")==std::wstring::npos) baseRow=row;
            if(label.find(L"Clipped")!=std::wstring::npos) childRow=row;
        }
        if(baseRow<0 || childRow<0) throw std::runtime_error("clipping fixture rows missing");
        if(listBoxText(layerList,childRow).find(L"剪贴到：Base")==std::wstring::npos)
            throw std::runtime_error("clipped layer row does not name its base");
        auto selectRow=[&](int row){
            SendMessageW(layerList,LB_SETCURSEL,static_cast<WPARAM>(row),0);
            sendCommand(session.workspace,kLayerListControlId,LBN_SELCHANGE,layerList);
        };
        selectRow(baseRow);
        const HWND independentButton=GetDlgItem(session.workspace,kClippingIndependentControlId);
        const HWND linkedButton=GetDlgItem(session.workspace,kClippingLinkedControlId);
        if(!independentButton || !linkedButton || !hasVisibleStyle(independentButton) ||
           !hasVisibleStyle(linkedButton))
            throw std::runtime_error("clipping base selection did not expose explicit move-mode controls");
        RECT previewClient{}; GetClientRect(preview,&previewClient);
        const int dpi=static_cast<int>(GetDpiForWindow(session.workspace));
        const int lw=MulDiv(previewClient.right,96,dpi), lh=MulDiv(previewClient.bottom,96,dpi);
        const int rail=qiewer::editorshell::kRailWidth;
        const int inspector=std::min(qiewer::editorshell::kInspectorWidth,std::max(220,lw-rail-1));
        const int left=MulDiv(rail,dpi,96), right=MulDiv(std::max(rail+1,lw-inspector),dpi,96);
        const int cw=right-left, ch=MulDiv(std::max(0,lh-qiewer::editorshell::kBottomPanelHeight),dpi,96);
        const double scale=std::min(std::max(1,cw-16)/20.0,std::max(1,ch-16)/20.0);
        const int dw=std::max(1,static_cast<int>(std::lround(20*scale))), dh=std::max(1,static_cast<int>(std::lround(20*scale)));
        const int drawLeft=left+(cw-dw)/2, drawTop=(ch-dh)/2;
        // Base-only interior point: outside the smaller clipped child.
        const int gx=drawLeft+static_cast<int>(std::lround(8.5*dw/20.0));
        const int gy=drawTop+static_cast<int>(std::lround(6.5*dh/20.0));
        const LPARAM start=MAKELPARAM(gx,gy);
        const LPARAM finish=MAKELPARAM(gx+std::max(6,dw/6),gy);
        auto dragBase=[&]() {
            SendMessageW(preview,WM_LBUTTONDOWN,MK_LBUTTON,start);
            SendMessageW(preview,WM_MOUSEMOVE,MK_LBUTTON,finish);
            SendMessageW(preview,WM_LBUTTONUP,0,finish);
        };
        const HWND containerX=GetDlgItem(session.workspace,kContainerXControlId);
        if(!containerX) throw std::runtime_error("container X property field missing");
        // Exercise native numeric capture on the fresh selection before the
        // clipping test changes revisions and retires its source preview jobs.
        const std::wstring numericBaseline = windowText(containerX);
        const UINT fieldDpi = GetDpiForWindow(containerX);
        const int dragPixels = MulDiv(48, static_cast<int>(fieldDpi ? fieldDpi : 96u), 96);
        const LPARAM scrubStart = MAKELPARAM(5,10);
        const LPARAM scrubFinish = MAKELPARAM(5 + dragPixels,10);
        const auto startNumericScrub = [&](const char* step) {
            if (!pumpUntil([&] {
                    return IsWindowEnabled(moreCommands) && IsWindowEnabled(containerX);
                }, std::chrono::seconds(5))) {
                throw std::runtime_error(std::string("numeric container field did not enable before ") + step);
            }
            if (!IsNumericScrubWindowVisible(session.workspace))
                throw std::runtime_error("Part 1 workspace was hidden during the numeric test");
            if (!IsNumericScrubWindowVisible(containerX)) {
                const HWND scroll = GetDlgItem(session.workspace, kPropertyScrollControlId);
                if (IsNumericScrubWindowVisible(scroll)) {
                    // Reveal the field through the same scrollbar commands
                    // used by the actual inspector at compact window sizes.
                    const auto scrollInspector = [&](WPARAM command) {
                        SendMessageW(session.workspace, WM_VSCROLL, command,
                            reinterpret_cast<LPARAM>(scroll));
                    };
                    scrollInspector(SB_TOP);
                    while (!IsNumericScrubWindowVisible(containerX)) {
                        const int previous = GetScrollPos(scroll, SB_CTL);
                        scrollInspector(SB_LINEDOWN);
                        if (GetScrollPos(scroll, SB_CTL) <= previous) break;
                    }
                }
                if (!IsNumericScrubWindowVisible(containerX))
                    throw std::runtime_error(std::string("inspector could not reveal the numeric field before ") + step);
            }
            SetFocus(preview);
            if (GetFocus() == containerX)
                throw std::runtime_error("numeric scrub field retained text-edit focus");
            SendMessageW(containerX, WM_LBUTTONDOWN, MK_LBUTTON, scrubStart);
            if (GetCapture() != containerX)
                throw std::runtime_error("numeric scrub did not acquire native mouse capture");
            SendMessageW(containerX, WM_MOUSEMOVE, MK_LBUTTON, scrubFinish);
            if (GetCapture() != containerX ||
                std::fabs(parseNumber(windowText(containerX)) - parseNumber(numericBaseline)) < 1e-3)
                throw std::runtime_error("numeric scrub did not retain capture and change the live value");
        };
        startNumericScrub("Esc cancellation");
        SendMessageW(containerX,WM_KEYDOWN,VK_ESCAPE,0);
        if(qiewer::psdedit::IsDirty(session.workspace) || windowText(containerX)!=numericBaseline)
            throw std::runtime_error("numeric scrub Esc did not cancel and restore the field");
        // Cancellation restores a snapshot without presentation-only source
        // previews. Reselect through the layer list to request the fresh source.
        selectRow(baseRow);
        startNumericScrub("commit");
        SendMessageW(containerX, WM_LBUTTONUP, 0, scrubFinish);
        if(!qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("numeric scrub drag did not commit through the PSD transaction");
        if(std::fabs(parseNumber(windowText(containerX))-parseNumber(numericBaseline))<1e-3)
            throw std::runtime_error("numeric scrub drag did not retain the committed value");
        sendCommand(session.workspace,kUndoControlId,BN_CLICKED,undo);
        if(qiewer::psdedit::IsDirty(session.workspace) || windowText(containerX)!=numericBaseline)
            throw std::runtime_error("Undo did not restore numeric scrub baseline");
        selectRow(childRow);
        const double childBefore=parseNumber(windowText(containerX));
        selectRow(baseRow);
        dragBase();
        if(!qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("base drag did not commit a transaction");
        selectRow(childRow);
        const double childAfterIndependent=parseNumber(windowText(containerX));
        if(std::fabs(childAfterIndependent-childBefore)>1e-6)
            throw std::runtime_error("default independent clipping move changed the clipped child");
        sendCommand(session.workspace,kUndoControlId,BN_CLICKED,undo);
        if(qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Undo did not restore the independent drag baseline");
        selectRow(baseRow);
        sendCommand(session.workspace,kClippingLinkedControlId,BN_CLICKED,linkedButton);
        dragBase();
        if(!qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("linked base drag did not commit a transaction");
        selectRow(childRow);
        const double childAfterLinked=parseNumber(windowText(containerX));
        if(!(childAfterLinked>childAfterIndependent+1e-3))
            throw std::runtime_error("linked clipping move did not move the capable clipped child");
        sendCommand(session.workspace,kUndoControlId,BN_CLICKED,undo);
        if(qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("one Undo did not restore base and linked child together");
        if(!qiewer::psdedit::RequestClose(session.workspace,false) || IsWindow(session.workspace))
            throw std::runtime_error("Part 1 workspace did not close cleanly");
        session.workspace=nullptr;
        return true;
    } catch(const std::exception& error) {
        std::cerr << "PSD Part 1 clipping/numeric GUI regression failed: " << error.what() << '\n';
        return false;
    }
}


// Batch interactions enter through the real list, edit, drop and command HWNDs.
constexpr int kBatchListId = 1340;
constexpr int kBatchSearchId = 1341;
constexpr int kBatchEditId = 1343;
constexpr int kBatchPackageId = 1370;
constexpr int kBatchCancelId = 1346;
constexpr int kBatchApplyId = 1347;
constexpr int kBatchBeforeId = 1371;
constexpr int kBatchAfterId = 1372;
constexpr int kBatchTextId = 1373;
constexpr int kBatchImageId = 1374;
constexpr int kBatchPropertyToggleId = 1379;

// The batch workspace uses a variable-height, owner-drawn LISTBOX.
int batchItemCount(HWND list) {
    return static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
}

int batchCaretRow(HWND list) {
    return static_cast<int>(SendMessageW(list, LB_GETCARETINDEX, 0, 0));
}

int batchSelectedRow(HWND list) {
    for (int row = 0; row < batchItemCount(list); ++row)
        if (SendMessageW(list, LB_GETSEL, row, 0) > 0) return row;
    return -1;
}

void selectBatchTestRow(HWND list, int row) {
    SendMessageW(list, LB_SETSEL, FALSE, -1);
    if (row < 0) return;
    if (SendMessageW(list, LB_SETSEL, TRUE, row) == LB_ERR ||
        SendMessageW(list, LB_SETCARETINDEX, row, FALSE) == LB_ERR)
        throw std::runtime_error("cannot select batch row");
    sendCommand(GetParent(list), kBatchListId, LBN_SELCHANGE, list);
}

std::wstring batchItemName(HWND list, int row) {
    return listBoxText(list, row);
}

int batchRowNamed(HWND list, const std::wstring& name) {
    for (int row = 0; row < batchItemCount(list); ++row)
        if (batchItemName(list, row) == name) return row;
    return -1;
}

std::optional<LPARAM> batchItemKey(HWND list, int row) {
    if (!list || row < 0) return std::nullopt;
    const LRESULT key = SendMessageW(list, LB_GETITEMDATA, row, 0);
    if (key == LB_ERR) return std::nullopt;
    return static_cast<LPARAM>(key);
}

int batchRowForKey(HWND list, LPARAM key) {
    for (int row = 0; row < batchItemCount(list); ++row)
        if (batchItemKey(list, row) == key) return row;
    return -1;
}

RECT batchWindowRect(HWND window) {
    RECT rect{};
    if (!window || !GetWindowRect(window, &rect)) throw std::runtime_error("batch control has no rectangle");
    return rect;
}

bool batchItemRect(HWND list, int row, RECT* rect) {
    return row >= 0 && SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(rect)) != LB_ERR;
}

POINT batchRowPoint(HWND list, int row) {
    RECT rect{}, client{};
    GetClientRect(list, &client);
    if (!batchItemRect(list, row, &rect)) throw std::runtime_error("batch row is unavailable");
    if (rect.top < client.top || rect.bottom > client.bottom) {
        SendMessageW(list, LB_SETTOPINDEX, row, 0);
        if (!batchItemRect(list, row, &rect)) throw std::runtime_error("batch row is not visible");
    }
    const int x = rect.left + MulDiv(75, static_cast<int>(GetDpiForWindow(list)), 96);
    const int y = rect.top + std::min(MulDiv(12, static_cast<int>(GetDpiForWindow(list)), 96),
                                      static_cast<int>(rect.bottom - rect.top) / 2);
    const LRESULT hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, MAKELPARAM(x, y));
    if (x >= rect.right || y < client.top || y >= client.bottom ||
        HIWORD(hit) || LOWORD(hit) != row)
        throw std::runtime_error("batch row hit test failed");
    return POINT{x, y};
}

void postBatchClick(HWND window, LPARAM point) {
    // Native controls may enter a mouse-tracking loop during button-down.
    // Queue both messages first so the matching button-up is available to it.
    if (!PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point) ||
        !PostMessageW(window, WM_LBUTTONUP, 0, point))
        throw std::runtime_error("cannot queue batch click");
    (void)pumpUntil([] { return true; }, std::chrono::milliseconds(0));
}

void collapseBatchTestRow(HWND list, int row) {
    RECT before{}, after{};
    if (!batchItemRect(list, row, &before)) throw std::runtime_error("batch row missing before collapse");
    const POINT point = batchRowPoint(list, row);
    postBatchClick(list, MAKELPARAM(point.x, point.y));
    if (!batchItemRect(list, row, &after) || after.bottom - after.top >= before.bottom - before.top ||
        batchSelectedRow(list) != row)
        throw std::runtime_error("batch row did not collapse while retaining selection");
}

void clickBatchRow(HWND list, int row) {
    const POINT point = batchRowPoint(list, row);
    postBatchClick(list, MAKELPARAM(point.x, point.y));
    // A row click expands the drawer. F2 enters its native text editor.
    SendMessageW(list, WM_KEYDOWN, VK_F2, 1);
}

void batchCtrlEnter(HWND edit) {
    BYTE previous[256]{}, keys[256]{};
    if (!GetKeyboardState(previous)) throw std::runtime_error("cannot read thread keyboard state");
    std::copy(std::begin(previous), std::end(previous), std::begin(keys));
    keys[VK_CONTROL] |= 0x80;
    keys[VK_LCONTROL] |= 0x80;
    if (!SetKeyboardState(keys)) throw std::runtime_error("cannot set thread Ctrl state");
    SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 1);
    SendMessageW(edit, WM_KEYUP, VK_RETURN, 0xC0000001);
    if (!SetKeyboardState(previous)) throw std::runtime_error("cannot restore thread keyboard state");
}

HGLOBAL makeBatchDropStorage(const std::vector<std::wstring>& paths, POINT point = {}) noexcept {
    if (paths.empty() || paths.size() > 16u) return nullptr;
    size_t chars = 1;
    for (const auto& path : paths) {
        if (path.empty() || path.size() >= 32768u) return nullptr;
        chars += path.size() + 1;
    }
    HGLOBAL memory = GlobalAlloc(GHND, sizeof(DROPFILES) + chars * sizeof(wchar_t));
    if (!memory) return nullptr;
    auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
    if (!drop) { GlobalFree(memory); return nullptr; }
    drop->pFiles = static_cast<DWORD>(sizeof(DROPFILES));
    drop->pt = point;
    drop->fWide = TRUE;
    auto* dest = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(drop) + sizeof(DROPFILES));
    for (const auto& path : paths) {
        dest = std::copy(path.begin(), path.end(), dest);
        *dest++ = L'\0';
    }
    *dest = L'\0';
    GlobalUnlock(memory);
    return memory;
}

void batchDrop(HWND workspace, HWND list, POINT point, const std::vector<std::wstring>& paths) {
    MapWindowPoints(list, workspace, &point, 1);
    HGLOBAL memory = makeBatchDropStorage(paths, point);
    if (!memory) throw std::runtime_error("cannot allocate batch drop");
    // The production WM_DROPFILES handler owns the HDROP and calls DragFinish.
    SendMessageW(workspace, WM_DROPFILES, reinterpret_cast<WPARAM>(memory), 0);
}

// Every GetData returns a fresh HGLOBAL. The IDropTarget releases each
// STGMEDIUM through ReleaseStgMedium after reading it.
class BatchTestDataObject final : public IDataObject {
    ULONG references_ = 1;
    std::vector<std::wstring> paths_;
public:
    explicit BatchTestDataObject(std::vector<std::wstring> paths) : paths_(std::move(paths)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDataObject) return E_NOINTERFACE;
        *object = static_cast<IDataObject*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override {
        if (!format) return E_POINTER;
        return format->cfFormat == CF_HDROP && format->dwAspect == DVASPECT_CONTENT &&
            format->lindex == -1 && (format->tymed & TYMED_HGLOBAL) ? S_OK : DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override {
        if (!medium) return E_POINTER;
        *medium = {};
        const HRESULT result = QueryGetData(format);
        if (FAILED(result)) return result;
        HGLOBAL memory = makeBatchDropStorage(paths_);
        if (!memory) return STG_E_MEDIUMFULL;
        medium->tymed = TYMED_HGLOBAL;
        medium->hGlobal = memory;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC** out) override {
        if (out) *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD* connection) override {
        if (connection) *connection = 0;
        return OLE_E_ADVISENOTSUPPORTED;
    }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA** out) override {
        if (out) *out = nullptr;
        return OLE_E_ADVISENOTSUPPORTED;
    }
};

std::vector<uint8_t> makeBatchReplacementBmp(bool alternate = false) {
    // 2x2, 24-bit BI_RGB, with DWORD-aligned scanlines.
    std::vector<uint8_t> bytes{
        'B','M',70,0,0,0,0,0,0,0,54,0,0,0,
        40,0,0,0,2,0,0,0,2,0,0,0,1,0,24,0,
        0,0,0,0,16,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        0,0,255,0,255,0,0,0,255,0,0,255,255,255,0,0
    };
    if (alternate) {
        for (size_t pixel : {54u, 57u, 62u, 65u}) std::swap(bytes[pixel], bytes[pixel + 2]);
    }
    return bytes;
}

// A batch GUI regression must fail if production unexpectedly opens a modal
// dialog. Prevent creating the dialog on this test thread without choosing any
// answer to a save, discard or confirmation prompt.
thread_local bool batchDialogAttempted = false;

LRESULT CALLBACK batchDialogHook(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HCBT_CREATEWND && lParam) {
        const auto* creation = reinterpret_cast<const CBT_CREATEWNDW*>(lParam);
        const wchar_t* name = creation->lpcs ? creation->lpcs->lpszClass : nullptr;
        const bool dialogClass = name && (IS_INTRESOURCE(name)
            ? reinterpret_cast<ULONG_PTR>(name) == 32770u
            : _wcsicmp(name, L"#32770") == 0);
        if (dialogClass) {
            batchDialogAttempted = true;
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wParam, lParam);
}

struct BatchDialogGuard {
    HHOOK hook = nullptr;
    BatchDialogGuard() {
        batchDialogAttempted = false;
        hook = SetWindowsHookExW(WH_CBT, batchDialogHook, nullptr, GetCurrentThreadId());
        if (!hook) throw std::runtime_error("cannot monitor unexpected batch dialogs");
    }
    ~BatchDialogGuard() { if (hook) UnhookWindowsHookEx(hook); }
    void check() const {
        if (batchDialogAttempted) throw std::runtime_error("batch operation attempted an unexpected dialog");
    }
};

void batchStage(const char* stage) {
    std::cout << "PSD_BATCH_GUI stage=" << stage << std::endl;
}

// Visible, disposable host for manual batch acceptance. It only opens a project
// test artifact and never drives editor commands or answers a dialog.
constexpr wchar_t kBatchInteractiveHostClass[] = L"QiewerPsdBatchInteractiveHost";
constexpr UINT_PTR kBatchInteractiveTimer = 1;

LRESULT CALLBACK batchInteractiveHostProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* session = reinterpret_cast<PsdQuickEditUiSession*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_SIZE && session && session->workspace && qiewer::psdedit::IsWorkspace(session->workspace)) {
        RECT client{};
        if (GetClientRect(hwnd, &client)) qiewer::psdedit::Resize(session->workspace, client);
        return 0;
    }
    if (msg == WM_CLOSE || (msg == WM_TIMER && wParam == kBatchInteractiveTimer) ||
        msg == qiewer::psdedit::kMessageQuickEditClosed) {
        PostQuitMessage(0);
        return 0;
    }
    if (msg == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

std::filesystem::path batchInteractiveProjectRoot() {
    auto candidate = std::filesystem::canonical(std::filesystem::current_path());
    for (;;) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(
                candidate / "external" / "PsdQuickEdit" / "tests" / "core_selftest.cpp", ec))
            return candidate;
        const auto parent = candidate.parent_path();
        if (parent == candidate || parent.empty())
            throw std::runtime_error("run batch acceptance from the Qiewer project or its build directory");
        candidate = parent;
    }
}

int runPsdBatchInteractive(const std::filesystem::path& path) {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    try {
        const auto project = batchInteractiveProjectRoot();
        const auto root = std::filesystem::canonical(project / "test_artifacts");
        const auto source = std::filesystem::canonical(path);
        if (!std::filesystem::equivalent(root.parent_path(), project) ||
            !std::filesystem::is_regular_file(source) || _wcsicmp(source.extension().c_str(), L".psd") != 0)
            throw std::runtime_error("batch acceptance requires a PSD copy inside project test_artifacts");
        bool inside = false;
        for (auto parent = source.parent_path(); !parent.empty();) {
            if (std::filesystem::equivalent(parent, root)) { inside = true; break; }
            const auto next = parent.parent_path();
            if (next == parent) break;
            parent = next;
        }
        if (!inside) throw std::runtime_error("batch PSD resolves outside project test_artifacts");

        const auto previousDpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previousDpi) throw std::runtime_error("cannot set batch host thread DPI awareness");
        struct RestoreBatchDpi {
            DPI_AWARENESS_CONTEXT previous;
            ~RestoreBatchDpi() { SetThreadDpiAwarenessContext(previous); }
        } restoreDpi{previousDpi};
        ControlledPsdGuiEnvironment controlled;
        HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSW hostClass{};
        hostClass.lpfnWndProc = batchInteractiveHostProc;
        hostClass.hInstance = instance;
        hostClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        hostClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        hostClass.lpszClassName = kBatchInteractiveHostClass;
        if (!RegisterClassW(&hostClass)) throw std::runtime_error("cannot register batch acceptance host");
        struct UnregisterBatchClass {
            HINSTANCE instance;
            ~UnregisterBatchClass() { UnregisterClassW(kBatchInteractiveHostClass, instance); }
        } unregisterClass{instance};

        PsdQuickEditUiSession session;
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
            throw std::runtime_error("cannot locate desktop work area");
        const int width = std::min(1200, static_cast<int>(work.right - work.left));
        const int height = std::min(850, static_cast<int>(work.bottom - work.top));
        session.parent = CreateWindowExW(0, kBatchInteractiveHostClass, L"PSD batch acceptance",
            WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, work.left, work.top, width, height,
            nullptr, nullptr, instance, &session);
        if (!session.parent) throw std::runtime_error("cannot create batch acceptance host");
        ShowWindow(session.parent, SW_SHOWNORMAL);
        UpdateWindow(session.parent);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = source.wstring();
        options.generation = 1;
        options.animateEntry = false;
        options.deferShowUntilReady = false;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("cannot open batch acceptance PSD");
        RECT client{};
        if (GetClientRect(session.parent, &client)) qiewer::psdedit::Resize(session.workspace, client);
        if (!SetTimer(session.parent, kBatchInteractiveTimer, 180000u, nullptr))
            throw std::runtime_error("cannot start batch acceptance deadline");

        std::cout << "PSD_BATCH_INTERACTIVE status=open deadline_s=180 dpi="
                  << GetDpiForWindow(session.parent) << " unsaved_changes_discarded_on_exit"
                  << std::endl;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
        bool quit = false;
        while (!quit && IsWindow(session.parent) && std::chrono::steady_clock::now() < deadline) {
            MSG msg{};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { quit = true; break; }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!quit) MsgWaitForMultipleObjectsEx(0, nullptr, 50u, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }
        if (IsWindow(session.parent)) KillTimer(session.parent, kBatchInteractiveTimer);
        std::cout << "PSD_BATCH_INTERACTIVE status=closed" << std::endl;
        // Session destruction force-closes this workspace, destroys the host
        // and joins the existing native workers.
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PSD_BATCH_INTERACTIVE failed=" << error.what() << '\n';
        return 1;
    }
#else
    (void)path;
    std::cerr << "PSD_BATCH_INTERACTIVE requires a test-hooks build\n";
    return 1;
#endif
}


int runPsdQuickEditRealBatchRegression(const std::filesystem::path& psdPath,
                                       const std::filesystem::path& imagePath) {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    std::string stage = "validate-paths";
    const auto logStage = [&] { std::cout << "PSD_BATCH_REAL stage=" << stage << std::endl; };
    try {
        const auto project = batchInteractiveProjectRoot();
        const auto artifacts = std::filesystem::canonical(project / "test_artifacts");
        if (!std::filesystem::equivalent(artifacts.parent_path(), project))
            throw std::runtime_error("project test_artifacts root resolved unexpectedly");
        const auto insideArtifacts = [&](const std::filesystem::path& file) {
            for (auto parent = file.parent_path(); !parent.empty();) {
                if (std::filesystem::equivalent(parent, artifacts)) return true;
                const auto next = parent.parent_path();
                if (next == parent) break;
                parent = next;
            }
            return false;
        };
        const auto psd = std::filesystem::canonical(psdPath);
        const auto image = std::filesystem::canonical(imagePath);
        if (!std::filesystem::is_regular_file(psd) || _wcsicmp(psd.extension().c_str(), L".psd") != 0 ||
            !std::filesystem::is_regular_file(image) ||
            (_wcsicmp(image.extension().c_str(), L".jpg") != 0 &&
             _wcsicmp(image.extension().c_str(), L".jpeg") != 0) ||
            !insideArtifacts(psd) || !insideArtifacts(image))
            throw std::runtime_error("real batch inputs must be PSD and JPG copies inside project test_artifacts");
        logStage();

        const auto previousDpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        if (!previousDpi) throw std::runtime_error("cannot set real batch test thread DPI awareness");
        struct RestoreRealBatchDpi {
            DPI_AWARENESS_CONTEXT previous;
            ~RestoreRealBatchDpi() { SetThreadDpiAwarenessContext(previous); }
        } restoreDpi{previousDpi};
        ControlledPsdGuiEnvironment controlled;
        BatchDialogGuard dialogs;
        PsdQuickEditUiSession session;
        HINSTANCE instance = GetModuleHandleW(nullptr);
        // Keep the host off screen while preserving normal window visibility and focus.
        session.parent = CreateWindowExW(0, L"STATIC", L"PSD real batch self-test",
            WS_POPUP, -30000, -30000, 1200, 850, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("real batch host creation failed");
        ShowWindow(session.parent, SW_SHOWNOACTIVATE);

        stage = "open";
        logStage();
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = psd.wstring();
        options.generation = 1;
        options.animateEntry = false;
        options.deferShowUntilReady = false;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("real batch workspace Open failed");
        const HWND workspace = session.workspace;
        stage = "wait-ready";
        logStage();
        HWND tool = nullptr;
        const HWND layers = GetDlgItem(workspace, kLayerListControlId);
        const HWND more = GetDlgItem(workspace, 1491);
        if (!pumpUntil([&] {
                tool = GetDlgItem(workspace, kToolBatchControlId);
                return tool && layers && more && IsWindowEnabled(tool) && IsWindowEnabled(more) &&
                    SendMessageW(layers, LB_GETCOUNT, 0, 0) >= 2;
            }, std::chrono::seconds(60)))
            throw std::runtime_error("real PSD and preview did not become ready within 60 seconds");
        dialogs.check();

        stage = "open-batch";
        logStage();
        sendCommand(workspace, kToolBatchControlId, BN_CLICKED, tool);
        const HWND list = GetDlgItem(workspace, kBatchListId);
        const HWND edit = GetDlgItem(workspace, kBatchEditId);
        const HWND apply = GetDlgItem(workspace, kBatchApplyId);
        const HWND cancel = GetDlgItem(workspace, kBatchCancelId);
        const HWND imageFilter = GetDlgItem(workspace, kBatchImageId);
        if (!list || !edit || !apply || !cancel || !imageFilter)
            throw std::runtime_error("real batch controls were not created");
        const auto oneItemReady = [&] {
            return IsWindowEnabled(apply) && windowText(apply).find(L"1") != std::wstring::npos;
        };
        const auto reportState = [&] {
            const std::wstring label = windowText(apply);
            const int bytes = WideCharToMultiByte(CP_UTF8, 0, label.data(),
                static_cast<int>(label.size()), nullptr, 0, nullptr, nullptr);
            std::string utf8(bytes > 0 ? static_cast<size_t>(bytes) : 0u, '\0');
            if (bytes > 0) WideCharToMultiByte(CP_UTF8, 0, label.data(),
                static_cast<int>(label.size()), utf8.data(), bytes, nullptr, nullptr);
            std::cerr << "PSD_BATCH_REAL state stage=" << stage
                      << " applyEnabled=" << IsWindowEnabled(apply) << " applyLabel=[" << utf8 << "]"
                      << " applyVisible=" << hasVisibleStyle(apply)
                      << " beforeVisible=" << hasVisibleStyle(GetDlgItem(workspace, kBatchBeforeId))
                      << " afterVisible=" << hasVisibleStyle(GetDlgItem(workspace, kBatchAfterId))
                      << " rows=" << batchItemCount(list)
                      << " selected=" << batchSelectedRow(list) << std::endl;
        };

        stage = "text-draft";
        logStage();
        if (batchItemCount(list) < 1) throw std::runtime_error("real PSD has no initial text batch row");
        clickBatchRow(list, 0);
        if (GetFocus() != edit) throw std::runtime_error("real text row did not open its inline editor");
        setTextThroughProductionCommand(workspace, edit, L"\u554a");
        if (!pumpUntil(oneItemReady, std::chrono::seconds(8))) {
            reportState();
            throw std::runtime_error("real text draft did not enable one-item Apply");
        }
        dialogs.check();
        stage = "cancel-text-draft";
        logStage();
        sendCommand(workspace, kBatchCancelId, BN_CLICKED, cancel);
        if (IsWindowEnabled(apply) || qiewer::psdedit::IsDirty(workspace))
            throw std::runtime_error("cancelling the temporary text draft changed the real PSD");

        stage = "select-image-row-2";
        logStage();
        sendCommand(workspace, kBatchImageId, BN_CLICKED, imageFilter);
        if (batchItemCount(list) < 2)
            throw std::runtime_error("real PSD has fewer than two image batch rows");
        selectBatchTestRow(list, 1);
        if (batchSelectedRow(list) != 1)
            throw std::runtime_error("real second image row was not selected");
        stage = "drop-real-jpg";
        logStage();
        batchDrop(workspace, list, batchRowPoint(list, 1), {image.wstring()});
        dialogs.check();
        stage = "wait-image-apply";
        logStage();
        if (!pumpUntil(oneItemReady, std::chrono::seconds(8))) {
            reportState();
            throw std::runtime_error("real JPG drop did not enable one-item Apply within 8 seconds");
        }
        dialogs.check();
        stage = "force-close-unsaved";
        logStage();
        qiewer::psdedit::ForceClose(workspace);
        session.workspace = nullptr;
        stage = "done";
        logStage();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PSD_BATCH_REAL failed stage=" << stage << " error=" << error.what() << '\n';
        return 1;
    }
#else
    (void)psdPath;
    (void)imagePath;
    std::cerr << "PSD_BATCH_REAL requires a test-hooks build\n";
    return 1;
#endif
}

bool runPsdQuickEditBatchInlineRegression() {
    const auto root = std::filesystem::current_path() / "test_artifacts";
    const auto fixture = root / "psd_batch_inline_regression.psd";
    const auto replacement = root / "psd_batch_replacement_b.bmp";
    const auto other = root / "psd_batch_replacement_other.bmp";
    const auto unsupported = root / "psd_batch_unsupported.txt";
    const auto canvasFixture = root / "psd_batch_canvas_text.psd";
    TestFixtureCleanup cleanFixture{fixture}, cleanReplacement{replacement}, cleanOther{other},
        cleanUnsupported{unsupported}, cleanCanvas{canvasFixture};
    PsdQuickEditUiSession session;
    try {
        ControlledPsdGuiEnvironment controlled;
        BatchDialogGuard dialogs;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        struct BatchDpiGuard {
            ~BatchDpiGuard() { qiewer::psdedit::SetControlledWorkspaceDpiOverride(0u); }
        } dpiGuard;
#endif
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        if (ec) throw std::runtime_error("cannot create batch test directory");
        write(fixture, makeRasterPsd(true, true));
        write(replacement, makeBatchReplacementBmp());
        write(other, makeBatchReplacementBmp(true));
        write(unsupported, {'n','o','t',' ','a','n',' ','i','m','a','g','e'});
        if (!std::filesystem::exists(fixture) || !std::filesystem::exists(replacement) ||
            !std::filesystem::exists(other) || !std::filesystem::exists(unsupported))
            throw std::runtime_error("cannot write batch test fixtures");
        // Layer names deliberately differ from the text content.
        const auto fixtureDocument = psdtext::Document::load(fixture);
        if (fixtureDocument.textLayerCount() != 2 ||
            fixtureDocument.textLayer(0).name_utf8 != "RasterText" ||
            fixtureDocument.textLayer(0).text_utf8 != "Hello" ||
            fixtureDocument.textLayer(1).name_utf8 != "OtherText" ||
            fixtureDocument.textLayer(1).text_utf8 != "Other")
            throw std::runtime_error("batch fixture must distinguish names from text content");

        HINSTANCE instance = GetModuleHandleW(nullptr);
        // A visible off-screen parent preserves real focus and child visibility
        // without covering the user's desktop.
        session.parent = CreateWindowExW(0, L"STATIC", L"PSD batch self-test",
            WS_POPUP, -30000, -30000, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("batch test parent creation failed");
        ShowWindow(session.parent, SW_SHOWNOACTIVATE);
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = false;
        options.animateEntry = false;
        batchStage("open");
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("batch workspace Open failed");
        const HWND workspace = session.workspace;
        HWND tool = nullptr;
        batchStage("wait-ready");
        if (!pumpUntil([&] {
                tool = GetDlgItem(workspace, kToolBatchControlId);
                const HWND layers = GetDlgItem(workspace, kLayerListControlId);
                const HWND more = GetDlgItem(workspace, 1491);
                return tool && layers && more && IsWindowEnabled(tool) && IsWindowEnabled(more) &&
                    SendMessageW(layers, LB_GETCOUNT, 0, 0) >= 2 && hasVisibleStyle(workspace);
            }, std::chrono::seconds(15)))
            throw std::runtime_error("batch document and preview did not become ready");
        dialogs.check();
        batchStage("ready");
        sendCommand(workspace, kToolBatchControlId, BN_CLICKED, tool);
        const HWND list = GetDlgItem(workspace, kBatchListId);
        const HWND search = GetDlgItem(workspace, kBatchSearchId);
        const HWND edit = GetDlgItem(workspace, kBatchEditId);
        const HWND cancel = GetDlgItem(workspace, kBatchCancelId);
        const HWND apply = GetDlgItem(workspace, kBatchApplyId);
        const HWND before = GetDlgItem(workspace, kBatchBeforeId);
        const HWND after = GetDlgItem(workspace, kBatchAfterId);
        const HWND package = GetDlgItem(workspace, kBatchPackageId);
        const HWND textFilter = GetDlgItem(workspace, kBatchTextId);
        const HWND imageFilter = GetDlgItem(workspace, kBatchImageId);
        const HWND propertyToggle = GetDlgItem(workspace, kBatchPropertyToggleId);
        const HWND undo = GetDlgItem(workspace, kUndoControlId);
        if (!list || !search || !edit || !cancel || !apply || !before || !after || !package ||
            !textFilter || !imageFilter || !propertyToggle || !undo)
            throw std::runtime_error("batch controls were not created");
        const auto filter = [&](int id, HWND button) { sendCommand(workspace, id, BN_CLICKED, button); };
        const auto draftCount = [&](int count) {
            return hasVisibleStyle(before) && hasVisibleStyle(after) && hasVisibleStyle(apply) &&
                windowText(apply).find(std::to_wstring(count)) != std::wstring::npos;
        };
        const auto requireSelectedText = [&]() {
            DWORD first = 1, last = 0;
            SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
            if (GetFocus() != edit || !hasVisibleStyle(edit) || first != 0 ||
                last != windowText(edit).size() || last == 0)
                throw std::runtime_error("batch inline editor did not focus and select its text");
        };

        const auto requireInlineRow = [&](int row, UINT dpi) {
            RECT rowRect{}, editRect{};
            if (row < 0 || batchCaretRow(list) != row || !hasVisibleStyle(edit) ||
                !batchItemRect(list, row, &rowRect) || !GetWindowRect(edit, &editRect))
                throw std::runtime_error("batch inline editor disappeared");
            MapWindowPoints(HWND_DESKTOP, list, reinterpret_cast<POINT*>(&editRect), 2);
            const int expectedLeft = rowRect.left + MulDiv(10, static_cast<int>(dpi), 96);
            const int expectedHeight = MulDiv(64, static_cast<int>(dpi), 96);
            if (std::abs(editRect.left - expectedLeft) > 2 ||
                std::abs((editRect.bottom - editRect.top) - expectedHeight) > 2 ||
                editRect.top < rowRect.top || editRect.bottom > rowRect.bottom || editRect.right > rowRect.right)
                throw std::runtime_error("batch inline editor escaped its row at DPI " + std::to_string(dpi));
        };

        batchStage("first-text");
        filter(kBatchTextId, textFilter);
        if (batchItemCount(list) != 2) throw std::runtime_error("batch fixture needs two text rows");
        const int helloRow = batchRowNamed(list, L"Hello");
        const int otherRow = batchRowNamed(list, L"Other");
        const auto helloKey = batchItemKey(list, helloRow);
        if (helloRow < 0 || otherRow < 0 || !helloKey ||
            batchRowNamed(list, L"RasterText") >= 0 || batchRowNamed(list, L"OtherText") >= 0)
            throw std::runtime_error("batch text rows must show content instead of layer names");
        if (hasVisibleStyle(propertyToggle))
            throw std::runtime_error("collapsed batch view shows a full-width adjustment button");
        const LONG_PTR editStyle = GetWindowLongPtrW(edit, GWL_STYLE);
        if (!(editStyle & ES_MULTILINE) || (editStyle & WS_VSCROLL))
            throw std::runtime_error("batch inline editor must be multiline without a vertical scrollbar");
        {
            const UINT dpi = GetDpiForWindow(workspace);
            const auto px = [dpi](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
            const RECT headerRect = batchWindowRect(package);
            const RECT textTab = batchWindowRect(textFilter);
            const RECT imageTab = batchWindowRect(imageFilter);
            const RECT searchRect = batchWindowRect(search);
            const RECT listRect = batchWindowRect(list);
            const auto requireDistance = [](int actual, int expected, const char* name) {
                if (std::abs(actual - expected) > 2)
                    throw std::runtime_error(std::string("batch layout ") + name + " actual=" +
                        std::to_string(actual) + " expected=" + std::to_string(expected));
            };
            // The segment row has 2-DIP padding around its 24-DIP buttons.
            requireDistance(headerRect.bottom - headerRect.top, px(28), "header height");
            requireDistance(textTab.top - headerRect.bottom, px(10), "header to tab");
            requireDistance(textTab.bottom - textTab.top, px(24), "text tab height");
            requireDistance(imageTab.top, textTab.top, "tab alignment");
            requireDistance(imageTab.bottom, textTab.bottom, "tab alignment bottom");
            requireDistance(imageTab.left - textTab.right, px(2), "tab gap");
            requireDistance(textTab.left - searchRect.left, px(2), "text tab inset");
            requireDistance(searchRect.right - imageTab.right, px(2), "image tab inset");
            requireDistance(searchRect.top - textTab.bottom, px(8), "tab to search");
            requireDistance(searchRect.bottom - searchRect.top, px(28), "search height");
            requireDistance(listRect.top - searchRect.bottom, px(6), "search to list");
            requireDistance(searchRect.left, listRect.left, "left alignment");
            requireDistance(searchRect.right, listRect.right, "right alignment");
        }
        clickBatchRow(list, 0);
        requireSelectedText();
        // Re-clicking the same native edit must move the caret, not reselect all.
        SendMessageW(edit, EM_SETSEL, 2, 2);
        RECT editClient{};
        GetClientRect(edit, &editClient);
        const LPARAM editPoint = MAKELPARAM(std::min(12L, editClient.right - 1),
            (editClient.top + editClient.bottom) / 2);
        postBatchClick(edit, editPoint);
        DWORD caretStart = 0, caretEnd = 1;
        SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&caretStart), reinterpret_cast<LPARAM>(&caretEnd));
        if (GetFocus() != edit || caretStart != caretEnd)
            throw std::runtime_error("re-clicking the inline editor selected the whole text");

#if defined(QIEWER_ENABLE_TEST_HOOKS)
        for (const auto& [dpi, logicalWidth, logicalHeight] :
             std::vector<std::tuple<UINT, int, int>>{{96u, 1024, 768}, {144u, 1024, 768},
                                                   {192u, 1024, 768}, {96u, 800, 600}}) {
            qiewer::psdedit::SetControlledWorkspaceDpiOverride(dpi);
            const int width = MulDiv(logicalWidth, static_cast<int>(dpi), 96);
            const int height = MulDiv(logicalHeight, static_cast<int>(dpi), 96);
            SetWindowPos(session.parent, nullptr, 0, 0, width, height,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
#ifdef WM_DPICHANGED_AFTERPARENT
            SendMessageW(workspace, WM_DPICHANGED_AFTERPARENT, 0, 0);
#endif
            qiewer::psdedit::Resize(workspace, RECT{0, 0, width, height});
            requireInlineRow(batchCaretRow(list), dpi);
        }
        qiewer::psdedit::SetControlledWorkspaceDpiOverride(0u);
        SetWindowPos(session.parent, nullptr, 0, 0, 1024, 768, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
#ifdef WM_DPICHANGED_AFTERPARENT
        SendMessageW(workspace, WM_DPICHANGED_AFTERPARENT, 0, 0);
#endif
        qiewer::psdedit::Resize(workspace, RECT{0, 0, 1024, 768});
#endif
        const auto firstKey = batchItemKey(list, 0);
        const auto secondKey = batchItemKey(list, 1);
        const std::wstring originalFirstText = batchItemName(list, 0);
        const RECT listBeforeTyping = batchWindowRect(list);
        if (!firstKey || !secondKey || originalFirstText != windowText(edit))
            throw std::runtime_error("inline text does not match its native row title");
        // Editing updates the draft without moving the list. Row labels are
        // painted from the draft; LISTBOX strings are refreshed on repopulation.
        setTextThroughProductionCommand(workspace, edit, L"B");
        const RECT listAfterTyping = batchWindowRect(list);
        if (!EqualRect(&listBeforeTyping, &listAfterTyping) ||
            batchRowForKey(list, *firstKey) < 0 || windowText(edit) != L"B" || !draftCount(1))
            throw std::runtime_error("typing did not update the draft in place");
        for (HWND footer : {before, after, cancel, apply}) {
            if (!hasVisibleStyle(footer) || batchWindowRect(footer).top < listAfterTyping.bottom)
                throw std::runtime_error("batch comparison and actions must remain below the list");
        }
        const std::wstring firstText = L"First translation\r\n  preserved  ";
        setTextThroughProductionCommand(workspace, edit, firstText);
        // No message pump or WM_SIZE between the first change and these checks.
        if (windowText(edit) != firstText || !draftCount(1) || IsWindowEnabled(apply))
            throw std::runtime_error("first text draft did not immediately expose pending comparison and apply");
        (void)pumpUntil([] { return false; }, std::chrono::milliseconds(80));
        if (GetFocus() != edit || windowText(edit) != firstText)
            throw std::runtime_error("first text draft lost inline focus after refresh");

        // Collapsing the current drawer must preserve its draft when another row opens.
        RECT firstRow{};
        if (!batchItemRect(list, 0, &firstRow))
            throw std::runtime_error("first batch row missing");
        const UINT actualDpi = GetDpiForWindow(list);
        postBatchClick(list, MAKELPARAM(firstRow.right - MulDiv(16, actualDpi, 96),
                                       firstRow.top + MulDiv(12, actualDpi, 96)));
        if (hasVisibleStyle(edit) || !draftCount(1))
            throw std::runtime_error("collapsing a row lost its draft");
        clickBatchRow(list, 1);
        requireSelectedText();
        requireInlineRow(1, actualDpi);
        clickBatchRow(list, 0);
        requireSelectedText();
        requireInlineRow(0, actualDpi);
        if (windowText(edit) != firstText || !draftCount(1))
            throw std::runtime_error("adjusting another row lost the first text draft");
        batchCtrlEnter(edit);
        if (batchCaretRow(list) != 1 || GetFocus() != list)
            throw std::runtime_error("Ctrl+Enter did not advance to the next visible text row");
        SendMessageW(list, WM_KEYDOWN, VK_F2, 1);
        requireSelectedText();
        if (windowText(edit) == firstText)
            throw std::runtime_error("next row retained the previous text");
        setTextThroughProductionCommand(workspace, edit, L"Second translation");
        batchCtrlEnter(edit);
        if (GetFocus() != edit || batchCaretRow(list) != 1 ||
            windowText(edit) != L"Second translation" || !draftCount(2))
            throw std::runtime_error("Ctrl+Enter wrapped or lost a text draft at the last row");

        // Filtering to one row must prevent Ctrl+Enter from visiting a hidden row.
        SetFocus(search);
        setTextThroughProductionCommand(workspace, search, L"Second translation");
        const int filtered = batchRowForKey(list, *secondKey);
        if (batchItemCount(list) != 1 || filtered != 0 ||
            batchItemName(list, filtered) != L"Second translation")
            throw std::runtime_error("batch text search did not filter to the requested row");
        clickBatchRow(list, filtered);
        requireSelectedText();
        batchCtrlEnter(edit);
        if (GetFocus() != edit || batchItemCount(list) != 1 ||
            batchCaretRow(list) != filtered)
            throw std::runtime_error("Ctrl+Enter escaped the visible filtered text rows");
        SetFocus(search);
        setTextThroughProductionCommand(workspace, search, L"");
        sendCommand(workspace, kBatchCancelId, BN_CLICKED, cancel);
        if (qiewer::psdedit::IsDirty(workspace) || IsWindowEnabled(apply))
            throw std::runtime_error("cancelling text drafts changed the document");

        dialogs.check();
        batchStage("images");
        filter(kBatchImageId, imageFilter);
        int a = batchRowNamed(list, L"BatchImageA");
        int b = batchRowNamed(list, L"BatchImageB");
        if (a < 0 || b < 0) throw std::runtime_error("batch fixture needs two image rows");
        // Native list selection leaves A selected while the drop targets B.
        selectBatchTestRow(list, a);
        if (batchSelectedRow(list) != a)
            throw std::runtime_error("image A was not selected");
        const std::wstring imagePath = std::filesystem::absolute(replacement).wstring();
        const std::wstring otherPath = std::filesystem::absolute(other).wstring();
        batchDrop(workspace, list, batchRowPoint(list, b), {imagePath});
        if (!draftCount(1) || IsWindowEnabled(apply) || batchSelectedRow(list) != a)
            throw std::runtime_error("first image drop did not stage on the hit row while keeping A selected");

        // Multiple files and blank-space drops must leave the one B draft alone.
        batchDrop(workspace, list, batchRowPoint(list, a), {imagePath, otherPath});
        RECT client{}, lastRect{};
        GetClientRect(list, &client);
        const int last = batchItemCount(list) - 1;
        if (!batchItemRect(list, last, &lastRect) || lastRect.bottom >= client.bottom - 2)
            throw std::runtime_error("batch list has no blank drop area");
        batchDrop(workspace, list, POINT{client.left + 10, client.bottom - 1}, {imagePath});
        const int blankSelection = batchSelectedRow(list);
        if (!draftCount(1) || blankSelection != a)
            throw std::runtime_error("invalid image drop changed draft count or selection");

        if (batchRowNamed(list, L"BatchLocked") >= 0 || batchRowForKey(list, *helloKey) >= 0)
            throw std::runtime_error("image filter exposed a locked or text row");
        filter(kBatchTextId, textFilter);
        const int text = batchRowForKey(list, *helloKey);
        if (text < 0 || batchRowNamed(list, L"BatchImageA") >= 0)
            throw std::runtime_error("text filter did not isolate the text rows");
        const int textSelection = batchSelectedRow(list);
        batchDrop(workspace, list, batchRowPoint(list, text), {imagePath});
        if (!draftCount(1) || batchSelectedRow(list) != textSelection)
            throw std::runtime_error("image drop on text changed the draft or selection");
        filter(kBatchImageId, imageFilter);
        a = batchRowNamed(list, L"BatchImageA");
        if (a < 0 || batchRowNamed(list, L"BatchLocked") >= 0)
            throw std::runtime_error("locked image became a batch drop target");
        selectBatchTestRow(list, a);
        batchDrop(workspace, list, batchRowPoint(list, a),
            {std::filesystem::absolute(unsupported).wstring()});
        if (!draftCount(1) || batchSelectedRow(list) != a)
            throw std::runtime_error("unsupported drop changed the draft or selection");

        batchDrop(workspace, list, batchRowPoint(list, a), {otherPath});
        if (!draftCount(2) || batchSelectedRow(list) != a)
            throw std::runtime_error("second image drop did not accumulate while A stayed selected");
        collapseBatchTestRow(list, a);
        SetFocus(search);
        setTextThroughProductionCommand(workspace, search, replacement.filename().wstring());
        if (batchItemCount(list) != 1 || batchRowNamed(list, L"BatchImageB") != 0)
            throw std::runtime_error("first drop changed a selected image instead of B");
        setTextThroughProductionCommand(workspace, search, other.filename().wstring());
        if (batchItemCount(list) != 1 || batchRowNamed(list, L"BatchImageA") != 0)
            throw std::runtime_error("second drop did not target A");
        setTextThroughProductionCommand(workspace, search, L"");

        // Mix one text draft with the B image draft and commit one history entry.
        filter(kBatchTextId, textFilter);
        const int textRow = batchRowForKey(list, *helloKey);
        if (textRow < 0) throw std::runtime_error("mixed batch text row missing");
        clickBatchRow(list, textRow);
        requireSelectedText();
        setTextThroughProductionCommand(workspace, edit, L"Mixed batch translation");
        if (!draftCount(3)) throw std::runtime_error("mixed batch did not retain all three drafts");
        SetFocus(list);
        if (!pumpUntil([&] { return IsWindowEnabled(apply) != FALSE; }, std::chrono::seconds(15)))
            throw std::runtime_error("mixed batch exact preview did not enable apply");
        dialogs.check();
        batchStage("apply");
        sendCommand(workspace, kBatchApplyId, BN_CLICKED, apply);
        dialogs.check();
        if (!qiewer::psdedit::IsDirty(workspace)) throw std::runtime_error("mixed batch was not committed");
        const int committedRow = batchRowForKey(list, *helloKey);
        if (committedRow < 0 || batchItemName(list, committedRow) != L"Mixed batch translation")
            throw std::runtime_error("committed text is missing from the native batch row");
        // Inspect the committed document through the regular layer controls.
        sendCommand(workspace, kToolSelectMoveControlId, BN_CLICKED,
                    GetDlgItem(workspace, kToolSelectMoveControlId));
        const HWND layers = GetDlgItem(workspace, kLayerListControlId);
        int layerRow = -1;
        for (int row = 0; row < static_cast<int>(SendMessageW(layers, LB_GETCOUNT, 0, 0)); ++row) {
            if (listBoxText(layers, row).find(L"RasterText") != std::wstring::npos) {
                layerRow = row;
                break;
            }
        }
        if (layerRow < 0) throw std::runtime_error("committed text layer name changed");
        SendMessageW(layers, LB_SETCURSEL, static_cast<WPARAM>(layerRow), 0);
        sendCommand(workspace, kLayerListControlId, LBN_SELCHANGE, layers);
        if (windowText(GetDlgItem(workspace, kTextEditControlId)) != L"Mixed batch translation" ||
            windowText(GetDlgItem(workspace, kLayerNameControlId)) != L"RasterText")
            throw std::runtime_error("batch edit changed the layer name or failed to commit text");
        sendCommand(workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(workspace))
            throw std::runtime_error("one Undo did not restore the mixed batch");
        sendCommand(workspace, kToolBatchControlId, BN_CLICKED, tool);

#if defined(QIEWER_ENABLE_TEST_HOOKS)
        {
        // Exercise the registered OLE target itself, including a release point
        // different from the last hover point. A remains selected throughout.
        batchStage("ole");
        sendCommand(workspace, kToolBatchControlId, BN_CLICKED, GetDlgItem(workspace, kToolBatchControlId));
        filter(kBatchImageId, imageFilter);
        const int imageA = batchRowNamed(list, L"BatchImageA");
        const int imageB = batchRowNamed(list, L"BatchImageB");
        const int imageC = batchRowNamed(list, L"BatchImageC");
        const int oleLocked = batchRowNamed(list, L"BatchLocked");
        if (imageA < 0 || imageB < 0 || imageC < 0 || oleLocked >= 0)
            throw std::runtime_error("OLE batch image rows or locked-row filtering incorrect");
        selectBatchTestRow(list, imageA);
        if (batchSelectedRow(list) != imageA)
            throw std::runtime_error("OLE batch could not select A");

        Microsoft::WRL::ComPtr<IDropTarget> target;
        target.Attach(qiewer::psdedit::AcquireControlledBatchDropTarget(workspace));
        if (!target) throw std::runtime_error("registered batch OLE target unavailable");
        struct LeaveOnFailure {
            IDropTarget* target;
            bool active = false;
            ~LeaveOnFailure() { if (active) target->DragLeave(); }
        } drag{target.Get()};
        const auto screenAt = [&](int row) {
            POINT point = batchRowPoint(list, row);
            if (!ClientToScreen(list, &point)) throw std::runtime_error("cannot map OLE row");
            return POINTL{point.x, point.y};
        };
        const auto hover = [&]() -> std::optional<size_t> {
            size_t key = 0;
            if (!qiewer::psdedit::ReadControlledBatchDropHover(workspace, key)) return std::nullopt;
            return key;
        };
        const auto enter = [&](IDataObject* data, int row, DWORD expected) {
            DWORD effect = DROPEFFECT_COPY;
            const HRESULT hr = target->DragEnter(data, 0, screenAt(row), &effect);
            drag.active = SUCCEEDED(hr);
            if (hr != S_OK || effect != expected) throw std::runtime_error("OLE DragEnter effect mismatch");
        };
        const auto over = [&](int row, DWORD expected) {
            DWORD effect = DROPEFFECT_COPY;
            if (target->DragOver(0, screenAt(row), &effect) != S_OK || effect != expected)
                throw std::runtime_error("OLE DragOver effect mismatch");
        };
        const auto drop = [&](IDataObject* data, int row, DWORD expected) {
            DWORD effect = DROPEFFECT_COPY;
            const HRESULT hr = target->Drop(data, 0, screenAt(row), &effect);
            drag.active = false;
            if (hr != S_OK || effect != expected || hover())
                throw std::runtime_error("OLE Drop effect or hover cleanup mismatch");
        };
        Microsoft::WRL::ComPtr<IDataObject> firstData, secondData, multiData;
        firstData.Attach(new BatchTestDataObject({imagePath}));
        secondData.Attach(new BatchTestDataObject({otherPath}));
        multiData.Attach(new BatchTestDataObject({imagePath, otherPath}));

        enter(firstData.Get(), imageA, DROPEFFECT_COPY);
        const auto hoverA = hover();
        over(imageB, DROPEFFECT_COPY);
        const auto hoverB = hover();
        if (!hoverA || !hoverB || hoverA == hoverB)
            throw std::runtime_error("OLE hover did not follow the target row");
        RECT listClient{}, lastRow{};
        GetClientRect(list, &listClient);
        if (!batchItemRect(list, batchItemCount(list) - 1, &lastRow) || lastRow.bottom >= listClient.bottom - 2)
            throw std::runtime_error("OLE batch list has no blank drop area");
        POINT blank{listClient.left + 10, listClient.bottom - 1};
        if (!ClientToScreen(list, &blank)) throw std::runtime_error("cannot map blank OLE target");
        DWORD blankEffect = DROPEFFECT_COPY;
        if (target->DragOver(0, POINTL{blank.x, blank.y}, &blankEffect) != S_OK ||
            blankEffect != DROPEFFECT_NONE || hover())
            throw std::runtime_error("OLE hover accepted a blank or locked target");
        over(imageB, DROPEFFECT_COPY);
        if (hover() != hoverB) throw std::runtime_error("OLE hover did not return to B");
        drop(firstData.Get(), imageC, DROPEFFECT_COPY);
        if (!draftCount(1) || batchSelectedRow(list) != imageA)
            throw std::runtime_error("OLE release did not stage C while A stayed selected");

        enter(firstData.Get(), imageB, DROPEFFECT_COPY);
        if (!hover()) throw std::runtime_error("OLE enter did not set hover");
        if (target->DragLeave() != S_OK) throw std::runtime_error("OLE DragLeave failed");
        drag.active = false;
        if (hover() || !draftCount(1)) throw std::runtime_error("OLE leave changed the draft or hover");

        enter(secondData.Get(), imageC, DROPEFFECT_COPY);
        over(imageB, DROPEFFECT_COPY);
        drop(secondData.Get(), imageB, DROPEFFECT_COPY);
        if (!draftCount(2) || batchSelectedRow(list) != imageA)
            throw std::runtime_error("OLE second drop did not accumulate on B");

        enter(multiData.Get(), imageB, DROPEFFECT_NONE);
        if (hover()) throw std::runtime_error("multiple OLE files showed a valid hover");
        over(imageC, DROPEFFECT_NONE);
        drop(multiData.Get(), imageC, DROPEFFECT_NONE);
        if (!draftCount(2) || batchSelectedRow(list) != imageA)
            throw std::runtime_error("multiple OLE files changed the drafts or selection");

        collapseBatchTestRow(list, imageA);
        SetFocus(search);
        setTextThroughProductionCommand(workspace, search, replacement.filename().wstring());
        if (batchItemCount(list) != 1 || batchRowNamed(list, L"BatchImageC") != 0)
            throw std::runtime_error("OLE drop used the hover row instead of the release row");
        setTextThroughProductionCommand(workspace, search, other.filename().wstring());
        if (batchItemCount(list) != 1 || batchRowNamed(list, L"BatchImageB") != 0)
            throw std::runtime_error("OLE second drop targeted the wrong image");
        setTextThroughProductionCommand(workspace, search, L"");
        sendCommand(workspace, kBatchCancelId, BN_CLICKED, cancel);
        dialogs.check();
        } // Release the OLE target before closing its workspace.
#endif
        qiewer::psdedit::ForceClose(workspace);
        session.workspace = nullptr;
        dialogs.check();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        // The separate fixture has a known opaque glyph at document
        // (21.5, 11.5). Hide its text row with both the type and search filters.
        write(canvasFixture, makeTextTranslationPsd());
        options.path = std::filesystem::absolute(canvasFixture).wstring();
        options.generation = 2;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("batch canvas workspace Open failed");
        const HWND canvasWorkspace = session.workspace;
        HWND canvasTool = nullptr;
        if (!pumpUntil([&] {
                canvasTool = GetDlgItem(canvasWorkspace, kToolBatchControlId);
                const HWND more = GetDlgItem(canvasWorkspace, 1491);
                const HWND layers = GetDlgItem(canvasWorkspace, kLayerListControlId);
                return canvasTool && more && layers && IsWindowEnabled(canvasTool) &&
                    IsWindowEnabled(more) && SendMessageW(layers, LB_GETCOUNT, 0, 0) >= 2;
            }, std::chrono::seconds(15)))
            throw std::runtime_error("batch canvas fixture did not become ready");
        const HWND overviewLayers = GetDlgItem(canvasWorkspace, kLayerListControlId);
        const HWND overviewScroll = GetDlgItem(canvasWorkspace, kPropertyScrollControlId);
        if (!overviewLayers || !overviewScroll ||
            SendMessageW(overviewLayers, LB_GETCURSEL, 0, 0) != LB_ERR ||
            hasVisibleStyle(overviewScroll))
            throw std::runtime_error("unselected document overview should not show a scrollbar");
        sendCommand(canvasWorkspace, kToolBatchControlId, BN_CLICKED, canvasTool);
        const HWND canvasList = GetDlgItem(canvasWorkspace, kBatchListId);
        const HWND canvasSearch = GetDlgItem(canvasWorkspace, kBatchSearchId);
        const HWND canvasEdit = GetDlgItem(canvasWorkspace, kBatchEditId);
        const HWND canvasPreview = GetDlgItem(canvasWorkspace, kImagePreviewControlId);
        const HWND canvasImageFilter = GetDlgItem(canvasWorkspace, kBatchImageId);
        const HWND canvasCancel = GetDlgItem(canvasWorkspace, kBatchCancelId);
        if (!canvasList || !canvasSearch || !canvasEdit || !canvasPreview ||
            !canvasImageFilter || !canvasCancel)
            throw std::runtime_error("batch canvas controls were not created");
        sendCommand(canvasWorkspace, kBatchImageId, BN_CLICKED, canvasImageFilter);
        SetFocus(canvasSearch);
        setTextThroughProductionCommand(canvasWorkspace, canvasSearch, L"No matching layer");
        if (batchItemCount(canvasList) != 0)
            throw std::runtime_error("batch canvas fixture was not hidden by filters");
        (void)pumpUntil([] { return false; }, std::chrono::milliseconds(150));
        qiewer::psdedit::ControlledCanvasMeasurement viewport{};
        if (!qiewer::psdedit::ReadControlledCanvasMeasurement(canvasWorkspace, viewport) ||
            viewport.image.right <= viewport.image.left || viewport.image.bottom <= viewport.image.top)
            throw std::runtime_error("batch canvas measurement unavailable");
        const int imageWidth = viewport.image.right - viewport.image.left;
        const int imageHeight = viewport.image.bottom - viewport.image.top;
        const int x = viewport.image.left + static_cast<int>(std::lround(21.5 * imageWidth / 32.0));
        const int y = viewport.image.top + static_cast<int>(std::lround(11.5 * imageHeight / 24.0));
        const LPARAM point = MAKELPARAM(x, y);
        SendMessageW(canvasPreview, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(canvasPreview, WM_LBUTTONUP, 0, point);
        if (GetFocus() != canvasList || !hasVisibleStyle(canvasEdit) || windowText(canvasEdit) != L"Move" ||
            !windowText(canvasSearch).empty() || batchItemCount(canvasList) != 1 ||
            batchItemName(canvasList, 0) != L"Move" || batchSelectedRow(canvasList) != 0)
            throw std::runtime_error("canvas text click did not reveal and select its inline row");
        // Canvas selection leaves the caret on the list until the editor is clicked.
        RECT canvasEditClient{};
        if (!GetClientRect(canvasEdit, &canvasEditClient) || canvasEditClient.right < 12 || canvasEditClient.bottom < 12)
            throw std::runtime_error("canvas-selected text editor has no usable area");
        postBatchClick(canvasEdit, MAKELPARAM(8, 8));
        if (GetFocus() != canvasEdit || windowText(canvasEdit) != L"Move")
            throw std::runtime_error("canvas-selected text editor did not accept focus");
        setTextThroughProductionCommand(canvasWorkspace, canvasEdit, L"Canvas replacement");
        if (windowText(canvasEdit) != L"Canvas replacement")
            throw std::runtime_error("canvas-selected text draft did not update its editor");
        SetFocus(canvasSearch);
        setTextThroughProductionCommand(canvasWorkspace, canvasSearch, L"Canvas replacement");
        if (batchItemCount(canvasList) != 1 || batchItemName(canvasList, 0) != L"Canvas replacement")
            throw std::runtime_error("canvas-selected text draft did not appear in the filtered row");
        sendCommand(canvasWorkspace, kBatchCancelId, BN_CLICKED, canvasCancel);
        if (qiewer::psdedit::IsDirty(canvasWorkspace))
            throw std::runtime_error("cancelling the canvas text draft changed the document");
        qiewer::psdedit::ForceClose(canvasWorkspace);
        session.workspace = nullptr;
        dialogs.check();
#endif
        batchStage("done");
        std::cout << "PSD batch inline/drop/undo GUI regression OK\n";
        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD batch inline/drop/undo GUI regression failed: " << error.what() << '\n';
        return false;
    }
}

bool runPsdQuickEditInitialPreviewPendingRegression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" /
        "psd_quick_edit_initial_preview_pending_regression.psd";
    TestFixtureCleanup fixtureCleanup{fixture};

    std::mutex previewMutex;
    std::condition_variable previewCv;
    bool allowPreview = false;
    std::atomic<int> decoderCalls{0};
    std::atomic<bool> decoderCancelled{false};
    struct PreviewGateRelease {
        bool& allow;
        std::mutex& mutex;
        std::condition_variable& cv;
        void release() {
            {
                std::lock_guard lock(mutex);
                allow = true;
            }
            cv.notify_all();
        }
        ~PreviewGateRelease() { release(); }
    };
    PsdQuickEditUiSession session;
    PendingPreviewParentState parentState;
    struct ParentSubclassGuard {
        HWND parent = nullptr;
        PendingPreviewParentState* state = nullptr;
        ~ParentSubclassGuard() {
            if (parent && IsWindow(parent) && state && state->oldProc) {
                SetWindowLongPtrW(parent, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(state->oldProc));
                SetWindowLongPtrW(parent, GWLP_USERDATA, 0);
            }
        }
    } subclassGuard;
    // On failure, wake the decoder before the session joins the open worker.
    PreviewGateRelease gateRelease{allowPreview, previewMutex, previewCv};

    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        if (ec) throw std::runtime_error("cannot create test_artifacts directory");
        // makePsd() omits merged composite pixels so the initial-preview worker
        // always invokes compositePreviewDecoder under our synchronization gate.
        write(fixture, makePsd());
        if (!std::filesystem::exists(fixture))
            throw std::runtime_error("PSD initial-preview fixture was not written");

        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(
            0, L"STATIC", L"Qiewer PSD pending UI parent",
            WS_POPUP, 0, 0, 1024, 768, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("pending parent creation failed");
        parentState.workspace = &session.workspace;
        SetWindowLongPtrW(session.parent, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&parentState));
        parentState.oldProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrW(session.parent, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PendingPreviewParentProc)));
        subclassGuard.parent = session.parent;
        subclassGuard.state = &parentState;
        ShowWindow(session.parent, SW_SHOW);

        const std::vector<std::uint8_t> transparentHostPreview(20u * 20u * 4u, 0u);
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        options.animateEntry = false;
        options.hostPreviewBgra = transparentHostPreview.data();
        options.hostPreviewBytes = transparentHostPreview.size();
        options.hostPreviewWidth = 20;
        options.hostPreviewHeight = 20;
        options.compositePreviewDecoder =
            [&](const std::wstring&, std::uint32_t, psdtext::RgbRaster& decoded,
                std::string&, const std::function<bool()>& stale) -> bool {
                decoderCalls.fetch_add(1);
                std::unique_lock<std::mutex> lock(previewMutex);
                previewCv.wait_for(lock, std::chrono::seconds(10), [&]() { return allowPreview; });
                if (stale && stale()) {
                    decoderCancelled.store(true);
                    return false;
                }
                if (!allowPreview) return false;
                decoded.width = 20;
                decoded.height = 20;
                decoded.rgb.assign(20u * 20u * 3u, 180u);
                return true;
            };

        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("PSD workspace Open failed");
        if (hasVisibleStyle(session.workspace))
            throw std::runtime_error("PSD workspace was revealed before early OPEN_READY");

        constexpr int kInfoLabelId = 1007;
        constexpr int kLayerSearchEditId = 1201;
        constexpr int kCloseButtonId = 1207;
        constexpr int kToolSelectMoveId = 1301;
        constexpr int kToolBatchId = 1305;
        constexpr int kMoreCommandsId = 1491;

        HWND layerList = nullptr;
        HWND infoLabel = nullptr;
        HWND searchEdit = nullptr;
        HWND closeButton = nullptr;
        HWND moreCommands = nullptr;
        HWND toolSelectMove = nullptr;
        HWND toolBatch = nullptr;
        HWND textEdit = nullptr;

        const bool openReady = pumpUntil([&]() {
            layerList = GetDlgItem(session.workspace, kLayerListControlId);
            infoLabel = GetDlgItem(session.workspace, kInfoLabelId);
            searchEdit = GetDlgItem(session.workspace, kLayerSearchEditId);
            closeButton = GetDlgItem(session.workspace, kCloseButtonId);
            moreCommands = GetDlgItem(session.workspace, kMoreCommandsId);
            toolSelectMove = GetDlgItem(session.workspace, kToolSelectMoveId);
            toolBatch = GetDlgItem(session.workspace, kToolBatchId);
            textEdit = GetDlgItem(session.workspace, kTextEditControlId);
            return parentState.readyCount.load() >= 1 &&
                   layerList && infoLabel && searchEdit && closeButton &&
                   moreCommands && toolSelectMove && toolBatch && textEdit &&
                   IsWindowEnabled(layerList) != FALSE;
        }, std::chrono::seconds(5));
        if (!openReady || !parentState.readyOk.load())
            throw std::runtime_error("PSD workspace did not reach early OPEN_READY reveal state");
        if (GetDlgItem(session.workspace, 1302) || GetDlgItem(session.workspace, 1303) ||
            GetDlgItem(session.workspace, 1304))
            throw std::runtime_error("Pending PSD workspace created removed legacy tool buttons");

        if (!hasVisibleStyle(session.workspace) ||
            (IsWindowVisible(session.parent) && !IsWindowVisible(session.workspace)))
            throw std::runtime_error("PSD workspace was not revealed on early OPEN_READY");
        if (!IsWindowEnabled(layerList) || !IsWindowEnabled(searchEdit) || IsWindowEnabled(moreCommands) ||
            !IsWindowEnabled(toolSelectMove) || !IsWindowEnabled(toolBatch) ||
            IsWindowEnabled(textEdit)) {
            throw std::runtime_error("Pending PSD workspace did not separate browse controls from edit controls");
        }
        selectCompleteLayerView(session.workspace);
        if (!IsWindowEnabled(closeButton))
            throw std::runtime_error("Pending PSD workspace disabled Exit button");
        if (windowText(infoLabel).find(L"\u6b63\u5728\u751f\u6210\u7f16\u8f91\u9884\u89c8") == std::wstring::npos)
            throw std::runtime_error("Pending PSD workspace info label did not show pending preview status");

        setTextThroughProductionCommand(session.workspace, searchEdit, L"TextA");
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) != 1 || IsWindowEnabled(textEdit))
            throw std::runtime_error("Search filter while preview pending failed or enabled text edit prematurely");
        setTextThroughProductionCommand(session.workspace, searchEdit, L"");
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) < 2 || IsWindowEnabled(textEdit))
            throw std::runtime_error("Clearing search filter while preview pending broke layer count or enabled text edit");

        SendMessageW(layerList, LB_SETCURSEL, 0, 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        if (IsWindowEnabled(textEdit) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("Text selection during pending preview permitted mutation");

        gateRelease.release();
        const bool previewReady = pumpUntil([&]() {
            return IsWindowEnabled(layerList) != FALSE &&
                   windowText(infoLabel).find(L"\u6b63\u5728\u751f\u6210\u7f16\u8f91\u9884\u89c8") == std::wstring::npos;
        }, std::chrono::seconds(5));
        if (!previewReady)
            throw std::runtime_error("PSD workspace did not clear initial-preview pending state after preview finished");
        if (decoderCalls.load() != 1)
            throw std::runtime_error("compositePreviewDecoder was not called once");
        if (!IsWindowEnabled(moreCommands) || !IsWindowEnabled(toolSelectMove) ||
            !IsWindowEnabled(toolBatch) || !IsWindowEnabled(closeButton)) {
            throw std::runtime_error("PSD workspace controls did not re-enable after initial preview completed");
        }

        SendMessageW(layerList, LB_SETCURSEL, 0, 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        if (windowText(textEdit).empty())
            throw std::runtime_error("Selecting a text layer after preview ready did not load text");

        if (!qiewer::psdedit::RequestClose(session.workspace, false) || IsWindow(session.workspace))
            throw std::runtime_error("Pending-preview regression workspace did not close cleanly");
        session.workspace = nullptr;

        {
            std::lock_guard lock(previewMutex);
            allowPreview = false;
        }
        options.generation++;
        options.animateEntry = true;
        options.hostImageRectValid = true;
        options.hostImageRect = RECT{230, 100, 650, 520};
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace || !pumpUntil([&]() {
                return parentState.readyCount.load() == 2 && decoderCalls.load() == 2;
            }, std::chrono::seconds(5))) {
            throw std::runtime_error("PSD workspace did not reopen with its preview pending");
        }
        qiewer::psdedit::RequestClose(session.workspace, true);
        if (!IsWindow(session.workspace) || !qiewer::psdedit::IsClosing(session.workspace))
            throw std::runtime_error("Pending PSD workspace failed to enter animated close");
        gateRelease.release();
        if (!pumpUntil([&]() { return decoderCancelled.load() && !IsWindow(session.workspace); },
                std::chrono::seconds(5)) || parentState.readyCount.load() != 2) {
            throw std::runtime_error("Closing PSD workspace did not retire its pending preview");
        }
        session.workspace = nullptr;
        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD quick-edit initial-preview pending regression failed: " << error.what() << '\n';
        return false;
    }
}

int InspectRealPsd(const std::filesystem::path& path) {
    if (path.empty()) return 2;
    const auto document = psdtext::Document::load(path);
    const auto flag = [](bool value) { return value ? 1 : 0; };
    std::wcout << L"PSD_INSPECT status=ok"
               << L" dimensions=" << document.width() << L"x" << document.height()
               << L" version=" << document.version()
               << L" depth=" << document.depth()
               << L" color_mode=" << document.colorMode()
               << L" layer_records=" << document.layerRecordCount()
               << L" text_layers=" << document.textLayerCount()
               << L" image_layers=" << document.imageLayerCount() << L"\n";
    for (std::size_t index = 0; index < document.textLayerCount(); ++index) {
        const auto& layer = document.textLayer(index);
        std::wcout << L"PSD_TEXT index=" << index
                   << L" utf8_bytes=" << layer.text_utf8.size()
                   << L" font_count=" << layer.font_postscript_names.size()
                   << L" multiple_fonts=" << flag(layer.multiple_fonts)
                   << L" paragraph=" << flag(layer.paragraph_text)
                   << L" path=" << flag(layer.path_text)
                   << L" vertical=" << flag(layer.vertical_text)
                   << L" warped=" << flag(layer.warped_text)
                   << L" nontrivial_transform=" << flag(layer.nontrivial_transform)
                   << L" rotated_or_skewed=" << flag(layer.rotated_or_skewed)
                   << L" multiple_style_runs=" << flag(layer.multiple_style_runs)
                   << L" multiple_paragraph_runs=" << flag(layer.multiple_paragraph_runs)
                   << L" advanced_text_style=" << flag(layer.advanced_text_style)
                   << L" layer_effects=" << flag(layer.has_layer_effects) << L"\n";
    }
    return 0;
}
}

int RunPsdGuiSelfTest();

namespace {
using Microsoft::WRL::ComPtr;
using namespace qiewer::psdedit;

void RequireViewportHr(HRESULT hr, const char* operation) {
    if (SUCCEEDED(hr)) return;
    std::cerr << operation << " HRESULT=0x" << std::hex << static_cast<uint32_t>(hr) << std::dec << '\n';
    throw std::runtime_error(operation);
}

struct ViewportTestDevice {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<ID2D1Bitmap1> target;
    ViewportCompositor compositor;
    D2D1_SIZE_U size;

    ViewportTestDevice(D3D_DRIVER_TYPE driver, D2D1_SIZE_U dimensions,
        DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM) : size(dimensions) {
        RequireViewportHr(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, d3d.GetAddressOf(), nullptr, immediate.GetAddressOf()),
            "create D3D11 device");
        ComPtr<IDXGIDevice> dxgi;
        RequireViewportHr(d3d.As(&dxgi), "get DXGI device");
        ComPtr<IDXGIAdapter> baseAdapter;
        if (SUCCEEDED(dxgi->GetAdapter(baseAdapter.GetAddressOf()))) baseAdapter.As(&adapter);
        ComPtr<ID2D1Factory1> factory;
        RequireViewportHr(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()),
            "create D2D factory");
        ComPtr<ID2D1Device> device;
        RequireViewportHr(factory->CreateDevice(dxgi.Get(), device.GetAddressOf()), "create D2D device");
        RequireViewportHr(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.GetAddressOf()),
            "create D2D context");
        context->SetDpi(96, 96);
        const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(format, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        RequireViewportHr(context->CreateBitmap(size, nullptr, 0, &properties, target.GetAddressOf()),
            "create viewport target");
        context->SetTarget(target.Get());
    }

    void Draw(const std::shared_ptr<const ViewportScene>& scene, D2D1_RECT_F document, bool interactive) {
        context->BeginDraw();
        context->Clear(D2D1::ColorF(0, 0, 0, 0));
        const HRESULT draw = compositor.Draw(context.Get(), scene, document,
            D2D1::RectF(0, 0, static_cast<float>(size.width), static_cast<float>(size.height)), interactive);
        const HRESULT endDraw = context->EndDraw();
        if (draw == S_FALSE) throw std::runtime_error("PSD viewport source does not cover the requested output");
        RequireViewportHr(draw, "build PSD viewport graph");
        RequireViewportHr(endDraw, "finish PSD viewport render");
    }

    std::vector<uint8_t> Read() {
        ComPtr<ID2D1Bitmap1> readable;
        const auto properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            target->GetPixelFormat(), 96, 96);
        RequireViewportHr(context->CreateBitmap(size, nullptr, 0, &properties, readable.GetAddressOf()),
            "create readback bitmap");
        context->SetTarget(nullptr);
        RequireViewportHr(readable->CopyFromBitmap(nullptr, target.Get(), nullptr), "copy PSD viewport");
        D2D1_MAPPED_RECT mapped{};
        RequireViewportHr(readable->Map(D2D1_MAP_OPTIONS_READ, &mapped), "map PSD viewport");
        const size_t rowBytes = static_cast<size_t>(size.width) *
            (target->GetPixelFormat().format == DXGI_FORMAT_R32G32B32A32_FLOAT ? 16u : 4u);
        std::vector<uint8_t> result(rowBytes * size.height);
        for (size_t y = 0; y < size.height; ++y)
            std::copy_n(mapped.bits + y * mapped.pitch, rowBytes, result.data() + y * rowBytes);
        RequireViewportHr(readable->Unmap(), "unmap PSD viewport");
        context->SetTarget(target.Get());
        return result;
    }
};

void RunViewportRgb16Parity() {
    constexpr std::array<std::array<uint16_t, 2>, 4> samples{{
        {{32769, 65535}}, {{46321, 46322}}, {{12901, 21700}}, {{6337, 21701}}}};
    auto record = makePlainRasterLayerRecord("Native 16", 2, 1);
    std::fill_n(record.begin(), 16, uint8_t{0});
    record[11] = 1;
    record[15] = 2;
    std::vector<uint8_t> channels;
    for (size_t channel = 0; channel < samples.size(); ++channel) {
        const bool packBits = (channel % 2) != 0;
        record[23 + channel * 6] = packBits ? 9 : 6;
        a16(channels, packBits ? 1 : 0);
        if (packBits) {
            a16(channels, 5);
            channels.push_back(3); // One literal run with four sample bytes.
        }
        for (const auto sample : samples[channel]) a16(channels, sample);
    }
    std::vector<uint8_t> layerInfo;
    a16(layerInfo, 1);
    layerInfo.insert(layerInfo.end(), record.begin(), record.end());
    layerInfo.insert(layerInfo.end(), channels.begin(), channels.end());
    std::vector<uint8_t> section(8, 0); // Empty primary layer info and global mask.
    block(section, "Lr16", layerInfo, 4);
    std::vector<uint8_t> psd;
    str(psd, "8BPS"); a16(psd, 1); psd.resize(12, 0);
    a16(psd, 3); a32(psd, 1); a32(psd, 2); a16(psd, 16); a16(psd, 3);
    a32(psd, 0); a32(psd, 0);
    a32(psd, static_cast<uint32_t>(section.size()));
    psd.insert(psd.end(), section.begin(), section.end());
    a16(psd, 0); // Raw merged RGB16 pixels.
    for (size_t c = 1; c < samples.size(); ++c)
        for (const auto sample : samples[c]) a16(psd, sample);
    const auto path = std::filesystem::temp_directory_path() / "psd_viewport_rgb16.psd";
    const auto saved = std::filesystem::temp_directory_path() / "psd_viewport_rgb16_named.psd";
    write(path, psd);
    auto doc = psdtext::Document::load(path);
    assert(doc.depth() == 16 && doc.layerRecordCount() == 1);
    const psdtext::LayerRasterRequest sampled{{0, 0, 1, 2}, 2};
    const auto crop = doc.previewLayerRaster16(0, &sampled, 1);
    assert(crop && crop->width == 1 && crop->height == 1);
    assert(std::abs(crop->rgba[0] - samples[1][1] / 65535.0f) < 1e-7f);
    doc.setImageLayerName(0, "Native renamed");
    doc.saveAs(saved);
    auto reopened = std::make_shared<const psdtext::Document>(psdtext::Document::load(saved));
    assert(reopened->imageLayer(0).name_utf8 == "Native renamed");

    ViewportResources resources;
    std::string reason;
    const auto scene = resources.Prepare(reopened, {}, {}, {}, {}, reason);
    assert(scene && scene->sourceDepth == 16);
    ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {2, 1}, DXGI_FORMAT_R32G32B32A32_FLOAT);
    device.Draw(scene, D2D1::RectF(0, 0, 2, 1), false);
    const auto result = device.Read();
    for (size_t pixel = 0; pixel < 2; ++pixel) {
        const float alpha = samples[0][pixel] / 65535.0f;
        for (size_t component = 0; component < 4; ++component) {
            std::array<uint8_t, 4> bytes{};
            std::copy_n(result.data() + pixel * 16 + component * 4, bytes.size(), bytes.data());
            const auto actual = std::bit_cast<float>(bytes);
            const auto expected = component == 3 ? alpha : (samples[component + 1][pixel] / 65535.0f) * alpha;
            assert(std::abs(actual - expected) < 2e-6f);
        }
    }
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(saved, ignored);
}

ViewportLayer ViewportSolid(std::array<uint8_t, 4> rgba, int32_t x = 0) {
    ViewportLayer layer;
    layer.bounds = {0, x, 1, x + 1};
    layer.pixels = std::make_shared<ViewportPixels>(
        PremultiplyViewportPixels({1, 1, {rgba.begin(), rgba.end()}}));
    return layer;
}

double ReferenceBlend(ViewportBlend mode, double backdrop, double source) {
    switch (mode) {
    case ViewportBlend::Normal: return source;
    case ViewportBlend::Multiply: return backdrop * source;
    case ViewportBlend::Screen: return 1 - (1 - backdrop) * (1 - source);
    case ViewportBlend::Overlay:
        return backdrop < 0.5 ? 2 * backdrop * source : 1 - 2 * (1 - backdrop) * (1 - source);
    }
    std::abort();
}

void CheckViewportPixel(const std::vector<uint8_t>& result, size_t offset,
    std::array<double, 4> expected) {
    for (size_t channel = 0; channel < expected.size(); ++channel) {
        const auto actual = result.at(offset + channel);
        const auto reference = std::lround(expected[channel] * 255);
        if (std::abs(actual - reference) > 2) {
            std::cerr << "PSD viewport mismatch at " << offset << '+' << channel
                      << ": expected " << reference << ", got " << unsigned(actual) << '\n';
            throw std::runtime_error("PSD CPU/GPU pixel mismatch");
        }
    }
}

void RunViewportParity() {
    ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {2, 1});
    constexpr double base = 102.0 / 255, source = 204.0 / 255;
    constexpr double alpha = 128.0 / 255, mask = 192.0 / 255;
    for (const auto blend : {ViewportBlend::Normal, ViewportBlend::Multiply,
                            ViewportBlend::Screen, ViewportBlend::Overlay}) {
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 2;
        scene->height = 1;
        scene->layers = {ViewportSolid({102, 102, 102, 128}), ViewportSolid({204, 204, 204, 128})};
        auto& top = scene->layers.back();
        top.blend = blend;
        top.mask = std::make_shared<psdtext::AlphaMaskRaster>(psdtext::AlphaMaskRaster{0, 0, 1, 1, 255, {192}});
        device.Draw(scene, {0, 0, 2, 1}, true);
        auto pixels = device.Read();
        const double topAlpha = alpha * mask;
        const double color = base * alpha * (1 - topAlpha) + source * topAlpha * (1 - alpha)
            + ReferenceBlend(blend, base, source) * alpha * topAlpha;
        CheckViewportPixel(pixels, 0, {color, color, color, alpha + topAlpha * (1 - alpha)});
        CheckViewportPixel(pixels, 4, {0, 0, 0, 0});

        scene = std::make_shared<ViewportScene>(*scene);
        scene->layers.back().clipped = true;
        device.Draw(scene, {0, 0, 2, 1}, true);
        const double clipped = alpha * (base * (1 - topAlpha) + ReferenceBlend(blend, base, source) * topAlpha);
        CheckViewportPixel(device.Read(), 0, {clipped, clipped, clipped, alpha});
    }
    auto scene = std::make_shared<ViewportScene>();
    scene->width = 2;
    scene->height = 1;
    scene->layers = {ViewportSolid({0, 0, 0, 128})};
    ViewportLayer adjustment;
    adjustment.kind = ViewportLayer::Kind::Curves;
    auto curves = std::make_shared<psdtext::CurvesAdjustmentInfo>();
    curves->valid = true;
    curves->has_lut[0] = true;
    curves->lut[0].fill(255);
    adjustment.curves = std::move(curves);
    scene->layers.push_back(adjustment);
    device.compositor.Reset();
    device.Draw(scene, {0, 0, 2, 1}, true);
    CheckViewportPixel(device.Read(), 0, {alpha, alpha, alpha, alpha});

    scene = std::make_shared<ViewportScene>();
    scene->width = 2;
    scene->height = 1;
    scene->layers.push_back(ViewportSolid({0, 0, 0, 128}));
    scene->layers.front().overlay = psdtext::LayerColorOverlay{"norm", {1, 0, 0}, 0.5f};
    device.Draw(scene, {0, 0, 2, 1}, true);
    CheckViewportPixel(device.Read(), 0, {0, 0, alpha * 0.5, alpha});

    scene = std::make_shared<ViewportScene>();
    scene->width = 2;
    scene->height = 1;
    scene->layers = {ViewportSolid({0, 119, 184, 255}), ViewportSolid({255, 255, 255, 85})};
    scene->layers.back().textGamma = true;
    device.Draw(scene, {0, 0, 2, 1}, true);
    CheckViewportPixel(device.Read(), 0, {209.0 / 255, 172.0 / 255, 125.0 / 255, 1});

    for (const auto kind : {ViewportLayer::Kind::PassThroughGroup, ViewportLayer::Kind::IsolatedGroup}) {
        scene = std::make_shared<ViewportScene>();
        scene->width = 2;
        scene->height = 1;
        scene->layers.push_back(ViewportSolid({102, 102, 102, 255}));
        ViewportLayer group;
        group.kind = kind;
        group.children.push_back(ViewportSolid({204, 204, 204, 255}));
        group.children.front().blend = ViewportBlend::Multiply;
        scene->layers.push_back(std::move(group));
        device.Draw(scene, {0, 0, 2, 1}, true);
        const double value = kind == ViewportLayer::Kind::PassThroughGroup ? base * source : source;
        CheckViewportPixel(device.Read(), 0, {value, value, value, 1});
    }

    ViewportTestDevice tiled(D3D_DRIVER_TYPE_WARP, {1026, 1});
    scene = std::make_shared<ViewportScene>();
    scene->width = 1026;
    scene->height = 1;
    scene->layers = {ViewportSolid({255, 0, 0, 255}, 511), ViewportSolid({0, 255, 0, 255}, 1024)};
    scene->layers.back().recordIndex = 1;
    tiled.Draw(scene, {0, 0, 1026, 1}, true);
    CheckViewportPixel(tiled.Read(), 511 * 4, {0, 0, 1, 1});
    const auto moved = TranslateViewportLayer(scene, 0, 1, 0);
    assert(moved && moved->layers.front().pixels == scene->layers.front().pixels);
    tiled.Draw(moved, {0, 0, 1026, 1}, true);
    const auto tiles = tiled.Read();
    CheckViewportPixel(tiles, 511 * 4, {0, 0, 0, 0});
    CheckViewportPixel(tiles, 512 * 4, {0, 0, 1, 1});
    CheckViewportPixel(tiles, 1024 * 4, {0, 1, 0, 1});
}

#if defined(QIEWER_ENABLE_TEST_HOOKS)
void RunViewportCacheReuse() {
    ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {3, 1});
    auto scene = std::make_shared<ViewportScene>();
    scene->width = 3;
    scene->height = 1;
    auto lower = ViewportSolid({0, 255, 0, 255});
    lower.recordIndex = 1;
    ViewportLayer group;
    group.recordIndex = 2;
    group.kind = ViewportLayer::Kind::IsolatedGroup;
    group.children.push_back(ViewportSolid({0, 0, 255, 255}, 1));
    group.children.back().recordIndex = 3;
    auto upper = ViewportSolid({255, 0, 0, 255});
    upper.recordIndex = 4;
    scene->layers = {lower, group, upper};
    constexpr D2D1_RECT_F rect{0, 0, 3, 1};
    device.Draw(scene, rect, true);
    CheckViewportPixel(device.Read(), 0, {0, 0, 1, 1});
    const auto uploads = device.compositor.UploadCount();

    auto moved = TranslateViewportLayer(scene, 4, 1, 0);
    assert(moved);
    device.Draw(moved, rect, true);
    CheckViewportPixel(device.Read(), 0, {0, 1, 0, 1});
    assert(device.compositor.CacheStats().groupHits > 0);
    auto movedAgain = TranslateViewportLayer(scene, 4, 2, 0);
    assert(movedAgain);
    device.Draw(movedAgain, rect, true);
    auto pixels = device.Read();
    CheckViewportPixel(pixels, 0, {0, 1, 0, 1});
    CheckViewportPixel(pixels, 4, {1, 0, 0, 1});
    CheckViewportPixel(pixels, 8, {0, 0, 1, 1});
    assert(device.compositor.CacheStats().backdropHits > 0);
    assert(device.compositor.UploadCount() == uploads);
    const auto reused = device.compositor.CacheStats();
    std::cout << "PSD_VIEWPORT_CACHE unchanged_uploads=" << uploads
              << " texture_bytes=" << reused.uploadedBytes
              << " retained_surface_bytes=" << reused.retainedSurfaceBytes
              << " backdrop_hits=" << reused.backdropHits << " group_hits=" << reused.groupHits << '\n';

    auto edited = std::make_shared<ViewportScene>(*movedAgain);
    edited->layers.front().pixels = ViewportSolid({255, 255, 0, 255}).pixels;
    edited->layers[1].children.front().pixels = ViewportSolid({0, 255, 255, 255}).pixels;
    device.Draw(edited, rect, true);
    pixels = device.Read();
    CheckViewportPixel(pixels, 0, {0, 1, 1, 1});
    CheckViewportPixel(pixels, 4, {1, 1, 0, 1});
    CheckViewportPixel(pixels, 8, {0, 0, 1, 1});
    assert(device.compositor.CacheStats().uploadedBytes == 3 * 4u);
    device.compositor.Reset();
    assert(device.compositor.CacheStats().uploadedBytes == 0);
    assert(device.compositor.CacheStats().retainedSurfaceBytes == 0);
}
#endif

int ComparePhotoshopViewport(const std::filesystem::path& path, const std::filesystem::path& reference) {
    const auto native = std::make_shared<const psdtext::Document>(psdtext::Document::load(path));
    const auto png = LoadReplacementImageWic(reference);
    if (!png.width || png.width != native->width() || png.height != native->height())
        throw std::runtime_error("Photoshop reference PNG must use the original PSD size");
    ViewportResources resources;
    std::string reason;
    const auto scene = resources.Prepare(native, {}, {}, {}, {}, reason);
    if (!scene) throw std::runtime_error(reason);
    ViewportTestDevice device(D3D_DRIVER_TYPE_HARDWARE, {png.width, png.height});
    device.Draw(scene, {0, 0, static_cast<float>(png.width), static_cast<float>(png.height)}, true);
    const auto gpu = device.Read();
    uint64_t absoluteError = 0, close = 0, alphaMismatch = 0;
    int maximumError = 0;
    for (size_t i = 0; i < gpu.size(); i += 4) {
        if (gpu[i + 3] != png.rgba[i + 3]) ++alphaMismatch;
        for (size_t c = 0; c < 3; ++c) {
            const int expected = (png.rgba[i + c] * png.rgba[i + 3] + 127) / 255;
            const int error = std::abs(gpu[i + 2 - c] - expected);
            absoluteError += error;
            maximumError = std::max(maximumError, error);
            if (error <= 2) ++close;
        }
    }
    const double channels = 3.0 * png.width * png.height;
    std::cout << "PSD_PHOTOSHOP dimensions=" << png.width << 'x' << png.height
              << " mae_byte=" << static_cast<double>(absoluteError) / channels
              << " within_2_percent=" << 100.0 * static_cast<double>(close) / channels
              << " max_byte=" << maximumError << " alpha_mismatch_pixels=" << alphaMismatch << '\n';
    return maximumError <= 2 && alphaMismatch == 0 ? 0 : 1;
}

int MeasureRealViewport(const std::filesystem::path& path) {
    using Clock = std::chrono::steady_clock;
    const auto elapsed = [](auto start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    const auto started = Clock::now();
    const auto document = std::make_shared<const psdtext::Document>(psdtext::Document::load(path));
    const double load = elapsed(started);
    std::cout << "PSD_VIEWPORT document=" << document->width() << 'x' << document->height()
              << " load_ms=" << load << '\n';

    ViewportTestDevice device(D3D_DRIVER_TYPE_HARDWARE, {900, 900});
    if (device.adapter) {
        DXGI_ADAPTER_DESC description{};
        if (SUCCEEDED(device.adapter->GetDesc(&description)))
            std::wcout << L"PSD_VIEWPORT adapter=" << description.Description << L'\n';
    }
    ComPtr<ID3D11Query> complete;
    const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
    RequireViewportHr(device.d3d->CreateQuery(&query, complete.GetAddressOf()), "create GPU completion query");
    const auto drawAndWait = [&](const std::shared_ptr<const ViewportScene>& scene, D2D1_RECT_F rect) {
        const auto draw = Clock::now();
        device.Draw(scene, rect, true);
        device.immediate->End(complete.Get());
        HRESULT result;
        while ((result = device.immediate->GetData(complete.Get(), nullptr, 0, 0)) == S_FALSE) {
            if (elapsed(draw) > 5000) throw std::runtime_error("timeout waiting for PSD viewport GPU");
            SwitchToThread();
        }
        RequireViewportHr(result, "wait for PSD viewport GPU");
        return elapsed(draw);
    };
    ViewportResources resources;
    for (const bool fit : {true, false}) {
        device.compositor.Reset();
        const float width = static_cast<float>(document->width());
        const float height = static_cast<float>(document->height());
        const float scale = fit ? std::min(device.size.width / width, device.size.height / height) : 1.0f;
        const float left = (device.size.width - width * scale) * 0.5f;
        const float top = (device.size.height - height * scale) * 0.5f;
        const D2D1_RECT_F placement{left, top, left + width * scale, top + height * scale};
        constexpr D2D1_RECT_F padded{-32, -32, 932, 932};
        const auto sampling = SelectLayerRasterRequest(document->width(), document->height(), placement, padded);
        const auto preparing = Clock::now();
        std::string reason;
        const auto scene = resources.Prepare(document, {}, {}, {}, {}, reason, sampling);
        const double prep = elapsed(preparing);
        if (!scene) throw std::runtime_error(reason);
        const double cold = drawAndWait(scene, placement);
        std::vector<double> durations;
        uint64_t peakVideoBytes = 0;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        auto cache = device.compositor.CacheStats();
        auto peakTextureBytes = cache.uploadedBytes;
        auto peakSurfaceBytes = cache.retainedSurfaceBytes;
#endif
        for (size_t i = 0; i < 60; ++i) {
            const float offset = static_cast<float>(i % 25) - 12.0f;
            durations.push_back(drawAndWait(scene, {placement.left + offset, placement.top + offset,
                placement.right + offset, placement.bottom + offset}));
            DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
            if (device.adapter && SUCCEEDED(device.adapter->QueryVideoMemoryInfo(
                0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory))) {
                peakVideoBytes = std::max<uint64_t>(peakVideoBytes, memory.CurrentUsage);
            }
#if defined(QIEWER_ENABLE_TEST_HOOKS)
            cache = device.compositor.CacheStats();
            peakTextureBytes = std::max(peakTextureBytes, cache.uploadedBytes);
            peakSurfaceBytes = std::max(peakSurfaceBytes, cache.retainedSurfaceBytes);
#endif
        }
        std::ranges::sort(durations);
        PROCESS_MEMORY_COUNTERS counters{};
        GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters));
        std::cout << "PSD_VIEWPORT mode=" << (fit ? "fit" : "center_1x")
                  << " physical=900x900 source=" << (sampling.area.right - sampling.area.left)
                  << 'x' << (sampling.area.bottom - sampling.area.top) << " step=" << sampling.step
                  << " prepare_ms=" << prep << " cold_ms=" << cold
                  << " gpu_complete_p50_ms=" << durations[29] << " gpu_complete_p95_ms=" << durations[56]
                  << " peak_gpu_process_bytes=" << peakVideoBytes
#if defined(QIEWER_ENABLE_TEST_HOOKS)
                  << " peak_texture_bytes=" << peakTextureBytes
                  << " peak_reserved_surface_bytes=" << peakSurfaceBytes
                  << " retained_source_bytes=" << resources.RetainedBytes()
                  << " uploads=" << device.compositor.UploadCount()
                  << " backdrop_hits=" << cache.backdropHits << " group_hits=" << cache.groupHits
#endif
                  << " peak_working_set_bytes=" << counters.PeakWorkingSetSize << '\n';
    }
    return 0;
}
} // namespace

void TestS4ViewportAndComplexLayers();
void TestS5WritebackMatrixAndFullResRoundTrip();
void TestS5_2BoundarySampleSuite();

void RunBatchPackageSelfTest() {
    namespace bp = qiewer::psdbatch;
    // 1. Layer keys
    auto kNative = bp::MakeBatchLayerKey(42u, true, 7u, L"tok1");
    assert(!kNative.fallbackKey && kNative.key == L"ps:42");
    auto kDup = bp::MakeBatchLayerKey(42u, false, 7u, L"tok1");
    assert(kDup.fallbackKey && kDup.key == L"fb:tok1:7");
    auto kMissing = bp::MakeBatchLayerKey(std::nullopt, true, 9u, L"tok2");
    assert(kMissing.fallbackKey && kMissing.key == L"fb:tok2:9");

    // 2. Source identity comparison
    bp::BatchSourceIdentity srcA{};
    srcA.valid = true; srcA.hasStableFileId = true; srcA.hasChangeTime = true;
    srcA.volumeSerial = 100u; srcA.fileId = 200u; srcA.bytes = 4096u;
    srcA.lastWriteLow = 10u; srcA.lastWriteHigh = 20u; srcA.changeTime = 30;
    srcA.docWidth = 800; srcA.docHeight = 600; srcA.pathHint = L"C:\\a.psd";
    srcA.exportSessionToken = L"sess1";
    auto srcSame = srcA;
    assert(bp::CompareBatchSourceIdentity(srcA, srcSame) == bp::SourceMatchStatus::ExactMatch);
    auto srcChanged = srcA; srcChanged.bytes = 8192u;
    assert(bp::CompareBatchSourceIdentity(srcA, srcChanged) == bp::SourceMatchStatus::LayoutChanged);
    auto srcOther = srcA; srcOther.fileId = 999u;
    assert(bp::CompareBatchSourceIdentity(srcA, srcOther) == bp::SourceMatchStatus::Mismatch);
    auto srcInvalid = srcA; srcInvalid.valid = false;
    assert(bp::CompareBatchSourceIdentity(srcA, srcInvalid) == bp::SourceMatchStatus::Mismatch);

    // 3. Asset stem sanitization & unique dir
    assert(bp::SanitizeBatchAssetStem(3, L"主图:A/B*?") == L"003_主图_A_B__");
    const std::filesystem::path tmpRoot =
        std::filesystem::temp_directory_path() / L"qiewer_psd_batch_pkg_test";
    std::error_code ec;
    std::filesystem::remove_all(tmpRoot, ec);
    std::filesystem::create_directories(tmpRoot, ec);
    const auto pkgDir = bp::SuggestUniqueBatchPackageDir(tmpRoot, L"海报");
    assert(pkgDir.filename().wstring() == L"海报_替换包");
    std::filesystem::create_directories(pkgDir / bp::kImagesFolderName, ec);
    const auto pkgDir2 = bp::SuggestUniqueBatchPackageDir(tmpRoot, L"海报");
    assert(pkgDir2.filename().wstring() == L"海报_替换包_2");

    // 4. Safe asset path & auto match
    const auto imgDir = pkgDir / bp::kImagesFolderName;
    std::filesystem::create_directories(imgDir / L"sub", ec);
    { std::ofstream(imgDir / L"sub" / L"ok.png", std::ios::binary) << "png"; }
    { std::ofstream(imgDir / L"001_banner.PNG", std::ios::binary) << "png"; }
    std::filesystem::path resolved;
    std::wstring err;
    assert(bp::ResolveSafePackageAssetPath(imgDir, L"sub/ok.png", resolved, err));
    assert(!bp::ResolveSafePackageAssetPath(imgDir, L"C:\\Windows\\win.ini", resolved, err));
    assert(!bp::ResolveSafePackageAssetPath(imgDir, L"..\\escape.png", resolved, err));
    assert(!bp::ResolveSafePackageAssetPath(imgDir, L"\\\\server\\share\\x.png", resolved, err));
    assert(!bp::ResolveSafePackageAssetPath(imgDir, L"missing.png", resolved, err));
    const std::vector<std::wstring> exts = {L".png", L".jpg", L".jpeg", L".bmp", L".tif", L".tiff"};
    assert(bp::AutoMatchImageInDir(imgDir, L"001_banner", exts, resolved, err) && !resolved.empty());
    assert(bp::AutoMatchImageInDir(imgDir, L"999_none", exts, resolved, err) && resolved.empty());
    { std::ofstream(imgDir / L"001_banner.jpg", std::ios::binary) << "jpg"; }
    assert(!bp::AutoMatchImageInDir(imgDir, L"001_banner", exts, resolved, err) && err.find(L"匹配到多张图片") != std::wstring::npos);

    // 5. XLSX export/import round-trip (OPC + XmlLite)
    bp::BatchExportRequest req;
    req.workbookPath = pkgDir / bp::kWorkbookFileName;
    req.source = srcA;
    req.textRows = {
        {L"ps:1", L"组A / 子组", L"标题", L"原文", L"200×100", L"24", L"  00123\n=SUM(A1)  ", L""},
        {L"ps:2", L"组B", L"副标", L"旧副标", L"点文字", L"18", L"", L"清空"},
        {L"ps:3", L"组B", L"备注", L"不变", L"点文字", L"14", L"不变", L""},
        {L"ps:4", L"组C", L"冲突", L"原文", L"点文字", L"14", L"", L"替换"},
        {L"ps:5", L"组C", L"冲突2", L"原文", L"点文字", L"14", L"多出的字", L"清空"},
        {L"ps:6", L"组C", L"删空", L"原文", L"点文字", L"14", L"", L""},
    };
    req.imageRows = {
        {L"ps:10", L"组A", L"主图", L"400×300", L"001_主图", L"sub/ok.png", L"完整显示"},
        {L"ps:11", L"组B", L"角标", L"100×100", L"002_角标", L"", L""},
    };
    req.targets = {
        {L"ps:1", L"text", false}, {L"ps:2", L"text", false},
        {L"ps:10", L"image", false},
    };
    assert(bp::ExportBatchPackageXlsx(req, err));
    const auto imp = bp::ImportBatchPackageXlsx(req.workbookPath);
    assert(imp.ok);
    assert(imp.formatVersion == bp::kPackageFormatVersion);
    assert(bp::CompareBatchSourceIdentity(imp.source, srcA) == bp::SourceMatchStatus::ExactMatch);
    assert(imp.textRows.size() == 6);
    assert(!imp.textRows[0].hasError && imp.textRows[0].action == bp::TextRowAction::Replace);
    assert(imp.textRows[0].newText == L"  00123\n=SUM(A1)  ");
    assert(!imp.textRows[1].hasError && imp.textRows[1].action == bp::TextRowAction::Clear);
    assert(!imp.textRows[2].hasError && imp.textRows[2].action == bp::TextRowAction::Keep);
    assert(imp.textRows[3].hasError); // 替换 with empty new text
    assert(imp.textRows[4].hasError); // 清空 with non-empty new text
    assert(!imp.textRows[5].hasError && imp.textRows[5].action == bp::TextRowAction::Clear);
    assert(imp.imageRows.size() == 2);
    assert(!imp.imageRows[0].hasError && imp.imageRows[0].fit == bp::ImageRowFit::Contain && imp.imageRows[0].imageFile == L"sub/ok.png");
    assert(!imp.imageRows[1].hasError && imp.imageRows[1].fit == bp::ImageRowFit::Inherit && imp.imageRows[1].imageFile.empty());

    // 6. Crop fraction & AutoFit font size
    assert(std::fabs(bp::EstimateImageCropFraction(200, 100, 100, 100, 200, 100, 0, 0, 0) - 0.5) < 1e-6);
    assert(std::fabs(bp::EstimateImageCropFraction(100, 100, 100, 100, 100, 100, 0, 0, 0) - 0.0) < 1e-6);
    assert(bp::EstimateImageCropFraction(200, 100, 100, 100, 200, 100, 0, 0, 45) > 0.25);
    auto fitted = bp::ComputeAutoFitFontSize(24.0, 12.0, 1.0, [](double pt) { return pt <= 18.0; });
    assert(fitted.has_value() && std::fabs(*fitted - 18.0) < 1e-6);
    auto impossible = bp::ComputeAutoFitFontSize(24.0, 12.0, 1.0, [](double) { return false; });
    assert(!impossible.has_value());

    std::filesystem::remove_all(tmpRoot, ec);
    std::cout << "PSD_BATCH_PACKAGE_SELFTEST status=PASS\n";
}

int RunCoreSelfTest(bool includeGui){
    RunBatchPackageSelfTest();
    RunViewportParity();
    RunViewportRgb16Parity();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    RunViewportCacheReuse();
#endif
    const auto descriptorPath = std::filesystem::temp_directory_path() / "psd_viewport_effect_descriptor.psd";
    for (const bool enabled : {false, true}) {
        std::vector<uint8_t> descriptor;
        const auto id = [&](const char* value) {
            const auto length = std::char_traits<char>::length(value);
            a32(descriptor, length == 4 ? 0 : static_cast<uint32_t>(length));
            str(descriptor, value);
        };
        a32(descriptor, 0); a32(descriptor, 16); a32(descriptor, 0); id("null"); a32(descriptor, 2);
        id("masterFXSwitch"); str(descriptor, "bool"); descriptor.push_back(1);
        id("dropShadowMulti"); str(descriptor, "VlLs"); a32(descriptor, 1);
        str(descriptor, "Objc"); a32(descriptor, 0); id("DrSh"); a32(descriptor, 1);
        id("enab"); str(descriptor, "bool"); descriptor.push_back(enabled ? 1 : 0);
        std::vector<uint8_t> extra;
        block(extra, "lfx2", descriptor);
        write(descriptorPath, makePlainRasterPsd(false, false, 0, false, extra));
        auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(descriptorPath));
        ViewportResources resources;
        std::string reason;
        const psdtext::LayerRasterRequest request{{5, 7, 8, 10}, 2};
        const auto scene = resources.Prepare(doc, {}, {}, {}, {}, reason, request);
        assert(static_cast<bool>(scene) == !enabled);
        if (scene) {
            const auto& layer = scene->layers.front();
            assert((layer.bounds == psdtext::LayerBounds{5, 7, 8, 10}));
            assert(layer.pixels->width == 2 && layer.pixels->height == 2);
        }
    }
    // Modern Photoshop Color Overlay descriptors retain their blend mode,
    // document-space RGB values and opacity. Unsupported modes and invalid
    // values must use the exact fallback instead of publishing an approximation.
    for (const auto& [mode, expected, red] : std::vector<std::tuple<const char*, const char*, double>>{
        {"Nrml", "norm", 255.0}, {"Mltp", "mul ", 255.0}, {"Scrn", "scrn", 255.0},
        {"Ovrl", "over", 255.0}, {"Dfrn", nullptr, 255.0}, {"Nrml", nullptr, 256.0}}) {
        std::vector<uint8_t> descriptor;
        const auto id = [&](const char* value) {
            const auto length = std::char_traits<char>::length(value);
            a32(descriptor, length == 4 ? 0 : static_cast<uint32_t>(length));
            str(descriptor, value);
        };
        const auto number = [&](double value) {
            const auto bits = std::bit_cast<uint64_t>(value);
            a32(descriptor, static_cast<uint32_t>(bits >> 32));
            a32(descriptor, static_cast<uint32_t>(bits));
        };
        a32(descriptor, 0); a32(descriptor, 16); a32(descriptor, 0); id("null"); a32(descriptor, 2);
        id("masterFXSwitch"); str(descriptor, "bool"); descriptor.push_back(1);
        id("SoFi"); str(descriptor, "Objc"); a32(descriptor, 0); id("SoFi"); a32(descriptor, 5);
        id("enab"); str(descriptor, "bool"); descriptor.push_back(1);
        id("present"); str(descriptor, "bool"); descriptor.push_back(1);
        id("Md  "); str(descriptor, "enum"); id("BlnM"); id(mode);
        id("Clr "); str(descriptor, "Objc"); a32(descriptor, 0); id("RGBC"); a32(descriptor, 3);
        id("Rd  "); str(descriptor, "doub"); number(red);
        id("Grn "); str(descriptor, "doub"); number(128);
        id("Bl  "); str(descriptor, "doub"); number(0);
        id("Opct"); str(descriptor, "UntF"); str(descriptor, "#Prc"); number(50);
        std::vector<uint8_t> extra;
        block(extra, "lfx2", descriptor);
        write(descriptorPath, makePlainRasterPsd(false, false, 0, false, extra));
        auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(descriptorPath));
        bool supported = false;
        const auto overlay = doc->previewColorOverlay(0, supported);
        assert(supported == (expected != nullptr));
        assert(static_cast<bool>(overlay) == supported);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(doc, {}, {}, {}, {}, reason);
        assert(static_cast<bool>(scene) == supported);
        if (overlay) {
            assert(overlay->blend_mode == expected && std::abs(overlay->opacity - 0.5f) < 0.0001f);
            assert(overlay->rgb[0] == 1 && std::abs(overlay->rgb[1] - 128.0f / 255) < 0.0001f);
            assert(scene->layers.front().overlay == overlay);
        }
    }
    std::filesystem::remove(descriptorPath);
    TestLayerModel();
    auto in=std::filesystem::temp_directory_path()/"psd_text_core_in.psd";
    auto out=std::filesystem::temp_directory_path()/"psd_text_core_out.psd";
    write(in,makePsd());
    auto d=psdtext::Document::load(in);
    assert(d.version()==1 && d.depth()==8 && d.textLayerCount()==2);
    assert(d.layerRecordCount()==2);
    assert(d.layerRecordInfo(0).text_index.has_value());
    assert(d.textLayer(0).name_utf8=="TextA");
    assert(d.textLayer(1).name_utf8=="TextB");
    assert(d.textLayer(0).text_utf8=="Hello");
    assert(d.textLayer(0).font_postscript_names.size()==1 && d.textLayer(0).font_postscript_names[0]=="ArialMT");
    assert(d.textLayer(1).font_postscript_names.size()==1 && d.textLayer(1).font_postscript_names[0]=="TimesNewRomanPSMT");
    auto paraSpec=d.renderSpec(0);
    assert(paraSpec.paragraph_text && paraSpec.has_text_box);
    assert(paraSpec.text_box_right==200.0 && paraSpec.text_box_bottom==100.0);
    assert(paraSpec.justification==0);
    assert(!paraSpec.auto_leading && paraSpec.leading==30.0);
    assert(d.textLayer(0).paragraph_text);

    // P0 state-isolation regression: preview/save must be able to work from a
    // Document copy without mutating the loaded baseline. This models the UI
    // sequence A -> preview B -> revert A -> save, where B must never leak.
    auto previewOut=std::filesystem::temp_directory_path()/"psd_text_core_preview_copy.psd";
    auto transactionOut=std::filesystem::temp_directory_path()/"psd_text_core_transaction.psd";
    {
        auto preview=d;
        preview.setText(0,"PreviewLeakSentinel");
        preview.saveAs(previewOut);
        auto savedPreview=psdtext::Document::load(previewOut);
        assert(savedPreview.textLayer(0).text_utf8=="PreviewLeakSentinel");

        auto working=d;
        working.saveAs(transactionOut);
        auto savedBaseline=psdtext::Document::load(transactionOut);
        assert(savedBaseline.textLayer(0).text_utf8=="Hello");
    }

    d.setText(0,"Longer text");
    d.setFont(0,"Arial-BoldMT");
    d.setFontSize(0,30.5);
    d.setTextColor(0,0.25,0.5,0.75);
    d.setTextJustification(0,2);
    d.setLayerName(0,"新标题");
    d.saveAs(out);

    auto d2=psdtext::Document::load(out);
    assert(d2.textLayerCount()==2);
    assert(d2.textLayer(0).text_utf8=="Longer text");
    assert(d2.textLayer(0).name_utf8=="新标题");
    assert(d2.textLayer(0).font_postscript_names.size()==1 && d2.textLayer(0).font_postscript_names[0]=="Arial-BoldMT");
    assert(std::fabs(d2.renderSpec(0).font_size-30.5)<1e-6);
    assert(std::fabs(d2.renderSpec(0).fill_r-0.25)<1e-6);
    assert(std::fabs(d2.renderSpec(0).fill_g-0.5)<1e-6);
    assert(std::fabs(d2.renderSpec(0).fill_b-0.75)<1e-6);
    assert(d2.renderSpec(0).justification==2);
    assert(d2.textLayer(1).text_utf8=="Other");
    assert(d2.textLayer(1).font_postscript_names.size()==1 && d2.textLayer(1).font_postscript_names[0]=="TimesNewRomanPSMT");
    auto bytes=read(out);
    // Font mutation must append/select a resource instead of renaming existing
    // FontSet entries. Existing resources and the untouched second layer stay intact.
    assert(containsBytes(bytes,engineLiteral(u"ArialMT")));
    assert(containsBytes(bytes,engineLiteral(u"AdobeHeitiStd-Regular")));
    assert(containsBytes(bytes,engineLiteral(u"TimesNewRomanPSMT")));
    assert(containsBytes(bytes,engineLiteral(u"Arial-BoldMT")));
    assert(contains(bytes,"Txt2"));
    assert(contains(bytes,"/RunLengthArray [ 12 ]"));
    // View cache state must be complete when Strikes are cleared.
    assert(contains(bytes,"/2 [ ]"));
    assert(contains(bytes,"/RenderedData << /RunArray [ << /RunData << /LineCount 1 >> /Length 11 >> ] >>"));
    // Txt2 remains synchronized, so Photoshop should not need the old
    // interactive cache-invalidation recovery path.
    assert(containsBytes(bytes,engineLiteral(u"Longer text\r")));
    assert(containsBytes(bytes,engineLiteral(u"Other\r")));
    assert(contains(bytes,"lnk2"));

    assert(contains(bytes,"8BIMTxt2"));
    assert(contains(bytes,"8BIMluni"));
    assert(contains(bytes,"8BIMlnk2"));

    // Reopen and save again. The second generation must be byte-stable; this is
    // the exact _textedit_textedit path that exposed the old compatibility bug.
    auto out2=std::filesystem::temp_directory_path()/"psd_text_core_out2.psd";
    auto d3=psdtext::Document::load(out);
    d3.saveAs(out2);
    auto bytes2=read(out2);
    assert(bytes2==bytes);

    // v21: the editable text model is not enough. The already-rendered text
    // layer R/G/B/A channels must be regenerated too, otherwise Photoshop shows
    // the old pixels until the user enters text-edit mode.
    auto rin=std::filesystem::temp_directory_path()/"psd_text_raster_in.psd";
    auto rout=std::filesystem::temp_directory_path()/"psd_text_raster_out.psd";
    write(rin,makeRasterPsd());
    auto rd=psdtext::Document::load(rin);
    assert(rd.textLayerCount()==1);
    auto originalSpec=rd.renderSpec(0);
    assert(originalSpec.has_reference_raster_ink);
    assert(originalSpec.reference_ink_left==21.0);
    assert(originalSpec.reference_ink_top==11.0);
    assert(originalSpec.reference_ink_right==27.0);
    assert(originalSpec.reference_ink_bottom==13.0);
    rd.setText(0,"Raster");
    auto spec=rd.renderSpec(0);
    assert(spec.text_utf8=="Raster");
    assert(spec.has_reference_raster_ink);
    psdtext::RasterizedText rr;
    rr.left=30; rr.top=40; rr.right=36; rr.bottom=43;
    rr.local_ink_left=1; rr.local_ink_top=0; rr.local_ink_right=5; rr.local_ink_bottom=3;
    rr.red=12; rr.green=34; rr.blue=56; rr.line_count=2;
    rr.alpha={
        0,0,255,255,0,0,
        0,255,255,255,255,0,
        0,0,255,255,0,0
    };
    rd.setRasterizedText(0,std::move(rr));
    std::string textCompositeNote;
    auto textComposite = rd.editedTextCompositePreview(0, textCompositeNote);
    assert(textComposite && rd.supportsCompositeRefresh());
    auto rasterReport = rd.saveAs(rout, [&](const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
        assert(w == textComposite->width && h == textComposite->height && rgb == textComposite->rgb);
        return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};
    }, false, &*textComposite);
    assert(rasterReport.thumbnail_refreshed && rasterReport.merged_composite_refreshed);
    auto rd2=psdtext::Document::load(rout);
    const auto reopenedTextComposite = rd2.mergedCompositePreview(0, textCompositeNote);
    assert(reopenedTextComposite && reopenedTextComposite->rgb == textComposite->rgb);
    assert(rd2.textLayerCount()==1 && rd2.textLayer(0).text_utf8=="Raster");
    auto savedSpec=rd2.renderSpec(0);
    assert(savedSpec.has_reference_raster_ink);
    assert(savedSpec.reference_ink_left==31.0);
    assert(savedSpec.reference_ink_top==40.0);
    assert(savedSpec.reference_ink_right==35.0);
    assert(savedSpec.reference_ink_bottom==43.0);
    auto rasterBytes=read(rout);
    // RLE compression marker must exist for all four regenerated channels.
    const std::vector<uint8_t> rleMarker{0,1};
    assert(std::search(rasterBytes.begin(),rasterBytes.end(),rleMarker.begin(),rleMarker.end())!=rasterBytes.end());
    const std::vector<uint8_t> thumbId{'8','B','I','M',0x04,0x0c};
    assert(containsBytes(rasterBytes,thumbId));
    assert(contains(rasterBytes,"/LineCount 2"));

    // v21: 16-bit RGB text layers use the same DirectWrite alpha/color cache,
    // expanded to 16-bit channel samples (v*257) and serialized with PackBits.
    auto r16in=std::filesystem::temp_directory_path()/"psd_text_raster16_in.psd";
    auto r16out=std::filesystem::temp_directory_path()/"psd_text_raster16_out.psd";
    write(r16in,makeRasterPsd16());
    auto rd16=psdtext::Document::load(r16in);
    assert(rd16.depth()==16 && rd16.colorMode()==3 && rd16.textLayerCount()==1);
    auto original16=rd16.renderSpec(0);
    assert(original16.has_reference_raster_ink);
    assert(original16.reference_ink_left==21.0 && original16.reference_ink_right==27.0);
    rd16.setText(0,"Sixteen");
    psdtext::RasterizedText rr16;
    rr16.left=30; rr16.top=40; rr16.right=36; rr16.bottom=43;
    rr16.local_ink_left=1; rr16.local_ink_top=0; rr16.local_ink_right=5; rr16.local_ink_bottom=3;
    rr16.red=12; rr16.green=34; rr16.blue=56; rr16.line_count=1;
    rr16.alpha={
        0,0,255,255,0,0,
        0,255,255,255,255,0,
        0,0,255,255,0,0
    };
    rd16.setRasterizedText(0,std::move(rr16));
    assert(!rd16.supportsCompositeRefresh());
    auto report16=rd16.saveAs(r16out);
    assert(!report16.thumbnail_refreshed);
    auto rd16b=psdtext::Document::load(r16out);
    assert(rd16b.depth()==16 && rd16b.textLayer(0).text_utf8=="Sixteen");
    auto saved16=rd16b.renderSpec(0);
    assert(saved16.has_reference_raster_ink);
    assert(saved16.reference_ink_left==31.0 && saved16.reference_ink_right==35.0);

    // v21 image module: enumerate ordinary pixel layers separately and replace
    // their RGB/A channels without flattening effects/masks/other metadata.
    auto imageIn=std::filesystem::temp_directory_path()/"psd_image_core_in.psd";
    auto imageOut=std::filesystem::temp_directory_path()/"psd_image_core_out.psd";
    write(imageIn,makePlainRasterPsd());
    auto imgDoc=psdtext::Document::load(imageIn);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    {
        const auto native = std::make_shared<const psdtext::Document>(psdtext::Document::load(imageIn));
        ViewportResources resources;
        std::string reason;
        constexpr psdtext::LayerRasterRequest fit{{0, 0, 20, 20}, 2};
        constexpr psdtext::LayerRasterRequest nativeRegion{{0, 0, 10, 10}, 1};
        constexpr psdtext::LayerRasterRequest nextRegion{{0, 0, 15, 15}, 1};
        const auto preparedFit = resources.Prepare(native, {}, {}, {}, {}, reason, fit);
        const auto preparedNative = resources.Prepare(native, {}, {}, {}, {}, reason, nativeRegion);
        assert(preparedFit && preparedNative && preparedFit != preparedNative);
        const auto retained = resources.RetainedBytes();
        size_t checks = 0;
        const auto canceled = [&] { return ++checks == 2; };
        assert(!resources.Prepare(native, {}, {}, {}, canceled, reason, nextRegion));
        assert(resources.Prepare(native, {}, {}, {}, {}, reason, fit) == preparedFit);
        assert(resources.Prepare(native, {}, {}, {}, {}, reason, nativeRegion) == preparedNative);
        assert(resources.RetainedBytes() == retained && retained > 0);
        std::cout << "PSD_VIEWPORT_CACHE source_level_reuse=2 canceled=1 retained_source_bytes=" << retained << '\n';
    }
#endif
    assert(imgDoc.textLayerCount()==0);
    assert(imgDoc.imageLayerCount()==1);
    assert(imgDoc.imageLayer(0).replace_supported);
    assert(imgDoc.imageLayer(0).name_utf8=="Photo");
    assert(imgDoc.imageLayer(0).right-imgDoc.imageLayer(0).left==4);
    assert(imgDoc.imageLayer(0).bottom-imgDoc.imageLayer(0).top==3);
    std::string mergedNote;
    auto mergedPreview=imgDoc.mergedCompositePreview(64,mergedNote);
    assert(mergedPreview.has_value());
    assert(mergedPreview->width==20 && mergedPreview->height==20);
    assert(mergedPreview->rgb.size()==20*20*3);
    assert(mergedPreview->rgb[0]==100 && mergedPreview->rgb[1]==100 && mergedPreview->rgb[2]==100);
    // v37: editor-sized previews sample/decode only contributing pixels/rows
    // instead of hydrating full document RGB planes before downscaling.
    std::string boundedRawNote;
    auto boundedRaw=imgDoc.mergedCompositePreview(8,boundedRawNote);
    assert(boundedRaw.has_value() && boundedRaw->width==8 && boundedRaw->height==8);
    assert(boundedRaw->rgb[0]==100 && boundedRaw->rgb[1]==100 && boundedRaw->rgb[2]==100);
    assert(boundedRawNote.find("bounded direct sampling")!=std::string::npos);

    auto imageRleIn=std::filesystem::temp_directory_path()/"psd_image_core_rle_in.psd";
    write(imageRleIn,makePlainRasterPsd(false,true));
    auto imgRleDoc=psdtext::Document::load(imageRleIn);
    std::string boundedRleNote;
    auto boundedRle=imgRleDoc.mergedCompositePreview(8,boundedRleNote);
    assert(boundedRle.has_value() && boundedRle->width==8 && boundedRle->height==8);
    assert(boundedRle->rgb[0]==100 && boundedRle->rgb[1]==100 && boundedRle->rgb[2]==100);
    assert(boundedRleNote.find("bounded RLE row sampling")!=std::string::npos);
    psdtext::ImageRaster replacement;
    replacement.width=4; replacement.height=3; replacement.rgba.resize(4*3*4);
    // Deliberately use non-uniform rows so PackBits output lengths differ from
    // the original raw-channel lengths. v21's test accidentally used constant
    // rows whose new RLE byte count matched the old record and missed the bug.
    for(size_t i=0;i<12;++i){
        replacement.rgba[i*4+0]=static_cast<uint8_t>((i*37+11)&255);
        replacement.rgba[i*4+1]=static_cast<uint8_t>((i*71+23)&255);
        replacement.rgba[i*4+2]=static_cast<uint8_t>((i*19+181)&255);
        replacement.rgba[i*4+3]=255;
    }
    imgDoc.setImageLayerName(0,"Replaced Photo");
    imgDoc.setImageRaster(0,std::move(replacement));
    auto imageReport=imgDoc.saveAs(imageOut);
    assert(!imageReport.thumbnail_refreshed);
    auto imgDoc2=psdtext::Document::load(imageOut);
    assert(imgDoc2.imageLayerCount()==1);
    assert(imgDoc2.imageLayer(0).name_utf8=="Replaced Photo");

    // Negative layer count identifies merged transparency, which must not be
    // silently converted into an opaque or auxiliary channel by this writer.
    const auto transparentIn = imageOut.parent_path() / "psd_composite_transparent_in.psd";
    auto transparentBytes = makePlainRasterPsd();
    transparentBytes[42] = 0xff; transparentBytes[43] = 0xff;
    write(transparentIn, transparentBytes);
    auto transparentDoc = psdtext::Document::load(transparentIn);
    assert(!transparentDoc.supportsCompositeRefresh());
    std::filesystem::remove(transparentIn);
    testLayerViewPreferences();
    testPreviewOcclusionGeometry();
    testCoreS0Part1Regressions();
    testTextTranslation();
    testRefreshedMergedComposite(imageIn, imageOut.parent_path() / "psd_composite_raw_out.psd");
    testRefreshedMergedComposite(imageRleIn, imageOut.parent_path() / "psd_composite_rle_out.psd");
    std::filesystem::remove(imageRleIn);

    auto smartIn=std::filesystem::temp_directory_path()/"psd_image_smart_in.psd";
    write(smartIn,makePlainRasterPsd(true));
    auto smartDoc=psdtext::Document::load(smartIn);
    assert(smartDoc.imageLayerCount()==1);
    assert(smartDoc.imageLayer(0).smart_object);
    // A layer merely carrying a Smart Object tag is no longer treated as a
    // replaceable cache. True Smart Object replacement requires a matching
    // embedded linked-layer payload + source dimensions.
    assert(!smartDoc.imageLayer(0).replace_supported);
    assert(!smartDoc.imageLayer(0).unsupported_reason.empty());
    auto smartRaster=smartDoc.imageLayerRaster(0);
    assert(smartRaster && smartRaster->width==4 && smartRaster->height==3);
    assert(!smartDoc.previewEmbeddedSmartObjectRaster(0, 12));

    write(smartIn, makeEmbeddedSmartObjectViewportPsd());
    {
        const auto embedded = std::make_shared<const psdtext::Document>(psdtext::Document::load(smartIn));
        assert(embedded->imageLayerCount() == 3);
        std::string reason;
        auto source = embedded->previewEmbeddedSmartObjectRaster(0, 12);
        assert(source && source->width == 4 && source->height == 3);
        assert(source->rgba[0] == 70 && source->rgba[3] == 255);
        assert(!embedded->previewEmbeddedSmartObjectRaster(0, 11));
        ViewportResources resources;
        const auto scene = resources.Prepare(embedded, {}, {}, {}, {}, reason);
        assert(scene && scene->layers.size() == 3);
        assert(scene->layers[0].pixels == scene->layers[1].pixels);
        assert(scene->layers[2].pixels != scene->layers[0].pixels);
        assert(scene->layers[2].pixels->bgra[2] == 71);
    }

    auto lockIn=std::filesystem::temp_directory_path()/"psd_image_lock_in.psd";
    write(lockIn,makePlainRasterPsd(false,false,4u));
    auto lockDoc=psdtext::Document::load(lockIn);
    assert(lockDoc.imageLayerCount()==1);
    assert(lockDoc.imageLayer(0).protection_flags==4u);
    assert(lockDoc.layerRecordInfo(0).protection_flags==4u);

    std::filesystem::remove(in); std::filesystem::remove(out); std::filesystem::remove(out2); std::filesystem::remove(previewOut); std::filesystem::remove(transactionOut);
    std::filesystem::remove(rin); std::filesystem::remove(rout);
    std::filesystem::remove(r16in); std::filesystem::remove(r16out);
    std::filesystem::remove(imageIn); std::filesystem::remove(imageOut); std::filesystem::remove(smartIn); std::filesystem::remove(lockIn);
    TestS4ViewportAndComplexLayers();
    TestS5WritebackMatrixAndFullResRoundTrip();
    TestS5_2BoundarySampleSuite();
    // Phase 4 unified image/text regressions:
    // 1) Adaptive placement rules (Contain / Cover / Center / Stretch)
    {
        const auto pContain = ResolveImagePlacement(800, 400, 400, 400, ImageFitMode::Contain);
        assert(std::fabs(pContain.width - 400.0) < 1e-6 && std::fabs(pContain.height - 200.0) < 1e-6);
        assert(std::fabs(pContain.offset_x - 0.0) < 1e-6 && std::fabs(pContain.offset_y - 100.0) < 1e-6);
        const auto pCover = ResolveImagePlacement(800, 400, 400, 400, ImageFitMode::Cover);
        assert(std::fabs(pCover.width - 800.0) < 1e-6 && std::fabs(pCover.height - 400.0) < 1e-6);
        assert(std::fabs(pCover.offset_x - (-200.0)) < 1e-6 && std::fabs(pCover.offset_y - 0.0) < 1e-6);
        const auto pCenter = ResolveImagePlacement(120, 60, 400, 400, ImageFitMode::Center);
        assert(std::fabs(pCenter.width - 120.0) < 1e-6 && std::fabs(pCenter.height - 60.0) < 1e-6);
        assert(std::fabs(pCenter.offset_x - 140.0) < 1e-6 && std::fabs(pCenter.offset_y - 170.0) < 1e-6);
        const auto pStretch = ResolveImagePlacement(800, 400, 400, 400, ImageFitMode::Stretch);
        assert(std::fabs(pStretch.width - 400.0) < 1e-6 && std::fabs(pStretch.height - 400.0) < 1e-6);
    }

    // 2) Auto-create -1 Alpha channel on unlocked 3-channel RGB-only raster layer,
    //    while keeping transparency-locked layers (e.g. Background) rejected.
    {
        auto makeRgbOnlyPsd = [&](uint32_t lockFlags) {
            constexpr int w = 4, h = 3;
            std::vector<uint8_t> b;
            str(b, "8BPS"); a16(b, 1); for (int i = 0; i < 6; ++i) b.push_back(0);
            a16(b, 3); a32(b, 20); a32(b, 20); a16(b, 8); a16(b, 3);
            a32(b, 0); a32(b, 0);
            std::vector<uint8_t> rec;
            a32(rec, 0); a32(rec, 0); a32(rec, h); a32(rec, w);
            a16(rec, 3); // R, G, B only (NO -1 alpha)
            for (int c = 0; c < 3; ++c) { a16(rec, static_cast<uint16_t>(c)); a32(rec, static_cast<uint32_t>(2 + w * h)); }
            str(rec, "8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
            std::vector<uint8_t> extra; a32(extra, 0); a32(extra, 0);
            const char* nm = "RgbOnly";
            extra.push_back(static_cast<uint8_t>(std::char_traits<char>::length(nm)));
            str(extra, nm);
            while (extra.size() % 4) extra.push_back(0);
            if (lockFlags) {
                std::vector<uint8_t> lf; a32(lf, lockFlags);
                block(extra, "lspf", lf, 2);
            }
            a32(rec, static_cast<uint32_t>(extra.size())); rec.insert(rec.end(), extra.begin(), extra.end());
            std::vector<uint8_t> li; a16(li, 1); li.insert(li.end(), rec.begin(), rec.end());
            for (int c = 0; c < 3; ++c) {
                a16(li, 0);
                for (int i = 0; i < w * h; ++i) li.push_back(static_cast<uint8_t>(40 + c * 50));
            }
            if (li.size() & 1) li.push_back(0);
            std::vector<uint8_t> lm; a32(lm, static_cast<uint32_t>(li.size())); lm.insert(lm.end(), li.begin(), li.end()); a32(lm, 0);
            a32(b, static_cast<uint32_t>(lm.size())); b.insert(b.end(), lm.begin(), lm.end());
            a16(b, 0);
            for (int c = 0; c < 3; ++c) for (int i = 0; i < 20 * 20; ++i) b.push_back(100);
            return b;
        };
        auto noAlphaIn = std::filesystem::temp_directory_path() / "psd_no_alpha_in.psd";
        auto noAlphaOut = std::filesystem::temp_directory_path() / "psd_no_alpha_out.psd";
        psdtext::ImageRaster transRaster{4, 3, std::vector<uint8_t>(4 * 3 * 4, 0)};
        for (size_t i = 0; i < 12; ++i) {
            transRaster.rgba[i * 4 + 0] = 200;
            transRaster.rgba[i * 4 + 1] = 100;
            transRaster.rgba[i * 4 + 2] = 50;
            transRaster.rgba[i * 4 + 3] = (i % 2 == 0) ? 128 : 255;
        }
        // Unlocked 3-channel layer auto-creates -1 Alpha channel.
        write(noAlphaIn, makeRgbOnlyPsd(0u));
        auto unlockedDoc = psdtext::Document::load(noAlphaIn);
        assert(!unlockedDoc.imageLayer(0).has_alpha);
        unlockedDoc.setImageRaster(0, transRaster);
        unlockedDoc.saveAs(noAlphaOut);
        auto reloaded = psdtext::Document::load(noAlphaOut);
        assert(reloaded.imageLayer(0).has_alpha);
        auto checkR = reloaded.imageLayerRaster(0);
        assert(checkR && checkR->rgba[3] == 128 && checkR->rgba[7] == 255);
        // Transparency-locked 3-channel layer must still reject transparent pixels.
        write(noAlphaIn, makeRgbOnlyPsd(1u));
        auto lockedDoc = psdtext::Document::load(noAlphaIn);
        bool rejected = false;
        try { lockedDoc.setImageRaster(0, transRaster); } catch (const std::runtime_error&) { rejected = true; }
        assert(rejected);
        std::filesystem::remove(noAlphaIn);
        std::filesystem::remove(noAlphaOut);
    }

    // 3) TySh 2x2 affine transform serialization round-trip (scale + rotation + anchor shift).
    {
        auto txIn = std::filesystem::temp_directory_path() / "psd_text_affine_in.psd";
        auto txOut = std::filesystem::temp_directory_path() / "psd_text_affine_out.psd";
        write(txIn, makeRasterPsd(true));
        auto rTxDoc = psdtext::Document::load(txIn);
        const auto cap = rTxDoc.operationCapability(rTxDoc.textLayer(0).stack_index, psdtext::LayerOperation::TextGeometryScale);
        assert(cap.canPreview && cap.canCommitEdit && cap.canSavePSD && cap.canExportFlattened);
        const auto baseM = rTxDoc.textTransformMatrix(0);
        assert(baseM.has_value());
        const double sx = 1.5, sy = 0.8, deg = 30.0, shX = 12.0, shY = -7.0;
        rTxDoc.setTextTransform(0, sx, sy, deg, shX, shY);
        rTxDoc.saveAs(txOut);
        auto rTxDoc2 = psdtext::Document::load(txOut);
        const auto newM = rTxDoc2.textTransformMatrix(0);
        assert(newM.has_value());
        const double rad = deg * 3.14159265358979323846 / 180.0;
        const double c = std::cos(rad), s = std::sin(rad);
        const double sxx = (*baseM)[0] * sx, sxy = (*baseM)[1] * sx;
        const double syx = (*baseM)[2] * sy, syy = (*baseM)[3] * sy;
        assert(std::fabs((*newM)[0] - (sxx * c - sxy * s)) < 1e-6);
        assert(std::fabs((*newM)[1] - (sxx * s + sxy * c)) < 1e-6);
        assert(std::fabs((*newM)[2] - (syx * c - syy * s)) < 1e-6);
        assert(std::fabs((*newM)[3] - (syx * s + syy * c)) < 1e-6);
        assert(std::fabs((*newM)[4] - ((*baseM)[4] + shX)) < 1e-6);
        assert(std::fabs((*newM)[5] - ((*baseM)[5] + shY)) < 1e-6);
        std::filesystem::remove(txIn);
        std::filesystem::remove(txOut);
    }

    // 4) Single-instance axis-aligned embedded Smart Object SoLd/Trnf rewrite round-trip;
    //    shared multi-instance Smart Objects must stay locked to framed mode.
    {
        auto soIn = std::filesystem::temp_directory_path() / "psd_smart_trnf_in.psd";
        auto soOut = std::filesystem::temp_directory_path() / "psd_smart_trnf_out.psd";
        // makeEmbeddedSmartObjectViewportPsd has 3 instances sharing Idnt "S" -> must reject.
        write(soIn, makeEmbeddedSmartObjectViewportPsd());
        auto sharedDoc = psdtext::Document::load(soIn);
        std::string sharedWhy;
        assert(!sharedDoc.canRewriteSmartObjectBounds(0, &sharedWhy));
        assert(!sharedWhy.empty());

        // Single-instance embedded Smart Object -> allowed and Trnf quad round-trips.
        const auto appendU64 = [](std::vector<uint8_t>& bytes, uint64_t value) {
            a32(bytes, static_cast<uint32_t>(value >> 32u));
            a32(bytes, static_cast<uint32_t>(value));
        };
        auto source = std::vector<uint8_t>{};
        str(source, "8BPS"); a16(source, 1); source.insert(source.end(), 6, 0);
        a16(source, 3); a32(source, 3); a32(source, 4); a16(source, 8); a16(source, 3);
        a32(source, 0); a32(source, 0); a32(source, 0); a16(source, 0);
        for (const uint8_t value : {uint8_t{70}, uint8_t{110}, uint8_t{150}})
            source.insert(source.end(), 12, value);
        std::vector<uint8_t> descriptor;
        str(descriptor, "IdntTEXT"); a32(descriptor, 2); u16be(descriptor, std::u16string{u'Q', 0});
        str(descriptor, "TrnfVlLs"); a32(descriptor, 8);
        for (const double value : {6.0, 5.0, 10.0, 5.0, 10.0, 8.0, 6.0, 8.0}) {
            str(descriptor, "doub"); appendU64(descriptor, std::bit_cast<uint64_t>(value));
        }
        str(descriptor, "Wdthdoub"); appendU64(descriptor, std::bit_cast<uint64_t>(4.0));
        str(descriptor, "Hghtdoub"); appendU64(descriptor, std::bit_cast<uint64_t>(3.0));
        std::vector<uint8_t> blocks;
        block(blocks, "SoLd", descriptor);
        std::vector<uint8_t> rec = makePlainRasterLayerRecord("SingleSO", 4, 3, false, 0, false, 0, blocks);
        std::vector<uint8_t> li; a16(li, 1); li.insert(li.end(), rec.begin(), rec.end());
        for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), 12, c == 0 ? uint8_t{255} : uint8_t{90}); }
        if (li.size() & 1) li.push_back(0);
        std::vector<uint8_t> lm;
        a32(lm, static_cast<uint32_t>(li.size()));
        lm.insert(lm.end(), li.begin(), li.end());
        a32(lm, 0); // global layer mask length
        std::vector<uint8_t> linkedRecord;
        str(linkedRecord, "liFD"); a32(linkedRecord, 4);
        linkedRecord.insert(linkedRecord.end(), {1, 'Q'});
        a32(linkedRecord, 1); u16be(linkedRecord, u"x");
        str(linkedRecord, "8BPS8BIM"); appendU64(linkedRecord, source.size());
        linkedRecord.push_back(0);
        linkedRecord.insert(linkedRecord.end(), source.begin(), source.end());
        std::vector<uint8_t> linked;
        appendU64(linked, linkedRecord.size());
        linked.insert(linked.end(), linkedRecord.begin(), linkedRecord.end());
        while (linked.size() % 4u) linked.push_back(0);
        block(lm, "lnk2", linked, 4);
        std::vector<uint8_t> singlePsd;
        str(singlePsd, "8BPS"); a16(singlePsd, 1); singlePsd.insert(singlePsd.end(), 6, 0);
        a16(singlePsd, 3); a32(singlePsd, 20); a32(singlePsd, 20); a16(singlePsd, 8); a16(singlePsd, 3);
        a32(singlePsd, 0); a32(singlePsd, 0);
        a32(singlePsd, static_cast<uint32_t>(lm.size())); singlePsd.insert(singlePsd.end(), lm.begin(), lm.end());
        a16(singlePsd, 0); singlePsd.insert(singlePsd.end(), 3 * 400, 128);
        write(soIn, singlePsd);
        auto singleDoc = psdtext::Document::load(soIn);
        std::string singleWhy;
        assert(singleDoc.canRewriteSmartObjectBounds(0, &singleWhy));
        singleDoc.setSmartObjectBoundsTransform(0, 2, 3, 14, 19);
        singleDoc.saveAs(soOut);
        auto singleDoc2 = psdtext::Document::load(soOut);
        const auto meta = singleDoc2.layerMetadata(singleDoc2.imageLayer(0).stack_index);
        assert(meta.has_smart_object_transform);
        const std::array<double, 8> expected{3.0, 2.0, 19.0, 2.0, 19.0, 14.0, 3.0, 14.0};
        for (size_t k = 0; k < 8; ++k) assert(std::fabs(meta.smart_object_transform[k] - expected[k]) < 1e-6);
        std::filesystem::remove(soIn);
        std::filesystem::remove(soOut);
    }

    if (includeGui) return RunPsdGuiSelfTest();
    std::cout << "psd_text_core core self-test OK\n";
    return 0;
}

void TestS5WritebackMatrixAndFullResRoundTrip() {
    using Operation = psdtext::LayerOperation;
    const auto tmpDir = std::filesystem::temp_directory_path() / "qiewer_s5_1_matrix";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir);
    struct DirGuard {
        std::filesystem::path p;
        ~DirGuard() { std::error_code e; std::filesystem::remove_all(p, e); }
    } guard{tmpDir};

    const psdtext::JpegEncoder okEncoder = [](const std::vector<uint8_t>&, uint32_t, uint32_t) {
        return std::vector<uint8_t>{0xff, 0xd8, 0xff, 0xd9};
    };

    auto buildLayerRecord = [](const char* name, int32_t top, int32_t left, int32_t bottom, int32_t right,
                               const std::vector<std::pair<int16_t, std::vector<uint8_t>>>& channels,
                               const char* blend4, uint8_t opacity, uint8_t clipping,
                               const std::vector<uint8_t>& maskPayload,
                               const std::vector<uint8_t>& extraBlocks) {
        std::vector<uint8_t> rec;
        a32(rec, static_cast<uint32_t>(top));
        a32(rec, static_cast<uint32_t>(left));
        a32(rec, static_cast<uint32_t>(bottom));
        a32(rec, static_cast<uint32_t>(right));
        a16(rec, static_cast<uint16_t>(channels.size()));
        for (const auto& [cid, cdata] : channels) {
            a16(rec, static_cast<uint16_t>(cid));
            a32(rec, static_cast<uint32_t>(cdata.size()));
        }
        str(rec, "8BIM");
        rec.insert(rec.end(), blend4, blend4 + 4);
        rec.push_back(opacity);
        rec.push_back(clipping);
        rec.push_back(0);
        rec.push_back(0);
        std::vector<uint8_t> extra;
        a32(extra, static_cast<uint32_t>(maskPayload.size()));
        extra.insert(extra.end(), maskPayload.begin(), maskPayload.end());
        a32(extra, 0);
        extra.push_back(static_cast<uint8_t>(std::strlen(name)));
        str(extra, name);
        while (extra.size() % 4u) extra.push_back(0);
        extra.insert(extra.end(), extraBlocks.begin(), extraBlocks.end());
        a32(rec, static_cast<uint32_t>(extra.size()));
        rec.insert(rec.end(), extra.begin(), extra.end());
        return rec;
    };
    auto rawChan = [](uint32_t w, uint32_t h, uint8_t val) {
        std::vector<uint8_t> d;
        a16(d, 0);
        d.insert(d.end(), static_cast<size_t>(w) * h, val);
        return d;
    };
    auto makeMaskPayload = [](int32_t t, int32_t l, int32_t b, int32_t r, uint8_t defVal, uint8_t flags) {
        std::vector<uint8_t> m;
        a32(m, static_cast<uint32_t>(t));
        a32(m, static_cast<uint32_t>(l));
        a32(m, static_cast<uint32_t>(b));
        a32(m, static_cast<uint32_t>(r));
        m.push_back(defVal);
        m.push_back(flags);
        a16(m, 0);
        return m;
    };
    auto assemblePsd = [](uint16_t width, uint16_t height, uint16_t depth, uint16_t colorMode,
                          int16_t layerCountSigned, const std::vector<std::vector<uint8_t>>& records,
                          const std::vector<std::vector<uint8_t>>& allChannelData) {
        std::vector<uint8_t> li;
        a16(li, static_cast<uint16_t>(layerCountSigned));
        for (const auto& rec : records) li.insert(li.end(), rec.begin(), rec.end());
        for (const auto& ch : allChannelData) li.insert(li.end(), ch.begin(), ch.end());
        if (li.size() & 1u) li.push_back(0);
        std::vector<uint8_t> lm;
        a32(lm, static_cast<uint32_t>(li.size()));
        lm.insert(lm.end(), li.begin(), li.end());
        a32(lm, 0);
        std::vector<uint8_t> file;
        str(file, "8BPS");
        a16(file, 1);
        file.insert(file.end(), 6, 0);
        const uint16_t docCh = colorMode == 4 ? 4u : (colorMode == 2 ? 1u : 3u);
        a16(file, docCh);
        a32(file, height);
        a32(file, width);
        a16(file, depth);
        a16(file, colorMode);
        a32(file, 0);
        a32(file, 0);
        a32(file, static_cast<uint32_t>(lm.size()));
        file.insert(file.end(), lm.begin(), lm.end());
        a16(file, 0);
        const size_t bytesPerSample = depth == 16 ? 2u : 1u;
        file.insert(file.end(), static_cast<size_t>(width) * height * docCh * bytesPerSample, 128);
        return file;
    };
    auto makeIdentityCurves = []() {
        std::vector<uint8_t> c;
        c.push_back(1); // map format
        a16(c, 1);      // version 1 (bitmask)
        a32(c, 1);      // master channel bit 0
        for (int i = 0; i < 256; ++i) c.push_back(static_cast<uint8_t>(std::min(255, i + 10)));
        return c;
    };

    // 1. Tier 1: 8-bit RGB positive layer count with Normal/Multiply/Screen/Overlay,
    // linked & unlinked pixel masks, clipped layer, Curves adjustment mask, and unknown block.
    {
        constexpr uint16_t w = 24, h = 24;
        std::vector<std::vector<uint8_t>> recs;
        std::vector<std::vector<uint8_t>> chans;
        auto pushLayer = [&](const char* name, int32_t t, int32_t l, int32_t b, int32_t r,
                             const std::vector<std::pair<int16_t, std::vector<uint8_t>>>& ch,
                             const char* blend, uint8_t opacity, uint8_t clipping,
                             const std::vector<uint8_t>& mask, const std::vector<uint8_t>& extra) {
            recs.push_back(buildLayerRecord(name, t, l, b, r, ch, blend, opacity, clipping, mask, extra));
            for (const auto& [cid, data] : ch) { (void)cid; chans.push_back(data); }
        };

        // 0: Base Normal layer (full canvas) + unknown block zzzz with odd length 3 and 0xa5 pad
        std::vector<uint8_t> baseExtra;
        block(baseExtra, "zzzz", {0x11, 0x22, 0x33});
        baseExtra.back() = 0xa5;
        pushLayer("Base", 0, 0, h, w,
                  {{int16_t{-1}, rawChan(w, h, 255)}, {int16_t{0}, rawChan(w, h, 100)}, {int16_t{1}, rawChan(w, h, 120)}, {int16_t{2}, rawChan(w, h, 140)}},
                  "norm", 255, 0, {}, baseExtra);

        // 1: Clipped Multiply layer
        pushLayer("ClipMul", 2, 2, 14, 14,
                  {{int16_t{-1}, rawChan(12, 12, 255)}, {int16_t{0}, rawChan(12, 12, 200)}, {int16_t{1}, rawChan(12, 12, 150)}, {int16_t{2}, rawChan(12, 12, 100)}},
                  "mul ", 220, 1, {}, {});

        // 2: Screen layer with LINKED pixel mask (relative_to_layer = true, flag=1)
        pushLayer("LinkedMask", 4, 4, 12, 12,
                  {{int16_t{-1}, rawChan(8, 8, 255)}, {int16_t{0}, rawChan(8, 8, 240)}, {int16_t{1}, rawChan(8, 8, 80)}, {int16_t{2}, rawChan(8, 8, 60)},
                   {int16_t{-2}, rawChan(8, 8, 200)}},
                  "scrn", 255, 0, makeMaskPayload(0, 0, 8, 8, 0, 1), {});

        // 3: Overlay layer with INDEPENDENT pixel mask (relative_to_layer = false, flag=0)
        pushLayer("IndepMask", 2, 2, 10, 10,
                  {{int16_t{-1}, rawChan(8, 8, 255)}, {int16_t{0}, rawChan(8, 8, 90)}, {int16_t{1}, rawChan(8, 8, 210)}, {int16_t{2}, rawChan(8, 8, 120)},
                   {int16_t{-2}, rawChan(6, 6, 180)}},
                  "over", 255, 0, makeMaskPayload(3, 3, 9, 9, 0, 0), {});

        // 4: Curves adjustment layer with pixel mask (default_value = 255)
        std::vector<uint8_t> curvExtra;
        block(curvExtra, "curv", makeIdentityCurves());
        pushLayer("CurvesAdj", 0, 0, 0, 0,
                  {{int16_t{0}, rawChan(0, 0, 0)}, {int16_t{1}, rawChan(0, 0, 0)}, {int16_t{2}, rawChan(0, 0, 0)}, {int16_t{-2}, rawChan(10, 10, 160)}},
                  "norm", 255, 0, makeMaskPayload(1, 1, 11, 11, 255, 0), curvExtra);

        const auto inPath = tmpDir / "tier1_in.psd";
        const auto outPath = tmpDir / "tier1_out.psd";
        write(inPath, assemblePsd(w, h, 8, 3, static_cast<int16_t>(recs.size()), recs, chans));

        auto doc = psdtext::Document::load(inPath);
        assert(!doc.hasNegativeLayerCount() && doc.supportsCompositeRefresh());
        for (size_t i = 0; i < 4; ++i) {
            const auto cap = doc.operationCapability(i, Operation::MoveContainer);
            assert(cap.canPreview && cap.canCommitEdit && cap.canSavePSD && cap.canExportFlattened);
        }
        const auto curvCap = doc.operationCapability(4, Operation::MoveContainer);
        assert(curvCap.canPreview && curvCap.canCommitEdit && curvCap.canSavePSD && curvCap.canExportFlattened);

        // Mutate linked mask layer (move + scale from 8x8 to 12x12)
        const auto linkedIdx = *doc.layerRecordInfo(2).image_index;
        doc.setImageLayerBounds(linkedIdx, 6, 6, 18, 18);
        doc.setImageRaster(linkedIdx, psdtext::ImageRaster{12, 12, std::vector<uint8_t>(12 * 12 * 4, 200)});
        doc.setLayerPixelMaskBounds(2, 6, 6, 18, 18);

        // Mutate independent mask layer (move layer only, mask stays at absolute [3,3,9,9])
        const auto indepIdx = *doc.layerRecordInfo(3).image_index;
        doc.setImageLayerBounds(indepIdx, 8, 8, 16, 16);
        doc.setImageRaster(indepIdx, psdtext::ImageRaster{8, 8, std::vector<uint8_t>(8 * 8 * 4, 180)});

        // Mutate Curves mask bounds
        doc.setLayerPixelMaskBounds(4, 4, 5, 14, 15);

        // Render full-resolution composite via S3 ViewportCompositor
        auto sharedDoc = std::make_shared<const psdtext::Document>(doc);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(sharedDoc, {}, {}, {}, {}, reason);
        assert(scene && scene->width == w && scene->height == h);
        // Verify ViewportLayerOverride::visible hides a layer without mutating the source document.
        const ViewportLayerOverride hideOverride{.recordIndex = 2, .visible = false};
        const auto hiddenScene = resources.Prepare(sharedDoc, {}, {}, {}, {}, reason,
            std::nullopt, true, std::span<const ViewportLayerOverride>(&hideOverride, 1));
        assert(hiddenScene);
        assert(std::none_of(hiddenScene->layers.begin(), hiddenScene->layers.end(),
            [](const auto& layer) { return layer.recordIndex == 2; }));
        assert(sharedDoc->layerRecordInfo(2).visible);
        auto fullComposite = RenderViewportSceneFullResolution(scene, reason, false, true);
        assert(fullComposite && fullComposite->width == w && fullComposite->height == h);

        // Toggle layer 2 visibility off and verify save requires composite refresh and persists on reload.
        doc.setLayerVisible(2, false);
        assert(!doc.layerRecordInfo(2).visible);
        bool rejectedNoComposite = false;
        try {
            (void)doc.saveAs(outPath, okEncoder, true, nullptr, nullptr, false);
        } catch (const std::exception&) {
            rejectedNoComposite = true;
        }
        assert(rejectedNoComposite);
        auto hiddenComposite = RenderViewportSceneFullResolution(hiddenScene, reason, false, true);
        assert(hiddenComposite && hiddenComposite->width == w && hiddenComposite->height == h);
        const auto report = doc.saveAs(outPath, okEncoder, true, &*hiddenComposite, nullptr, true);
        assert(report.merged_composite_refreshed && report.thumbnail_refreshed);

        const auto reopened = psdtext::Document::load(outPath);
        assert(reopened.width() == w && reopened.height() == h);
        assert(reopened.layerRecordCount() == 5);
        assert(!reopened.layerRecordInfo(2).visible);
        // Verify toggling back on persists as visible on reload.
        auto reopenedMut = reopened;
        reopenedMut.setLayerVisible(2, true);
        assert(reopenedMut.layerRecordInfo(2).visible);
        const auto outShowPath = tmpDir / "tier1_out_show.psd";
        const auto showReport = reopenedMut.saveAs(outShowPath, okEncoder, true, &*fullComposite, nullptr, true);
        assert(showReport.merged_composite_refreshed && showReport.thumbnail_refreshed);
        const auto reopenedShown = psdtext::Document::load(outShowPath);
        assert(reopenedShown.layerRecordInfo(2).visible);
        // Verify linked mask resized & moved in doc space
        const auto linkedMeta = reopened.layerMetadata(2);
        assert(linkedMeta.user_mask && linkedMeta.user_mask->relative_to_layer);
        assert(linkedMeta.user_mask->bounds.top == 0 && linkedMeta.user_mask->bounds.left == 0 &&
               linkedMeta.user_mask->bounds.bottom == 12 && linkedMeta.user_mask->bounds.right == 12);
        // Verify independent mask stayed at original absolute doc coords
        const auto indepMeta = reopened.layerMetadata(3);
        assert(indepMeta.user_mask && !indepMeta.user_mask->relative_to_layer);
        assert(indepMeta.user_mask->bounds.top == 3 && indepMeta.user_mask->bounds.left == 3 &&
               indepMeta.user_mask->bounds.bottom == 9 && indepMeta.user_mask->bounds.right == 9);
        // Verify Curves mask updated & curv block survived
        const auto curvMeta = reopened.layerMetadata(4);
        assert(curvMeta.user_mask && curvMeta.user_mask->bounds.top == 4 && curvMeta.user_mask->bounds.left == 5 &&
               curvMeta.user_mask->bounds.bottom == 14 && curvMeta.user_mask->bounds.right == 15);
        assert(curvMeta.curves.valid);
        // Verify unknown block bytes + non-zero padding preserved byte-for-byte
        const auto& baseBlocks = reopened.layerAdditionalBlocks(0);
        const auto zIt = std::find_if(baseBlocks.begin(), baseBlocks.end(), [](const auto& b) { return b.key == "zzzz"; });
        assert(zIt != baseBlocks.end() && (zIt->data == std::vector<uint8_t>{0x11, 0x22, 0x33}) &&
               (zIt->padding == std::vector<uint8_t>{0xa5}));
        // Verify reopened merged composite matches rendered full-res pixels identically
        std::string mergedNote;
        const auto reopenedMerged = reopened.mergedCompositePreview(0, mergedNote);
        assert(reopenedMerged && reopenedMerged->rgb == hiddenComposite->rgb);
        const auto reopenedShownMerged = reopenedShown.mergedCompositePreview(0, mergedNote);
        assert(reopenedShownMerged && reopenedShownMerged->rgb == fullComposite->rgb);
    }

    // 2. Tier 2: Complex fx (enabled oglw/dsdw/bevl/DrSh) -> preview/export only, canSavePSD=false;
    //    supported Color Overlay (sofi) -> canSavePSD=true.
    {
        auto makeLrFx = [](const char* key, uint32_t size, size_t enabledOff, uint8_t enabled) {
            std::vector<uint8_t> d;
            a16(d, 0); a16(d, 2);
            str(d, "8BIMcmnS"); a32(d, 7); a32(d, 0); d.push_back(1); d.push_back(0); d.push_back(0);
            str(d, "8BIM"); str(d, key); a32(d, size);
            std::vector<uint8_t> body(size, 0);
            body[enabledOff] = enabled;
            d.insert(d.end(), body.begin(), body.end());
            return d;
        };
        auto makeSofi = []() {
            std::vector<uint8_t> d;
            a16(d, 0); a16(d, 2);
            str(d, "8BIMcmnS"); a32(d, 7); a32(d, 0); d.push_back(1); d.push_back(0); d.push_back(0);
            str(d, "8BIMsofi"); a32(d, 34);
            a32(d, 2); str(d, "8BIMnorm");
            a16(d, 0);
            std::vector<uint8_t> rest(20, 0);
            rest[8] = 255; rest[9] = 1; // opacity=255, enabled=1
            d.insert(d.end(), rest.begin(), rest.end());
            return d;
        };
        std::vector<uint8_t> fxExtra, sofiExtra;
        block(fxExtra, "lrFX", makeLrFx("oglw", 32, 30, 1));
        block(sofiExtra, "lrFX", makeSofi());

        const auto fxPath = tmpDir / "tier2_fx.psd";
        write(fxPath, makePlainRasterPsd(false, false, 0, false, fxExtra));
        const auto fxDoc = psdtext::Document::load(fxPath);
        assert(fxDoc.hasComplexLayerEffects(0));
        const auto fxMove = fxDoc.operationCapability(0, Operation::MoveContainer);
        assert(fxMove.canPreview && fxMove.canCommitEdit && !fxMove.canSavePSD && fxMove.canExportFlattened);
        assert(!fxMove.saveReason.empty());
        const auto fxRename = fxDoc.operationCapability(0, Operation::Rename);
        assert(fxRename.canCommitEdit && fxRename.canSavePSD);

        const auto sofiPath = tmpDir / "tier1_sofi.psd";
        write(sofiPath, makePlainRasterPsd(false, false, 0, false, sofiExtra));
        const auto sofiDoc = psdtext::Document::load(sofiPath);
        assert(!sofiDoc.hasComplexLayerEffects(0));
        const auto sofiMove = sofiDoc.operationCapability(0, Operation::MoveContainer);
        assert(sofiMove.canPreview && sofiMove.canCommitEdit && sofiMove.canSavePSD && sofiMove.canExportFlattened);

        // Complex fx on a text layer
        std::vector<uint8_t> tysh = makeTySh(u"FX", u"ArialMT", 0, true);
        tysh[1] = 1;
        auto fxTextRec = makeRasterLayerRecord("FXText", tysh, 4, 4);
        // Append lrFX block before end of extra field — simpler: build directly
        std::vector<uint8_t> fxTextExtra;
        block(fxTextExtra, "TySh", tysh);
        block(fxTextExtra, "lrFX", makeLrFx("bevl", 58, 55, 1));
        const auto tRec = buildLayerRecord("FXText", 0, 0, 4, 4,
            {{int16_t{-1}, rawChan(4, 4, 255)}, {int16_t{0}, rawChan(4, 4, 0)}, {int16_t{1}, rawChan(4, 4, 0)}, {int16_t{2}, rawChan(4, 4, 0)}},
            "norm", 255, 0, {}, fxTextExtra);
        const auto fxTextPath = tmpDir / "tier2_fx_text.psd";
        write(fxTextPath, assemblePsd(16, 16, 8, 3, 1, {tRec},
            {rawChan(4, 4, 255), rawChan(4, 4, 0), rawChan(4, 4, 0), rawChan(4, 4, 0)}));
        const auto fxTextDoc = psdtext::Document::load(fxTextPath);
        const auto fxTextCap = fxTextDoc.operationCapability(0, Operation::EditText);
        assert(fxTextCap.canPreview && fxTextCap.canCommitEdit && !fxTextCap.canSavePSD && fxTextCap.canExportFlattened);
        assert(!fxTextCap.saveReason.empty());
        assert(fxTextDoc.operationCapability(0, Operation::Rename).canSavePSD);
    }

    // 3. Tier 2: 16-bit RGB text & raster -> preview/export only, canSavePSD=false; saveAs with composite throws.
    {
        auto tysh16 = makeTySh(u"Hello16", u"ArialMT", 0, true);
        tysh16[1] = 1;
        std::vector<uint8_t> t16Extra;
        block(t16Extra, "TySh", tysh16);
        auto raw16 = [](uint32_t w, uint32_t h, uint8_t v) {
            std::vector<uint8_t> d;
            a16(d, 0);
            for (uint32_t i = 0; i < w * h; ++i) { d.push_back(v); d.push_back(v); }
            return d;
        };
        const auto t16Rec = buildLayerRecord("Text16", 0, 0, 4, 4,
            {{int16_t{-1}, raw16(4, 4, 255)}, {int16_t{0}, raw16(4, 4, 128)}, {int16_t{1}, raw16(4, 4, 128)}, {int16_t{2}, raw16(4, 4, 128)}},
            "norm", 255, 0, {}, t16Extra);
        const auto p16 = tmpDir / "tier2_16bit.psd";
        write(p16, assemblePsd(16, 16, 16, 3, 1, {t16Rec},
            {raw16(4, 4, 255), raw16(4, 4, 128), raw16(4, 4, 128), raw16(4, 4, 128)}));
        auto d16 = psdtext::Document::load(p16);
        const auto cap16 = d16.operationCapability(0, Operation::EditText);
        assert(cap16.canPreview && cap16.canCommitEdit && !cap16.canSavePSD && cap16.canExportFlattened);
        assert(!cap16.saveReason.empty());
        assert(d16.operationCapability(0, Operation::Rename).canSavePSD);
        psdtext::RgbRaster dummy{d16.width(), d16.height(), std::vector<uint8_t>(static_cast<size_t>(d16.width()) * d16.height() * 3u, 0)};
        bool threw = false;
        try { d16.saveAs(tmpDir / "tier2_16bit_out.psd", okEncoder, true, &dummy); }
        catch (const std::exception&) { threw = true; }
        assert(threw && !std::filesystem::exists(tmpDir / "tier2_16bit_out.psd"));
    }

    // 4. Tier 2: Negative layer count (merged transparency) -> preview/export only, canSavePSD=false.
    {
        const auto pNeg = tmpDir / "tier2_neg.psd";
        auto bytes = makePlainRasterPsd();
        bytes[42] = 0xff; bytes[43] = 0xff; // layer count = -1
        write(pNeg, bytes);
        auto dNeg = psdtext::Document::load(pNeg);
        assert(dNeg.hasNegativeLayerCount() && !dNeg.supportsCompositeRefresh());
        const auto negCap = dNeg.operationCapability(0, Operation::MoveContainer);
        assert(negCap.canPreview && negCap.canCommitEdit && !negCap.canSavePSD && negCap.canExportFlattened);
        assert(!negCap.saveReason.empty());
        assert(dNeg.operationCapability(0, Operation::Rename).canSavePSD);
        psdtext::RgbRaster dummy{dNeg.width(), dNeg.height(), std::vector<uint8_t>(static_cast<size_t>(dNeg.width()) * dNeg.height() * 3u, 0)};
        bool threw = false;
        try { dNeg.saveAs(tmpDir / "tier2_neg_out.psd", okEncoder, true, &dummy); }
        catch (const std::exception&) { threw = true; }
        assert(threw && !std::filesystem::exists(tmpDir / "tier2_neg_out.psd"));
    }

    // 5. Tier 3: Non-RGB modes (CMYK=4, Lab=9, Indexed=2) -> visual edits denied, unlocked Rename allowed.
    for (uint16_t mode : {uint16_t{4}, uint16_t{9}, uint16_t{2}}) {
        const auto pMode = tmpDir / ("tier3_mode_" + std::to_string(mode) + ".psd");
        const auto rec = buildLayerRecord("ModeLayer", 0, 0, 4, 4,
            {{int16_t{-1}, rawChan(4, 4, 255)}, {int16_t{0}, rawChan(4, 4, 10)}, {int16_t{1}, rawChan(4, 4, 20)}, {int16_t{2}, rawChan(4, 4, 30)}},
            "norm", 255, 0, {}, {});
        write(pMode, assemblePsd(4, 4, 8, mode, 1, {rec},
            {rawChan(4, 4, 255), rawChan(4, 4, 10), rawChan(4, 4, 20), rawChan(4, 4, 30)}));
        auto dMode = psdtext::Document::load(pMode);
        const auto move = dMode.operationCapability(0, Operation::MoveContainer);
        assert(!move.canPreview && !move.canCommitEdit && !move.canSavePSD && !move.canExportFlattened);
        assert(!move.commitReason.empty());
        const auto ren = dMode.operationCapability(0, Operation::Rename);
        assert(ren.canCommitEdit && ren.canSavePSD && !ren.canExportFlattened);
        dMode.setImageLayerName(0, "ModeRenamed");
        const auto outMode = tmpDir / ("tier3_mode_" + std::to_string(mode) + "_out.psd");
        dMode.saveAs(outMode, {}, true);
        const auto reopenedMode = psdtext::Document::load(outMode);
        assert(reopenedMode.colorMode() == mode && reopenedMode.imageLayer(0).name_utf8 == "ModeRenamed");
    }

    // 6. Tier 3: Locks (full=0x80000000, position=4, content=2, transparency=1).
    {
        auto loadLock = [&](uint32_t lockFlags, const char* name) {
            const auto p = tmpDir / (std::string("tier3_lock_") + name + ".psd");
            write(p, makePlainRasterPsd(false, false, lockFlags));
            return psdtext::Document::load(p);
        };
        const auto full = loadLock(0x80000000u, "full");
        assert(!full.operationCapability(0, Operation::Rename).canCommitEdit);
        assert(!full.operationCapability(0, Operation::MoveContainer).canCommitEdit);
        assert(!full.operationCapability(0, Operation::ReplaceSource).canCommitEdit);

        const auto pos = loadLock(4u, "pos");
        assert(pos.operationCapability(0, Operation::Rename).canSavePSD);
        assert(!pos.operationCapability(0, Operation::MoveContainer).canCommitEdit);

        const auto content = loadLock(2u, "content");
        assert(content.operationCapability(0, Operation::Rename).canSavePSD);
        assert(!content.operationCapability(0, Operation::ReplaceSource).canCommitEdit);
        assert(!content.operationCapability(0, Operation::TransformContent).canCommitEdit);

        // Transparency lock on text layer
        std::vector<uint8_t> tysh = makeTySh(u"Lk", u"ArialMT", 0, true);
        tysh[1] = 1;
        std::vector<uint8_t> lkExtra;
        block(lkExtra, "TySh", tysh);
        block(lkExtra, "lspf", {0, 0, 0, 1}); // transparency lock
        const auto tRec = buildLayerRecord("LockText", 0, 0, 4, 4,
            {{int16_t{-1}, rawChan(4, 4, 255)}, {int16_t{0}, rawChan(4, 4, 0)}, {int16_t{1}, rawChan(4, 4, 0)}, {int16_t{2}, rawChan(4, 4, 0)}},
            "norm", 255, 0, {}, lkExtra);
        const auto pTxt = tmpDir / "tier3_lock_trans_text.psd";
        write(pTxt, assemblePsd(16, 16, 8, 3, 1, {tRec},
            {rawChan(4, 4, 255), rawChan(4, 4, 0), rawChan(4, 4, 0), rawChan(4, 4, 0)}));
        const auto dTxt = psdtext::Document::load(pTxt);
        assert(dTxt.operationCapability(0, Operation::Rename).canSavePSD);
        assert(!dTxt.operationCapability(0, Operation::EditText).canCommitEdit);
    }

    // 7. Tier 3: Vector shape layer (SoCo + vmsk + vogk) -> visual reshape refused, Rename allowed.
    {
        const auto pShape = tmpDir / "tier3_shape.psd";
        write(pShape, makePlainRasterPsd(false, false, 0, true));
        const auto dShape = psdtext::Document::load(pShape);
        const auto mv = dShape.operationCapability(0, Operation::MoveContainer);
        assert(!mv.canCommitEdit && !mv.canSavePSD && !mv.commitReason.empty());
        assert(dShape.operationCapability(0, Operation::Rename).canSavePSD);
    }

    // 8. Tier 3: Missing font text rasterization save refusal via textSaveCapability.
    {
        const auto pFont = tmpDir / "tier3_missing_font.psd";
        write(pFont, makeTextTranslationPsd());
        const auto dFont = psdtext::Document::load(pFont);
        const auto cap = dFont.textSaveCapability(1, false, "MissingFontPS");
        assert(!cap.canSavePSD && cap.saveReason.find("MissingFontPS") != std::string::npos);
        assert(dFont.operationCapability(1, Operation::Rename).canSavePSD);
    }
    std::cout << "S5-1 writeback matrix & full-res round-trip OK\n";
}


void TestS5_2BoundarySampleSuite() {
    using namespace qiewer::psdedit;
    using Operation = psdtext::LayerOperation;
    const auto tmpDir = std::filesystem::temp_directory_path() / "qiewer_s5_2_boundary";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir);
    struct DirGuard {
        std::filesystem::path p;
        ~DirGuard() { std::error_code e; std::filesystem::remove_all(p, e); }
    } guard{tmpDir};

    auto a64 = [](std::vector<uint8_t>& o, uint64_t v) {
        for (int i = 7; i >= 0; --i) o.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xffu));
    };
    const psdtext::JpegEncoder okEncoder = [](const std::vector<uint8_t>&, uint32_t, uint32_t) {
        return std::vector<uint8_t>{0xff, 0xd8, 0xff, 0xd9};
    };
    auto rawChan = [](uint32_t w, uint32_t h, uint8_t val) {
        std::vector<uint8_t> d;
        a16(d, 0);
        d.insert(d.end(), static_cast<size_t>(w) * h, val);
        return d;
    };
    auto makeMaskPayload = [](int32_t t, int32_t l, int32_t b, int32_t r, uint8_t defVal, uint8_t flags) {
        std::vector<uint8_t> m;
        a32(m, static_cast<uint32_t>(t));
        a32(m, static_cast<uint32_t>(l));
        a32(m, static_cast<uint32_t>(b));
        a32(m, static_cast<uint32_t>(r));
        m.push_back(defVal);
        m.push_back(flags);
        a16(m, 0);
        return m;
    };
    auto buildRec = [&](uint16_t version, const char* name, int32_t top, int32_t left, int32_t bottom, int32_t right,
                        const std::vector<std::pair<int16_t, std::vector<uint8_t>>>& channels,
                        const char* blend4, uint8_t opacity, uint8_t clipping,
                        const std::vector<uint8_t>& maskPayload,
                        const std::vector<uint8_t>& extraBlocks) {
        std::vector<uint8_t> rec;
        a32(rec, static_cast<uint32_t>(top));
        a32(rec, static_cast<uint32_t>(left));
        a32(rec, static_cast<uint32_t>(bottom));
        a32(rec, static_cast<uint32_t>(right));
        a16(rec, static_cast<uint16_t>(channels.size()));
        for (const auto& [cid, cdata] : channels) {
            a16(rec, static_cast<uint16_t>(cid));
            if (version == 2) a64(rec, static_cast<uint64_t>(cdata.size()));
            else a32(rec, static_cast<uint32_t>(cdata.size()));
        }
        str(rec, "8BIM");
        rec.insert(rec.end(), blend4, blend4 + 4);
        rec.push_back(opacity);
        rec.push_back(clipping);
        rec.push_back(0);
        rec.push_back(0);
        std::vector<uint8_t> extra;
        a32(extra, static_cast<uint32_t>(maskPayload.size()));
        extra.insert(extra.end(), maskPayload.begin(), maskPayload.end());
        a32(extra, 0);
        extra.push_back(static_cast<uint8_t>(std::strlen(name)));
        str(extra, name);
        while (extra.size() % 4u) extra.push_back(0);
        extra.insert(extra.end(), extraBlocks.begin(), extraBlocks.end());
        a32(rec, static_cast<uint32_t>(extra.size()));
        rec.insert(rec.end(), extra.begin(), extra.end());
        return rec;
    };
    auto assemble = [&](uint16_t version, uint16_t width, uint16_t height, int16_t layerCountSigned,
                        const std::vector<std::vector<uint8_t>>& records,
                        const std::vector<std::vector<uint8_t>>& allChannelData) {
        std::vector<uint8_t> li;
        a16(li, static_cast<uint16_t>(layerCountSigned));
        for (const auto& rec : records) li.insert(li.end(), rec.begin(), rec.end());
        for (const auto& ch : allChannelData) li.insert(li.end(), ch.begin(), ch.end());
        if (li.size() & 1u) li.push_back(0);
        std::vector<uint8_t> lm;
        if (version == 2) a64(lm, static_cast<uint64_t>(li.size()));
        else a32(lm, static_cast<uint32_t>(li.size()));
        lm.insert(lm.end(), li.begin(), li.end());
        a32(lm, 0);
        std::vector<uint8_t> file;
        str(file, "8BPS");
        a16(file, version);
        file.insert(file.end(), 6, 0);
        a16(file, 3);
        a32(file, height);
        a32(file, width);
        a16(file, 8);
        a16(file, 3);
        a32(file, 0);
        a32(file, 0);
        if (version == 2) a64(file, static_cast<uint64_t>(lm.size()));
        else a32(file, static_cast<uint32_t>(lm.size()));
        file.insert(file.end(), lm.begin(), lm.end());
        a16(file, 0);
        file.insert(file.end(), static_cast<size_t>(width) * height * 3u, 128);
        return file;
    };

    // 1. Synthetic RGB8 PSB (version == 2) load -> move -> full-res render -> saveAs -> reopen.
    {
        constexpr uint16_t w = 24, h = 24;
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> bgCh{
            {int16_t{-1}, rawChan(w, h, 255)}, {int16_t{0}, rawChan(w, h, 20)},
            {int16_t{1}, rawChan(w, h, 40)}, {int16_t{2}, rawChan(w, h, 60)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> fgCh{
            {int16_t{-1}, rawChan(8, 8, 255)}, {int16_t{0}, rawChan(8, 8, 220)},
            {int16_t{1}, rawChan(8, 8, 30)}, {int16_t{2}, rawChan(8, 8, 40)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(2, "BG", 0, 0, h, w, bgCh, "norm", 255, 0, {}, {}),
            buildRec(2, "FG", 2, 2, 10, 10, fgCh, "norm", 255, 0, {}, {})};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& [cid, d] : bgCh) { (void)cid; chans.push_back(d); }
        for (const auto& [cid, d] : fgCh) { (void)cid; chans.push_back(d); }

        const auto psbIn = tmpDir / "rgb8_boundary.psb";
        const auto psbOut = tmpDir / "rgb8_boundary_out.psb";
        write(psbIn, assemble(2, w, h, 2, recs, chans));

        auto doc = psdtext::Document::load(psbIn);
        assert(doc.version() == 2 && doc.width() == w && doc.height() == h);
        const auto fgIdx = *doc.layerRecordInfo(1).image_index;
        doc.setImageLayerBounds(fgIdx, 8, 10, 16, 18);

        auto shared = std::make_shared<const psdtext::Document>(doc);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(shared, {}, {}, {}, {}, reason);
        assert(scene);
        const auto full = RenderViewportSceneFullResolution(scene, reason, false, true);
        assert(full && full->width == w && full->height == h);
        assert(full->rgb[(10 * w + 12) * 3 + 0] >= 218);
        assert(full->rgb[(4 * w + 4) * 3 + 2] >= 58);

        const auto report = doc.saveAs(psbOut, okEncoder, true, &*full, nullptr, true);
        assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
        const auto reopened = psdtext::Document::load(psbOut);
        assert(reopened.version() == 2);
        std::string mNote;
        const auto merged = reopened.mergedCompositePreview(0, mNote);
        assert(merged && merged->rgb == full->rgb);
    }

    // 2. Negative coordinates & off-canvas pixels retained across move + saveAs + reopen.
    {
        constexpr uint16_t w = 16, h = 16;
        std::vector<uint8_t> rOff(16 * 16, 200), gOff(16 * 16, 20), bOff(16 * 16, 20), aOff(16 * 16, 255);
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                rOff[y * 16 + x] = 0; gOff[y * 16 + x] = 255; bOff[y * 16 + x] = 0;
            }
        }
        auto rawPlane = [](const std::vector<uint8_t>& p) {
            std::vector<uint8_t> d; a16(d, 0); d.insert(d.end(), p.begin(), p.end()); return d;
        };
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> bgCh{
            {int16_t{-1}, rawChan(w, h, 255)}, {int16_t{0}, rawChan(w, h, 10)},
            {int16_t{1}, rawChan(w, h, 20)}, {int16_t{2}, rawChan(w, h, 210)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> offCh{
            {int16_t{-1}, rawPlane(aOff)}, {int16_t{0}, rawPlane(rOff)},
            {int16_t{1}, rawPlane(gOff)}, {int16_t{2}, rawPlane(bOff)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(1, "BG", 0, 0, h, w, bgCh, "norm", 255, 0, {}, {}),
            buildRec(1, "OffCanvas", -4, -4, 12, 12, offCh, "norm", 255, 0, {}, {})};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& [cid, d] : bgCh) { (void)cid; chans.push_back(d); }
        for (const auto& [cid, d] : offCh) { (void)cid; chans.push_back(d); }

        const auto inPath = tmpDir / "neg_coords.psd";
        const auto outPath = tmpDir / "neg_coords_out.psd";
        write(inPath, assemble(1, w, h, 2, recs, chans));

        auto doc = psdtext::Document::load(inPath);
        const auto idx = *doc.layerRecordInfo(1).image_index;
        doc.setImageLayerBounds(idx, 2, 2, 18, 18);
        auto shared = std::make_shared<const psdtext::Document>(doc);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(shared, {}, {}, {}, {}, reason);
        assert(scene);
        const auto full = RenderViewportSceneFullResolution(scene, reason, false, true);
        assert(full);
        assert(full->rgb[(3 * w + 3) * 3 + 1] >= 250);
        assert(full->rgb[(0 * w + 0) * 3 + 2] >= 205);

        doc.saveAs(outPath, okEncoder, true, &*full, nullptr, true);
        const auto reopened = psdtext::Document::load(outPath);
        const auto b = reopened.layerRecordInfo(1).bounds;
        assert(b.left == 2 && b.top == 2 && b.right == 18 && b.bottom == 18);
        auto reopenedRaster = reopened.imageLayerRawRaster(*reopened.layerRecordInfo(1).image_index);
        assert(reopenedRaster && reopenedRaster->width == 16 && reopenedRaster->height == 16);
        assert(reopenedRaster->rgba[1] == 255);
    }

    // 3. Multi-level clipping chain (Base + Clip1 + Clip2)
    {
        constexpr uint16_t w = 20, h = 20;
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> baseCh{
            {int16_t{-1}, rawChan(8, 8, 255)}, {int16_t{0}, rawChan(8, 8, 200)},
            {int16_t{1}, rawChan(8, 8, 200)}, {int16_t{2}, rawChan(8, 8, 200)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> c1Ch{
            {int16_t{-1}, rawChan(16, 16, 255)}, {int16_t{0}, rawChan(16, 16, 255)},
            {int16_t{1}, rawChan(16, 16, 0)}, {int16_t{2}, rawChan(16, 16, 0)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> c2Ch{
            {int16_t{-1}, rawChan(16, 16, 255)}, {int16_t{0}, rawChan(16, 16, 0)},
            {int16_t{1}, rawChan(16, 16, 0)}, {int16_t{2}, rawChan(16, 16, 255)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(1, "Base", 6, 6, 14, 14, baseCh, "norm", 255, 0, {}, {}),
            buildRec(1, "Clip1", 0, 0, 16, 16, c1Ch, "norm", 255, 1, {}, {}),
            buildRec(1, "Clip2", 2, 2, 18, 18, c2Ch, "norm", 128, 1, {}, {})};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& list : {baseCh, c1Ch, c2Ch})
            for (const auto& [cid, d] : list) { (void)cid; chans.push_back(d); }

        const auto p = tmpDir / "multiclip.psd";
        write(p, assemble(1, w, h, 3, recs, chans));
        auto doc = psdtext::Document::load(p);
        assert(doc.layerRecordInfo(1).clipping_base_index == 0u);
        assert(doc.layerRecordInfo(2).clipping_base_index == 0u);
        assert((doc.operationTargets(0, Operation::MoveLinked) == std::vector<std::size_t>{0, 1, 2}));
        const auto c2Idx = *doc.layerRecordInfo(2).image_index;
        doc.setImageLayerBounds(c2Idx, 4, 4, 20, 20);
        assert(doc.layerRecordInfo(0).bounds.left == 6 && doc.layerRecordInfo(1).bounds.left == 0);
        auto shared = std::make_shared<const psdtext::Document>(doc);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(shared, {}, {}, {}, {}, reason);
        assert(scene);
        const auto full = RenderViewportSceneFullResolution(scene, reason, false, false);
        assert(full);
        assert(full->alpha[1 * w + 1] == 0u);
        assert(full->alpha[10 * w + 10] == 255u);
        assert(full->rgb[(10 * w + 10) * 3 + 0] > 100 && full->rgb[(10 * w + 10) * 3 + 2] > 100);
    }

    // 4. Mask out-of-bounds default 0 vs 255 across GPU composite and save/reopen.
    for (uint8_t defVal : {uint8_t{0}, uint8_t{255}}) {
        constexpr uint16_t w = 16, h = 16;
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> ch{
            {int16_t{-1}, rawChan(w, h, 255)}, {int16_t{0}, rawChan(w, h, 240)},
            {int16_t{1}, rawChan(w, h, 20)}, {int16_t{2}, rawChan(w, h, 20)},
            {int16_t{-2}, rawChan(6, 6, 128)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(1, "MaskLayer", 0, 0, h, w, ch, "norm", 255, 0, makeMaskPayload(5, 5, 11, 11, defVal, 0), {})};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& [cid, d] : ch) { (void)cid; chans.push_back(d); }
        const auto inPath = tmpDir / ("mask_def_" + std::to_string(defVal) + ".psd");
        const auto outPath = tmpDir / ("mask_def_" + std::to_string(defVal) + "_out.psd");
        write(inPath, assemble(1, w, h, 1, recs, chans));
        auto doc = psdtext::Document::load(inPath);
        auto shared = std::make_shared<const psdtext::Document>(doc);
        ViewportResources resources;
        std::string reason;
        const auto scene = resources.Prepare(shared, {}, {}, {}, {}, reason);
        assert(scene);
        const auto full = RenderViewportSceneFullResolution(scene, reason, false, false);
        assert(full);
        assert(full->alpha[1 * w + 1] == defVal);
        const auto fullOpaque = RenderViewportSceneFullResolution(scene, reason, false, true);
        assert(fullOpaque);
        doc.saveAs(outPath, okEncoder, true, &*fullOpaque, nullptr, true);
        const auto reopened = psdtext::Document::load(outPath);
        const auto meta = reopened.layerMetadata(0);
        assert(meta.user_mask && meta.user_mask->default_value == defVal);
    }

    // 5. Pass-Through ('pass') vs Isolated ('norm') group with Curves adjustment layer.
    auto makeGroupCurvesPsd = [&](const char* groupBlend) {
        constexpr uint16_t w = 16, h = 16;
        std::vector<uint8_t> endBlock, openBlock, curvBlock, curvData;
        std::vector<uint8_t> endLsct; a32(endLsct, 3);
        std::vector<uint8_t> openLsct; a32(openLsct, 1); str(openLsct, "8BIM"); str(openLsct, groupBlend);
        block(endBlock, "lsct", endLsct, 4);
        block(openBlock, "lsct", openLsct, 4);
        curvData.push_back(1); a16(curvData, 1); a32(curvData, 1);
        for (int i = 0; i < 256; ++i) curvData.push_back(static_cast<uint8_t>(std::min(255, i + 80)));
        block(curvBlock, "curv", curvData);

        std::vector<std::pair<int16_t, std::vector<uint8_t>>> bgCh{
            {int16_t{-1}, rawChan(w, h, 255)}, {int16_t{0}, rawChan(w, h, 100)},
            {int16_t{1}, rawChan(w, h, 100)}, {int16_t{2}, rawChan(w, h, 100)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> emptyCh{
            {int16_t{0}, rawChan(0, 0, 0)}, {int16_t{1}, rawChan(0, 0, 0)}, {int16_t{2}, rawChan(0, 0, 0)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(1, "BG", 0, 0, h, w, bgCh, "norm", 255, 0, {}, {}),
            buildRec(1, "</Layer group>", 0, 0, 0, 0, emptyCh, "norm", 255, 0, {}, endBlock),
            buildRec(1, "Curves", 0, 0, 0, 0, emptyCh, "norm", 255, 0, {}, curvBlock),
            buildRec(1, "Grp", 0, 0, 0, 0, emptyCh, groupBlend, 255, 0, {}, openBlock)};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& list : {bgCh, emptyCh, emptyCh, emptyCh})
            for (const auto& [cid, d] : list) { (void)cid; chans.push_back(d); }
        return assemble(1, w, h, 4, recs, chans);
    };
    {
        const auto pPass = tmpDir / "grp_pass.psd";
        const auto pIso = tmpDir / "grp_iso.psd";
        write(pPass, makeGroupCurvesPsd("pass"));
        write(pIso, makeGroupCurvesPsd("norm"));
        auto renderCenter = [](const std::filesystem::path& path) {
            auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(path));
            ViewportResources res; std::string reason;
            auto scene = res.Prepare(doc, {}, {}, {}, {}, reason);
            assert(scene);
            auto full = RenderViewportSceneFullResolution(scene, reason, false, true);
            assert(full);
            return full->rgb[(8 * 16 + 8) * 3 + 0];
        };
        const uint8_t passVal = renderCenter(pPass);
        const uint8_t isoVal = renderCenter(pIso);
        assert(passVal >= 175);
        assert(isoVal >= 98 && isoVal <= 102);
    }

    // 6. Empty layer import BELOW visible layers via full-res recomposition.
    {
        constexpr uint16_t w = 24, h = 24;
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> emptyCh{
            {int16_t{0}, rawChan(0, 0, 0)}, {int16_t{1}, rawChan(0, 0, 0)}, {int16_t{2}, rawChan(0, 0, 0)}};
        std::vector<std::pair<int16_t, std::vector<uint8_t>>> topCh{
            {int16_t{-1}, rawChan(10, 10, 255)}, {int16_t{0}, rawChan(10, 10, 255)},
            {int16_t{1}, rawChan(10, 10, 0)}, {int16_t{2}, rawChan(10, 10, 0)}};
        std::vector<std::vector<uint8_t>> recs{
            buildRec(1, "EmptyBelow", 0, 0, 0, 0, emptyCh, "norm", 255, 0, {}, {}),
            buildRec(1, "TopRed", 6, 6, 16, 16, topCh, "norm", 255, 0, {}, {})};
        std::vector<std::vector<uint8_t>> chans;
        for (const auto& list : {emptyCh, topCh})
            for (const auto& [cid, d] : list) { (void)cid; chans.push_back(d); }

        const auto inPath = tmpDir / "empty_below.psd";
        const auto outPath = tmpDir / "empty_below_out.psd";
        write(inPath, assemble(1, w, h, 2, recs, chans));

        auto doc = psdtext::Document::load(inPath);
        const auto cap = doc.operationCapability(0, Operation::ImportContent);
        assert(cap.canPreview && cap.canCommitEdit && cap.canSavePSD && cap.canExportFlattened);
        const auto origId = doc.layerRecordInfo(0).stable_id;
        const auto emptyIdx = *doc.layerRecordInfo(0).image_index;
        psdtext::ImageRaster green{16, 16, std::vector<uint8_t>(16 * 16 * 4u, 0)};
        for (size_t i = 0; i < 16 * 16; ++i) {
            green.rgba[i * 4 + 1] = 240;
            green.rgba[i * 4 + 3] = 255;
        }
        doc.setImageLayerBounds(emptyIdx, 2, 2, 18, 18);
        doc.setImageRaster(emptyIdx, green);
        auto shared = std::make_shared<const psdtext::Document>(doc);
        ViewportResources res; std::string reason;
        auto scene = res.Prepare(shared, {}, {}, {}, {}, reason);
        assert(scene);
        auto full = RenderViewportSceneFullResolution(scene, reason, false, true);
        assert(full);
        assert(full->rgb[(10 * w + 10) * 3 + 0] >= 250 && full->rgb[(10 * w + 10) * 3 + 1] <= 5);
        assert(full->rgb[(3 * w + 3) * 3 + 1] >= 235 && full->rgb[(3 * w + 3) * 3 + 0] <= 5);

        doc.saveAs(outPath, okEncoder, true, &*full, nullptr, true);
        const auto reopened = psdtext::Document::load(outPath);
        assert(reopened.layerRecordInfo(0).kind == psdtext::LayerKind::Raster);
        assert(reopened.layerRecordInfo(0).stable_id == origId);
    }

    // 7. 50 consecutive viewport operations resource leak check.
    {
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 64; scene->height = 64;
        auto makeSolidLayer = [](size_t recIdx, int32_t l, int32_t t, int32_t r, int32_t b, std::array<uint8_t, 4> c) {
            const uint32_t lw = static_cast<uint32_t>(r - l), lh = static_cast<uint32_t>(b - t);
            std::vector<uint8_t> rgba(static_cast<size_t>(lw) * lh * 4u);
            for (size_t i = 0; i < static_cast<size_t>(lw) * lh; ++i) {
                rgba[i * 4 + 0] = c[0]; rgba[i * 4 + 1] = c[1]; rgba[i * 4 + 2] = c[2]; rgba[i * 4 + 3] = c[3];
            }
            ViewportLayer layer;
            layer.recordIndex = recIdx;
            layer.bounds = {t, l, b, r};
            layer.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels({lw, lh, std::move(rgba)}));
            return layer;
        };
        scene->layers.push_back(makeSolidLayer(0, 0, 0, 64, 64, {40, 80, 160, 255}));
        scene->layers.push_back(makeSolidLayer(1, 4, 4, 24, 24, {220, 90, 40, 255}));
        ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {64, 64});
        const D2D1_RECT_F rect{0, 0, 64, 64};
        const DWORD gdiStart = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD userStart = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        size_t baseUploaded = 0, baseSurfaces = 0;
        for (int i = 0; i < 50; ++i) {
            auto moved = TranslateViewportLayer(scene, 1, (i % 10), (i % 5));
            device.Draw(moved, rect, true);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
            const auto stats = device.compositor.CacheStats();
            if (i == 5) {
                baseUploaded = stats.uploadedBytes;
                baseSurfaces = stats.retainedSurfaceBytes;
            } else if (i > 5) {
                assert(stats.uploadedBytes <= baseUploaded);
                assert(stats.retainedSurfaceBytes <= baseSurfaces + 65536u);
            }
#endif
        }
        (void)baseUploaded; (void)baseSurfaces;
        device.compositor.Reset();
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        assert(device.compositor.CacheStats().uploadedBytes == 0);
        assert(device.compositor.CacheStats().retainedSurfaceBytes == 0);
#endif
        const DWORD gdiEnd = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD userEnd = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        assert(gdiEnd <= gdiStart + 4u);
        assert(userEnd <= userStart + 4u);
    }

    std::cout << "S5-2 boundary sample suite & 50-op leak check OK\n";
}

void TestS4ViewportAndComplexLayers() {
    using namespace qiewer::psdedit;
    // 1. Real Alpha hit-test, transparent text gap drag, and no selection penetration.
    {
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 20;
        scene->height = 20;
        ViewportLayer bg;
        bg.recordIndex = 0;
        bg.bounds = {0, 0, 20, 20};
        bg.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {20, 40, 60, 255}}));

        // Text layer with a transparent gap in the center.
        psdtext::ImageRaster glyph{4, 4, std::vector<uint8_t>(4 * 4 * 4, 0)};
        glyph.rgba[0 + 3] = 255; // (0,0) opaque
        glyph.rgba[(3 * 4 + 3) * 4 + 3] = 255; // (3,3) opaque
        ViewportLayer text;
        text.recordIndex = 1;
        text.bounds = {4, 4, 8, 8};
        text.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(glyph));

        // Masked layer with default_value == 0 (transparent outside mask rect).
        ViewportLayer masked0;
        masked0.recordIndex = 2;
        masked0.bounds = {10, 10, 16, 16};
        masked0.pixels = bg.pixels;
        masked0.mask = std::make_shared<psdtext::AlphaMaskRaster>(
            psdtext::AlphaMaskRaster{12, 12, 14, 14, 0, std::vector<uint8_t>(4, 255)});
        masked0.maskLinked = true;

        // Masked layer with default_value == 255 (opaque outside mask rect).
        ViewportLayer masked255;
        masked255.recordIndex = 3;
        masked255.bounds = {10, 2, 16, 8};
        masked255.pixels = bg.pixels;
        masked255.mask = std::make_shared<psdtext::AlphaMaskRaster>(
            psdtext::AlphaMaskRaster{12, 4, 14, 6, 255, std::vector<uint8_t>(4, 0)});
        masked255.maskLinked = false;

        // Clipped layer over a transparent clipping base (must NOT penetrate/hit!).
        ViewportLayer clipBase;
        clipBase.recordIndex = 4;
        clipBase.bounds = {0, 12, 4, 16};
        clipBase.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {0, 0, 0, 0}}));
        ViewportLayer clipped;
        clipped.recordIndex = 5;
        clipped.clipped = true;
        clipped.bounds = {0, 12, 4, 16};
        clipped.pixels = bg.pixels;

        scene->layers = {bg, text, masked0, masked255, clipBase, clipped};

        // Unselected text gap falls through to background.
        assert(HitTestViewportScene(*scene, 5.5, 5.5) == 0u);
        // Selected text gap returns the text layer (allows dragging inside gaps).
        ViewportHitTestOptions selOpts{10, 1u};
        assert(HitTestViewportScene(*scene, 5.5, 5.5, selOpts) == 1u);
        // Opaque corner of text layer hits even when unselected.
        assert(HitTestViewportScene(*scene, 4.5, 4.5) == 1u);
        // Mask default_value == 0: inside mask hits masked0, outside falls through to bg.
        assert(HitTestViewportScene(*scene, 13.0, 13.0) == 2u);
        assert(HitTestViewportScene(*scene, 10.5, 10.5) == 0u);
        // Mask default_value == 255: inside hole falls through to bg, outside hits masked255.
        assert(HitTestViewportScene(*scene, 5.0, 13.0) == 0u);
        assert(HitTestViewportScene(*scene, 3.0, 11.0) == 3u);
        // Clipped layer over transparent base must not hit.
        assert(HitTestViewportScene(*scene, 13.0, 2.0) == 0u);

        // Linked mask shifts with layer translation; independent mask stays put.
        ViewportLayerUpdate moveLinked{2, 2, 0, std::nullopt, std::nullopt, std::nullopt, false};
        ViewportLayerUpdate moveUnlinked{3, 2, 0, std::nullopt, std::nullopt, std::nullopt, false};
        const std::array<ViewportLayerUpdate, 2> updates{moveLinked, moveUnlinked};
        const auto shifted = TransformViewportLayers(scene, updates);
        assert(shifted);
        assert(shifted->layers[2].maskBounds &&
               shifted->layers[2].maskBounds->left == 14.0f &&
               shifted->layers[2].maskBounds->right == 16.0f);
        assert(!shifted->layers[3].maskBounds);
    }

    // 2. Occluded selected text gap: upper opaque layer wins over selected text gap.
    {
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 10;
        scene->height = 10;
        ViewportLayer text;
        text.recordIndex = 1;
        text.bounds = {2, 2, 8, 8};
        text.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {255, 255, 255, 0}}));
        ViewportLayer upper;
        upper.recordIndex = 2;
        upper.bounds = {4, 4, 6, 6};
        upper.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {255, 0, 0, 255}}));
        scene->layers = {text, upper};
        assert(HitTestViewportScene(*scene, 5.0, 5.0, {10, 1u}) == 2u);
        assert(HitTestViewportScene(*scene, 3.0, 3.0, {10, 1u}) == 1u);
    }

    // 2b. Adobe-style text-box priority hit-testing and gap drill-through cycling.
    {
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 30;
        scene->height = 30;
        ViewportLayer bg;
        bg.recordIndex = 0;
        bg.bounds = {0, 0, 30, 30};
        bg.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {20, 40, 60, 255}}));

        // Lower transparent non-text overlay (must still fall through when unselected).
        ViewportLayer transparentImage;
        transparentImage.recordIndex = 1;
        transparentImage.bounds = {2, 2, 28, 28};
        transparentImage.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {255, 0, 0, 0}}));

        // Lower text layer ("SUBTITLE"): opaque at corner (0,0), transparent gap in center.
        psdtext::ImageRaster subGlyph{10, 10, std::vector<uint8_t>(10 * 10 * 4, 0)};
        subGlyph.rgba[0 + 3] = 255;
        ViewportLayer textBottom;
        textBottom.recordIndex = 2;
        textBottom.isText = true;
        textBottom.bounds = {5, 5, 15, 15};
        textBottom.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(subGlyph));

        // Upper text layer ("COATING"): opaque at (0,0) and (1,0), transparent gap at center.
        psdtext::ImageRaster topGlyph{10, 10, std::vector<uint8_t>(10 * 10 * 4, 0)};
        topGlyph.rgba[0 + 3] = 255;
        ViewportLayer textTop;
        textTop.recordIndex = 3;
        textTop.isText = true;
        textTop.bounds = {5, 5, 15, 15};
        textTop.pixels = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(topGlyph));

        // Clipped layer over textTop: must NOT hijack gap clicks where textTop alpha == 0.
        ViewportLayer clippedOverTop;
        clippedOverTop.recordIndex = 4;
        clippedOverTop.clipped = true;
        clippedOverTop.bounds = {5, 5, 15, 15};
        clippedOverTop.pixels = bg.pixels;

        // Masked-out text layer outside top/bottom overlap: masked gap must fall through to bg.
        ViewportLayer maskedText;
        maskedText.recordIndex = 5;
        maskedText.isText = true;
        maskedText.bounds = {20, 20, 26, 26};
        maskedText.pixels = textTop.pixels;
        maskedText.mask = std::make_shared<psdtext::AlphaMaskRaster>(
            psdtext::AlphaMaskRaster{20, 20, 22, 22, 0, std::vector<uint8_t>(4, 255)});

        scene->layers = {bg, transparentImage, textBottom, textTop, clippedOverTop, maskedText};

        bool isGap = false;
        ViewportHitTestOptions opts{};
        opts.outHitTextBoxGap = &isGap;

        // Click 1 in gap of unselected textTop -> hits textTop with isGap == true.
        assert(HitTestViewportScene(*scene, 10.5, 10.5, opts) == 3u && isGap);
        // Click on opaque glyph stroke of textTop -> hits clippedOverTop with isGap == false.
        assert(HitTestViewportScene(*scene, 5.5, 5.5, opts) == 4u && !isGap);
        // Click outside textTop/textBottom bounds (inside transparentImage) -> falls through to bg.
        assert(HitTestViewportScene(*scene, 3.5, 3.5, opts) == 0u && !isGap);
        // Click 2 skipping textTop -> hits textBottom's gap with isGap == true.
        const std::array<size_t, 1> skipTop{3u};
        opts.skipRecordIndices = skipTop;
        assert(HitTestViewportScene(*scene, 10.5, 10.5, opts) == 2u && isGap);
        // Click 3 skipping both textTop and textBottom -> skips transparentImage, hits bg.
        const std::array<size_t, 2> skipBoth{3u, 2u};
        opts.skipRecordIndices = skipBoth;
        assert(HitTestViewportScene(*scene, 10.5, 10.5, opts) == 0u && !isGap);
        // Masked-out text gap falls through to bg; inside mask hits maskedText gap.
        opts.skipRecordIndices = {};
        assert(HitTestViewportScene(*scene, 24.5, 24.5, opts) == 0u && !isGap);
        assert(HitTestViewportScene(*scene, 21.5, 21.5, opts) == 5u && isGap);
    }

    // 3. Curves + PassThrough/Isolated group opacity + Smart Object shared upload + Vector mask.
    {
        ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {4, 4});
        auto scene = std::make_shared<ViewportScene>();
        scene->width = 4;
        scene->height = 4;
        ViewportLayer base;
        base.bounds = {0, 0, 4, 4};
        {
            std::vector<uint8_t> baseRgba(4 * 4 * 4);
            for (size_t i = 0; i < 16; ++i) {
                baseRgba[i * 4 + 0] = 100;
                baseRgba[i * 4 + 1] = 100;
                baseRgba[i * 4 + 2] = 100;
                baseRgba[i * 4 + 3] = 255;
            }
            base.pixels = std::make_shared<ViewportPixels>(
                PremultiplyViewportPixels({4, 4, std::move(baseRgba)}));
        }
        base.recordIndex = 0;

        ViewportLayer curvesLayer;
        curvesLayer.recordIndex = 1;
        curvesLayer.kind = ViewportLayer::Kind::Curves;
        curvesLayer.clipped = false;
        auto curves = std::make_shared<psdtext::CurvesAdjustmentInfo>();
        curves->valid = true;
        curves->has_lut[0] = true;
        for (int i = 0; i < 256; ++i) curves->lut[0][i] = static_cast<uint8_t>(std::min(255, i * 2));
        curvesLayer.curves = curves;
        curvesLayer.mask = std::make_shared<psdtext::AlphaMaskRaster>(
            psdtext::AlphaMaskRaster{0, 0, 4, 2, 0, std::vector<uint8_t>(8, 255)});
        curvesLayer.maskLinked = false;

        // Shared Smart Object pixels with two independent placements.
        auto sharedPx = std::make_shared<ViewportPixels>(PremultiplyViewportPixels(
            psdtext::ImageRaster{1, 1, {255, 0, 0, 255}}));
        ViewportLayer so1;
        so1.recordIndex = 2;
        so1.bounds = {0, 0, 2, 2};
        so1.pixels = sharedPx;
        so1.placement = ViewportPlacement{{0, 0, 1, 1}, ViewportRect{0, 0, 2, 2}, 0.0f};
        ViewportLayer so2;
        so2.recordIndex = 3;
        so2.bounds = {2, 2, 4, 4};
        so2.pixels = sharedPx;
        so2.placement = ViewportPlacement{{2, 2, 4, 4}, std::nullopt, 0.0f};

        // Pass-through group with opacity 0.5.
        ViewportLayer ptGroup;
        ptGroup.recordIndex = 4;
        ptGroup.kind = ViewportLayer::Kind::PassThroughGroup;
        ptGroup.opacity = 0.5f;
        ptGroup.children = {so1, so2};

        scene->layers = {base, curvesLayer, ptGroup};
        device.Draw(scene, {0, 0, 4, 4}, true);
        const auto pixels = device.Read();
        // (0,0) has base(100) doubled by curves -> 200, then blended with red at 0.5 -> R≈228
        if (!(pixels[2] > 210 && pixels[0] < 120)) {
            std::cerr << "S4 curves+ptGroup (0,0) BGRA=" << int(pixels[0]) << "," << int(pixels[1])
                      << "," << int(pixels[2]) << "," << int(pixels[3])
                      << " (3,0)=" << int(pixels[12]) << "," << int(pixels[13])
                      << "," << int(pixels[14]) << "," << int(pixels[15]) << "\n";
        }
        assert(pixels[2] > 210 && pixels[0] < 120);
        // (3,0) is outside curves mask -> base(100) unchanged.
        assert(std::abs(static_cast<int>(pixels[3 * 4 + 2]) - 100) <= 2);

        // Moving the Curves adjustment layer shifts its mask even though unlinked!
        const auto movedCurves = TranslateViewportLayer(scene, 1, 2, 0);
        assert(movedCurves && movedCurves->layers[1].maskBounds &&
               movedCurves->layers[1].maskBounds->left == 2.0f);
        device.Draw(movedCurves, {0, 0, 4, 4}, true);
        const auto movedPixels = device.Read();
        // (3,0) is now inside the moved curves mask -> doubled to 200!
        assert(movedPixels[3 * 4 + 2] > 185);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        // Two Smart Object instances share a single uploaded bitmap.
        const auto beforeUploads = device.compositor.UploadCount();
        assert(beforeUploads <= 3); // sharedPx + curvesMask (+ possible mask rebuild)
#endif
    }

    // 4. Smart Object core operationTargets separation & Curves MoveContainer/MoveLinked.
    {
        const auto smartPath = std::filesystem::temp_directory_path() / "psd_s4_smart_targets.psd";
        write(smartPath, makeEmbeddedSmartObjectViewportPsd());
        const auto doc = psdtext::Document::load(smartPath);
        const auto replTargets = doc.operationTargets(0, psdtext::LayerOperation::ReplaceSource);
        const auto xformTargets = doc.operationTargets(0, psdtext::LayerOperation::TransformContent);
        assert(replTargets.size() == 3);
        assert(xformTargets.size() == 1 && xformTargets[0] == 0);
        std::filesystem::remove(smartPath);
    }

    // 5. Clipped Curves adjustment layer MoveContainer / MoveLinked capability.
    {
        const auto curvPath = std::filesystem::temp_directory_path() / "psd_s4_clipped_curves.psd";
        auto makeCurvesFixture = []() {
            constexpr int w = 16, h = 16;
            auto makeRec = [](const char* name, int32_t top, int32_t left, int32_t bottom, int32_t right,
                              uint8_t clipping, const std::vector<uint8_t>& extraBlocks) {
                std::vector<uint8_t> r;
                a32(r, static_cast<uint32_t>(top)); a32(r, static_cast<uint32_t>(left));
                a32(r, static_cast<uint32_t>(bottom)); a32(r, static_cast<uint32_t>(right));
                a16(r, 4);
                const uint32_t clen = static_cast<uint32_t>((right - left) * (bottom - top)) + 2u;
                for (int16_t id : {int16_t{-1}, int16_t{0}, int16_t{1}, int16_t{2}}) {
                    a16(r, static_cast<uint16_t>(id)); a32(r, clen);
                }
                str(r, "8BIMnorm"); r.push_back(255); r.push_back(clipping); r.push_back(0); r.push_back(0);
                std::vector<uint8_t> extra;
                a32(extra, 0); a32(extra, 0);
                extra.push_back(static_cast<uint8_t>(strlen(name)));
                str(extra, name);
                while (extra.size() % 4) extra.push_back(0);
                extra.insert(extra.end(), extraBlocks.begin(), extraBlocks.end());
                a32(r, static_cast<uint32_t>(extra.size()));
                r.insert(r.end(), extra.begin(), extra.end());
                return r;
            };
            // Minimal valid Curves ('curv') block: isMap=0, version=1, countMap=1 (master curve), 2 points (0,0)->(255,200).
            std::vector<uint8_t> curvData;
            curvData.push_back(0); // isMap = 0 (points)
            a16(curvData, 1);      // version = 1
            a32(curvData, 1);      // countMap = 1 (master)
            a16(curvData, 2);      // 2 points
            a16(curvData, 0); a16(curvData, 0);     // out=0, in=0
            a16(curvData, 200); a16(curvData, 255); // out=200, in=255
            std::vector<uint8_t> curvBlocks;
            block(curvBlocks, "curv", curvData, 4);

            std::vector<uint8_t> baseRec = makeRec("Base", 2, 2, 10, 10, 0, {});
            std::vector<uint8_t> adjRec = makeRec("CurvesClip", 0, 0, 0, 0, 1, curvBlocks);
            std::vector<uint8_t> li;
            a16(li, 2);
            li.insert(li.end(), baseRec.begin(), baseRec.end());
            li.insert(li.end(), adjRec.begin(), adjRec.end());
            for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), 64, 255); }
            for (int c = 0; c < 4; ++c) { a16(li, 0); }
            if (li.size() & 1) li.push_back(0);
            std::vector<uint8_t> lm;
            a32(lm, static_cast<uint32_t>(li.size()));
            lm.insert(lm.end(), li.begin(), li.end());
            a32(lm, 0);
            std::vector<uint8_t> file;
            str(file, "8BPS"); a16(file, 1); file.insert(file.end(), 6, 0);
            a16(file, 3); a32(file, h); a32(file, w); a16(file, 8); a16(file, 3);
            a32(file, 0); a32(file, 0);
            a32(file, static_cast<uint32_t>(lm.size()));
            file.insert(file.end(), lm.begin(), lm.end());
            a16(file, 0);
            file.insert(file.end(), w * h * 3, 128);
            return file;
        };
        write(curvPath, makeCurvesFixture());
        const auto doc = psdtext::Document::load(curvPath);
        assert(doc.layerRecordCount() == 2);
        const auto adjCap = doc.operationCapability(1, psdtext::LayerOperation::MoveContainer);
        assert(adjCap.canCommitEdit && adjCap.canPreview);
        const auto adjRepl = doc.operationCapability(1, psdtext::LayerOperation::ReplaceSource);
        assert(!adjRepl.canCommitEdit);
        const auto linkedCap = doc.operationCapability(0, psdtext::LayerOperation::MoveLinked);
        assert(linkedCap.canCommitEdit && linkedCap.canPreview);
        std::filesystem::remove(curvPath);
    }

    // 6. Vector mask (vmsk) rasterization via ViewportResources::Prepare + TransformViewportLayers.
    {
        auto makeVectorMaskFixture = [](uint32_t vmFlags) {
            constexpr int w = 20, h = 20;
            // Normalized rectangle covering x=[0.25, 0.75], y=[0.25, 0.75] (doc [5..15)x[5..15)).
            std::vector<uint8_t> vmsk;
            a32(vmsk, 3); // version 3
            a32(vmsk, vmFlags); // bit 0=invert, bit 1=unlinked, bit 2=disabled
            auto pushRec = [&](uint16_t sel, auto&& fill) {
                std::vector<uint8_t> rec(26, 0);
                rec[0] = static_cast<uint8_t>(sel >> 8);
                rec[1] = static_cast<uint8_t>(sel & 0xff);
                fill(rec);
                vmsk.insert(vmsk.end(), rec.begin(), rec.end());
            };
            auto putFixed = [](std::vector<uint8_t>& rec, size_t off, double v) {
                const int32_t fx = static_cast<int32_t>(std::llround(v * 16777216.0));
                const uint32_t u = static_cast<uint32_t>(fx);
                rec[off + 0] = static_cast<uint8_t>((u >> 24) & 0xff);
                rec[off + 1] = static_cast<uint8_t>((u >> 16) & 0xff);
                rec[off + 2] = static_cast<uint8_t>((u >> 8) & 0xff);
                rec[off + 3] = static_cast<uint8_t>(u & 0xff);
            };
            // Initial fill rule = 0 (transparent outside path)
            pushRec(8, [](std::vector<uint8_t>&) {});
            // Closed subpath record with 4 knots
            pushRec(0, [](std::vector<uint8_t>& rec) { rec[3] = 4; });
            const std::array<std::pair<double, double>, 4> pts{{{0.25, 0.25}, {0.25, 0.75}, {0.75, 0.75}, {0.75, 0.25}}};
            for (const auto& [py, px] : pts) {
                pushRec(2, [&](std::vector<uint8_t>& rec) {
                    putFixed(rec, 2, py); putFixed(rec, 6, px);
                    putFixed(rec, 10, py); putFixed(rec, 14, px);
                    putFixed(rec, 18, py); putFixed(rec, 22, px);
                });
            }
            std::vector<uint8_t> blocks;
            block(blocks, "vmsk", vmsk, 4);
            std::vector<uint8_t> rec;
            a32(rec, 0); a32(rec, 0); a32(rec, h); a32(rec, w);
            a16(rec, 4);
            const uint32_t clen = w * h + 2u;
            for (int16_t id : {int16_t{-1}, int16_t{0}, int16_t{1}, int16_t{2}}) {
                a16(rec, static_cast<uint16_t>(id)); a32(rec, clen);
            }
            str(rec, "8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
            std::vector<uint8_t> extra;
            a32(extra, 0); a32(extra, 0);
            extra.push_back(2); str(extra, "VM"); extra.push_back(0);
            extra.insert(extra.end(), blocks.begin(), blocks.end());
            a32(rec, static_cast<uint32_t>(extra.size()));
            rec.insert(rec.end(), extra.begin(), extra.end());

            std::vector<uint8_t> li;
            a16(li, 1);
            li.insert(li.end(), rec.begin(), rec.end());
            for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), w * h, (c == 0 || c == 1) ? 255 : 0); }
            if (li.size() & 1) li.push_back(0);
            std::vector<uint8_t> lm;
            a32(lm, static_cast<uint32_t>(li.size()));
            lm.insert(lm.end(), li.begin(), li.end());
            a32(lm, 0);
            std::vector<uint8_t> file;
            str(file, "8BPS"); a16(file, 1); file.insert(file.end(), 6, 0);
            a16(file, 3); a32(file, h); a32(file, w); a16(file, 8); a16(file, 3);
            a32(file, 0); a32(file, 0);
            a32(file, static_cast<uint32_t>(lm.size()));
            file.insert(file.end(), lm.begin(), lm.end());
            a16(file, 0);
            file.insert(file.end(), w * h * 3, 0);
            return file;
        };
        const auto vmPath = std::filesystem::temp_directory_path() / "psd_s4_vmsk.psd";
        // Linked vector mask (flags=0)
        write(vmPath, makeVectorMaskFixture(0u));
        {
            const auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(vmPath));
            ViewportResources res;
            std::string reason;
            const auto scene = res.Prepare(doc, {}, {}, {}, {}, reason);
            assert(scene && scene->layers.size() == 1);
            assert(scene->layers[0].vectorMask && scene->layers[0].vectorMaskLinked);
            assert(scene->layers[0].vectorMask->default_value == 0u);
            assert(HitTestViewportScene(*scene, 10.0, 10.0) == 0u);
            assert(!HitTestViewportScene(*scene, 1.0, 1.0).has_value());
            ViewportTestDevice device(D3D_DRIVER_TYPE_WARP, {20, 20});
            device.Draw(scene, {0, 0, 20, 20}, true);
            const auto px = device.Read();
            assert(px[(10 * 20 + 10) * 4 + 2] > 240);
            assert(px[(1 * 20 + 1) * 4 + 3] == 0);
            const auto shifted = TranslateViewportLayer(scene, 0, 3, 0);
            assert(shifted && shifted->layers[0].vectorMaskBounds &&
                   shifted->layers[0].vectorMaskBounds->left > 6.0f);
        }
        // Unlinked & inverted vector mask (flags = 1 | 2 = 3)
        write(vmPath, makeVectorMaskFixture(3u));
        {
            const auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(vmPath));
            ViewportResources res;
            std::string reason;
            const auto scene = res.Prepare(doc, {}, {}, {}, {}, reason);
            assert(scene && scene->layers.size() == 1);
            assert(scene->layers[0].vectorMask && !scene->layers[0].vectorMaskLinked);
            assert(scene->layers[0].vectorMask->default_value == 255u);
            assert(!HitTestViewportScene(*scene, 10.0, 10.0).has_value());
            assert(HitTestViewportScene(*scene, 1.0, 1.0) == 0u);
            const auto shifted = TranslateViewportLayer(scene, 0, 3, 0);
            assert(shifted && !shifted->layers[0].vectorMaskBounds);
        }
        std::filesystem::remove(vmPath);
    }

    std::cout << "PSD S4 core viewport & complex-layer tests OK\n";
}

std::vector<uint8_t> makeGroupAndTextPsd() {
    constexpr int w = 40, h = 40;
    auto marker = [](const std::string& key, uint32_t kind) {
        std::vector<uint8_t> d; a32(d, kind);
        if (key == "lsct") { str(d, "8BIM"); str(d, "norm"); }
        return d;
    };
    auto layerRec = [&](const char* name, int32_t top, int32_t left, int32_t bottom, int32_t right,
                        const std::vector<uint8_t>& extraBlocks) {
        std::vector<uint8_t> r;
        a32(r, static_cast<uint32_t>(top)); a32(r, static_cast<uint32_t>(left));
        a32(r, static_cast<uint32_t>(bottom)); a32(r, static_cast<uint32_t>(right));
        a16(r, 4);
        const uint32_t cw = static_cast<uint32_t>(right - left);
        const uint32_t ch = static_cast<uint32_t>(bottom - top);
        const uint32_t clen = cw * ch + 2u;
        for (int16_t id : {int16_t{-1}, int16_t{0}, int16_t{1}, int16_t{2}}) { a16(r, static_cast<uint16_t>(id)); a32(r, clen); }
        str(r, "8BIMnorm"); r.push_back(255); r.push_back(0); r.push_back(0); r.push_back(0);
        std::vector<uint8_t> extra;
        a32(extra, 0); a32(extra, 0);
        extra.push_back(static_cast<uint8_t>(strlen(name)));
        str(extra, name);
        while (extra.size() % 4) extra.push_back(0);
        extra.insert(extra.end(), extraBlocks.begin(), extraBlocks.end());
        a32(r, static_cast<uint32_t>(extra.size()));
        r.insert(r.end(), extra.begin(), extra.end());
        return r;
    };
    std::vector<uint8_t> endBlock, openBlock;
    block(endBlock, "lsct", marker("lsct", 3), 4);
    block(openBlock, "lsct", marker("lsct", 1), 4);

    std::vector<uint8_t> endRec = layerRec("</Layer group>", 0, 0, 0, 0, endBlock);
    std::vector<uint8_t> child1 = layerRec("ImgA", 4, 4, 14, 14, {});
    std::vector<uint8_t> child2 = layerRec("ImgB", 10, 10, 20, 20, {});
    std::vector<uint8_t> grpRec = layerRec("ImgGroup", 0, 0, 0, 0, openBlock);

    std::vector<uint8_t> li;
    a16(li, 4);
    li.insert(li.end(), endRec.begin(), endRec.end());
    li.insert(li.end(), child1.begin(), child1.end());
    li.insert(li.end(), child2.begin(), child2.end());
    li.insert(li.end(), grpRec.begin(), grpRec.end());
    // Channels for endRec (empty)
    for (int c = 0; c < 4; ++c) a16(li, 0);
    // Channels for child1 (10x10 opaque red)
    for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), 100, (c == 0 || c == 1) ? 255 : 0); }
    // Channels for child2 (10x10 opaque blue)
    for (int c = 0; c < 4; ++c) { a16(li, 0); li.insert(li.end(), 100, (c == 0 || c == 3) ? 255 : 0); }
    // Channels for grpRec (empty)
    for (int c = 0; c < 4; ++c) a16(li, 0);
    if (li.size() & 1) li.push_back(0);
    std::vector<uint8_t> lm;
    a32(lm, static_cast<uint32_t>(li.size()));
    lm.insert(lm.end(), li.begin(), li.end());
    a32(lm, 0);
    std::vector<uint8_t> file;
    str(file, "8BPS"); a16(file, 1); file.insert(file.end(), 6, 0);
    a16(file, 3); a32(file, h); a32(file, w); a16(file, 8); a16(file, 3);
    a32(file, 0); a32(file, 0);
    a32(file, static_cast<uint32_t>(lm.size()));
    file.insert(file.end(), lm.begin(), lm.end());
    a16(file, 0);
    file.insert(file.end(), w * h * 3, 128);
    return file;
}

bool runPsdQuickEditS4Regression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" / "psd_s4_group_regression.psd";
    TestFixtureCleanup cleanup{fixture};
    PsdQuickEditUiSession session;
    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        write(fixture, makeGroupAndTextPsd());
        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(0, L"STATIC", L"Qiewer PSD S4 GUI self-test",
            WS_POPUP, 0, 0, 1180, 860, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("S4 parent creation failed");
        ShowWindow(session.parent, SW_HIDE);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("S4 workspace Open failed");

        HWND layerList = nullptr, preview = nullptr, undo = nullptr, moreCommands = nullptr;
        if (!pumpUntil([&]() {
                layerList = GetDlgItem(session.workspace, kLayerListControlId);
                preview = GetDlgItem(session.workspace, kImagePreviewControlId);
                undo = GetDlgItem(session.workspace, kUndoControlId);
                moreCommands = GetDlgItem(session.workspace, 1491);
                return layerList && preview && undo && moreCommands &&
                    SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 3 &&
                    IsWindowEnabled(moreCommands) != FALSE;
            }, std::chrono::seconds(5)))
            throw std::runtime_error("S4 PSD did not reach PreviewReady");

        int groupRow = -1;
        for (int r = 0; r < static_cast<int>(SendMessageW(layerList, LB_GETCOUNT, 0, 0)); ++r) {
            if (listBoxText(layerList, r).find(L"ImgGroup") != std::wstring::npos) { groupRow = r; break; }
        }
        if (groupRow < 0) throw std::runtime_error("S4 group row missing");
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(groupRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);

        HWND cx = GetDlgItem(session.workspace, kContainerXControlId);
        HWND cw = GetDlgItem(session.workspace, kContainerWControlId);
        HWND selectTool = GetDlgItem(session.workspace, kToolSelectMoveControlId);
        if (!cx || !cw || !selectTool)
            throw std::runtime_error("S4 group inspector controls missing");
        const auto parseNum = [](HWND h) { wchar_t* e = nullptr; return wcstod(windowText(h).c_str(), &e); };
        const double initX = parseNum(cx);
        const double initW = parseNum(cw);
        if (std::fabs(initX - 4.0) > 0.1 || std::fabs(initW - 16.0) > 0.1)
            throw std::runtime_error("S4 group bounds did not match union [4,20]");

        // 1. Arrow-key group move -> single Undo restores baseline.
        sendCommand(session.workspace, kToolSelectMoveControlId, BN_CLICKED, selectTool);
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
        if (!pumpUntil([&]() { return qiewer::psdedit::IsDirty(session.workspace); }, std::chrono::seconds(2))) {
            const std::wstring feat = windowText(GetDlgItem(session.workspace, 1012));
            const std::wstring info = windowText(GetDlgItem(session.workspace, 1010));
            std::wcerr << L"S4 diag feature=[" << feat << L"] info=[" << info << L"] cx=" << parseNum(cx) << L"\n";
            throw std::runtime_error("S4 group arrow-key move did not commit");
        }
        if (std::fabs(parseNum(cx) - 6.0) > 0.1)
            throw std::runtime_error("S4 group arrow-key move produced unexpected X");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace) || std::fabs(parseNum(cx) - 4.0) > 0.1)
            throw std::runtime_error("S4 group Undo did not restore baseline X");

        // 2. Inspector group scale via trackbar -> single Undo restores baseline W.
        HWND scaleTrack = GetDlgItem(session.workspace, kImageScaleTrackControlId);
        if (!scaleTrack || !IsWindowEnabled(scaleTrack))
            throw std::runtime_error("S4 image-only group scale trackbar was not enabled");
        SendMessageW(scaleTrack, TBM_SETPOS, TRUE, 150);
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S4 group scale thumb drag committed before release");
        SendMessageW(scaleTrack, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(session.parent));
        if (qiewer::psdedit::IsDirty(session.workspace) || std::fabs(parseNum(cw) - 16.0) > 0.1)
            throw std::runtime_error("S4 group scale capture loss did not cancel cleanly");
        SendMessageW(scaleTrack, TBM_SETPOS, TRUE, 150);
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_THUMBTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        SendMessageW(session.workspace, WM_HSCROLL,
            MAKEWPARAM(TB_ENDTRACK, 0), reinterpret_cast<LPARAM>(scaleTrack));
        if (!qiewer::psdedit::IsDirty(session.workspace) || std::fabs(parseNum(cw) - 24.0) > 0.2)
            throw std::runtime_error("S4 group scale release did not commit expected W=24");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace) || std::fabs(parseNum(cw) - 16.0) > 0.1)
            throw std::runtime_error("S4 group scale Undo did not restore baseline W=16");

        // 3. Canvas drag of selected group -> immediate commit on release & single Undo.
        RECT rc{}; GetClientRect(preview, &rc);
        const int dpi = static_cast<int>(GetDpiForWindow(session.workspace));
        const int lw = MulDiv(rc.right, 96, dpi), lh = MulDiv(rc.bottom, 96, dpi);
        const int rail = qiewer::editorshell::kRailWidth;
        const int insp = std::min(qiewer::editorshell::kInspectorWidth, std::max(160, lw - rail - 1));
        const int cleft = MulDiv(rail, dpi, 96), cright = MulDiv(std::max(rail + 1, lw - insp), dpi, 96);
        const int cwidth = cright - cleft;
        const int cheight = MulDiv(std::max(0, lh - qiewer::editorshell::kBottomPanelHeight), dpi, 96);
        const double sc = std::min(std::max(1, cwidth - 16) / 40.0, std::max(1, cheight - 16) / 40.0);
        const int dw = std::max(1, static_cast<int>(std::lround(40.0 * sc)));
        const int gx = cleft + (cwidth - dw) / 2 + static_cast<int>(std::lround(12.0 * dw / 40.0));
        const int gy = (cheight - dw) / 2 + static_cast<int>(std::lround(12.0 * dw / 40.0));
        const LPARAM start = MAKELPARAM(gx, gy);
        const LPARAM end = MAKELPARAM(gx + std::max(4, dw / 10), gy);
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, start);
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, end);
        SendMessageW(preview, WM_LBUTTONUP, 0, end);
        if (!qiewer::psdedit::IsDirty(session.workspace) || !(parseNum(cx) > 4.5))
            throw std::runtime_error("S4 group canvas drag did not commit immediately on release");
        sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S4 group canvas drag Undo failed");

        if (!qiewer::psdedit::RequestClose(session.workspace, false) || IsWindow(session.workspace))
            throw std::runtime_error("S4 workspace did not close cleanly");
        session.workspace = nullptr;
    } catch (const std::exception& error) {
        std::cerr << "PSD S4 GUI regression failed: " << error.what() << '\n';
        return false;
    }

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    // 4. Transparent text gap drag vs unselected penetration on real HWND workspace.
    const std::filesystem::path textFixture =
        std::filesystem::current_path() / "test_artifacts" / "psd_s4_text_gap_regression.psd";
    TestFixtureCleanup textCleanup{textFixture};
    PsdQuickEditUiSession textSession;
    try {
        ControlledPsdGuiEnvironment controlledTextGap;
        std::error_code ec;
        std::filesystem::create_directories(textFixture.parent_path(), ec);
        write(textFixture, makeTextTranslationPsd());
        HINSTANCE instance = GetModuleHandleW(nullptr);
        textSession.parent = CreateWindowExW(0, L"STATIC", L"Qiewer PSD S4 text gap test",
            WS_POPUP, 0, 0, 1180, 860, nullptr, nullptr, instance, nullptr);
        if (!textSession.parent) throw std::runtime_error("S4 text-gap parent creation failed");
        ShowWindow(textSession.parent, SW_HIDE);
        qiewer::psdedit::OpenOptions options;
        options.parent = textSession.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(textFixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        textSession.workspace = qiewer::psdedit::Open(options);
        if (!textSession.workspace) throw std::runtime_error("S4 text-gap workspace Open failed");
        HWND layerList = nullptr, preview = nullptr, undo = nullptr, moreCommands = nullptr;
        if (!pumpUntil([&]() {
                layerList = GetDlgItem(textSession.workspace, kLayerListControlId);
                preview = GetDlgItem(textSession.workspace, kImagePreviewControlId);
                undo = GetDlgItem(textSession.workspace, kUndoControlId);
                moreCommands = GetDlgItem(textSession.workspace, 1491);
                return layerList && preview && undo && moreCommands &&
                    SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 2 &&
                    IsWindowEnabled(moreCommands) != FALSE;
            }, std::chrono::seconds(5)))
            throw std::runtime_error("S4 text-gap PSD did not reach PreviewReady");
        int textRow = -1, bgRow = -1;
        for (int r = 0; r < static_cast<int>(SendMessageW(layerList, LB_GETCOUNT, 0, 0)); ++r) {
            const auto t = listBoxText(layerList, r);
            if (t.find(L"MoveText") != std::wstring::npos) textRow = r;
            if (t.find(L"Background") != std::wstring::npos) bgRow = r;
        }
        if (textRow < 0 || bgRow < 0) throw std::runtime_error("S4 text-gap rows missing");
        // The actual canvas image rectangle is authoritative for the current
        // layout and DPI. Let the viewport scene settle before hit testing.
        (void)pumpUntil([]() { return false; }, std::chrono::milliseconds(150));
        qiewer::psdedit::ControlledCanvasMeasurement viewport{};
        if (!qiewer::psdedit::ReadControlledCanvasMeasurement(textSession.workspace, viewport) ||
            viewport.image.right <= viewport.image.left || viewport.image.bottom <= viewport.image.top)
            throw std::runtime_error("S4 text-gap canvas measurement unavailable");
        const int imageWidth = viewport.image.right - viewport.image.left;
        const int imageHeight = viewport.image.bottom - viewport.image.top;
        // Fixture pixel (20.5, 10.5) is transparent inside MoveText's
        // [20,28) x [10,14) bounds on the 32x24 document.
        const int gx = viewport.image.left + static_cast<int>(std::lround(20.5 * imageWidth / 32.0));
        const int gy = viewport.image.top + static_cast<int>(std::lround(10.5 * imageHeight / 24.0));
        const LPARAM gapPt = MAKELPARAM(gx, gy);
        const LPARAM dragEnd = MAKELPARAM(gx + std::max(4, imageWidth / 8), gy);

        // When MoveText is SELECTED, dragging its transparent gap moves MoveText (commits dirty).
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(textRow), 0);
        sendCommand(textSession.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, gapPt);
        SendMessageW(preview, WM_LBUTTONUP, 0, dragEnd);
        if (!qiewer::psdedit::IsDirty(textSession.workspace))
            throw std::runtime_error("S4 selected text transparent-gap drag did not move the text layer");
        sendCommand(textSession.workspace, kUndoControlId, BN_CLICKED, undo);
        if (qiewer::psdedit::IsDirty(textSession.workspace))
            throw std::runtime_error("S4 text-gap drag Undo failed");

        // A gap click first selects the top text box. A second click at the
        // same point skips the selected box and reaches the background.
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(bgRow), 0);
        sendCommand(textSession.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        if (static_cast<int>(SendMessageW(layerList, LB_GETCURSEL, 0, 0)) != bgRow)
            throw std::runtime_error("S4 background selection did not take effect");
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, gapPt);
        SendMessageW(preview, WM_LBUTTONUP, 0, gapPt);
        if (static_cast<int>(SendMessageW(layerList, LB_GETCURSEL, 0, 0)) != textRow ||
            qiewer::psdedit::IsDirty(textSession.workspace))
            throw std::runtime_error("S4 first transparent-gap click did not select cleanly");
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, gapPt);
        SendMessageW(preview, WM_LBUTTONUP, 0, gapPt);
        if (static_cast<int>(SendMessageW(layerList, LB_GETCURSEL, 0, 0)) != bgRow ||
            qiewer::psdedit::IsDirty(textSession.workspace))
            throw std::runtime_error("S4 repeated transparent-gap click did not reach the clean background");

        if (!qiewer::psdedit::RequestClose(textSession.workspace, false) || IsWindow(textSession.workspace))
            throw std::runtime_error("S4 text-gap workspace did not close cleanly");
        textSession.workspace = nullptr;
        std::cout << "PSD S4 text-gap GUI regression OK\n";
        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD S4 text-gap GUI regression failed: " << error.what() << '\n';
        return false;
    }
#else
    return true;
#endif
}


bool runPsdQuickEditS5_2DpiAndLeakRegression() {
    const std::filesystem::path fixture =
        std::filesystem::current_path() / "test_artifacts" / "psd_s5_2_dpi_leak_regression.psd";
    TestFixtureCleanup cleanup{fixture};
    ControlledPsdGuiEnvironment controlled;
    PsdQuickEditUiSession session;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    struct DpiGuard {
        ~DpiGuard() { qiewer::psdedit::SetControlledWorkspaceDpiOverride(0u); }
    } dpiGuard;
#endif
    try {
        std::error_code ec;
        std::filesystem::create_directories(fixture.parent_path(), ec);
        write(fixture, makeTextTranslationPsd());
        HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(0, L"STATIC", L"Qiewer PSD S5-2 DPI/Leak test",
            WS_POPUP, 0, 0, 1120, 820, nullptr, nullptr, instance, nullptr);
        if (!session.parent) throw std::runtime_error("S5-2 parent creation failed");
        ShowWindow(session.parent, SW_HIDE);

        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = std::filesystem::absolute(fixture).wstring();
        options.generation = 1;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("S5-2 workspace Open failed");

        HWND layerList = nullptr, preview = nullptr, undo = nullptr, redo = nullptr, closeBtn = nullptr, textEdit = nullptr;
        if (!pumpUntil([&]() {
                layerList = GetDlgItem(session.workspace, kLayerListControlId);
                preview = GetDlgItem(session.workspace, kImagePreviewControlId);
                undo = GetDlgItem(session.workspace, kUndoControlId);
                redo = GetDlgItem(session.workspace, kRedoControlId);
                closeBtn = GetDlgItem(session.workspace, 1207);
                textEdit = GetDlgItem(session.workspace, kTextEditControlId);
                return layerList && preview && undo && redo && closeBtn && textEdit &&
                    SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 2 &&
                    IsWindowEnabled(GetDlgItem(session.workspace, 1491)) != FALSE;
            }, std::chrono::seconds(5)))
            throw std::runtime_error("S5-2 PSD did not reach PreviewReady");

        // 1. 5-DPI layout regression (100%, 125%, 150%, 175%, 200%) + narrow width.
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        auto fontHeightFor = [](HWND h) {
            HFONT f = reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0));
            if (!f) return 0;
            LOGFONTW lf{};
            if (!GetObjectW(f, sizeof(lf), &lf)) return 0;
            return std::abs(static_cast<int>(lf.lfHeight));
        };
        int h96 = 0, h144 = 0, h192 = 0;
        for (UINT dpi : {96u, 120u, 144u, 168u, 192u}) {
            qiewer::psdedit::SetControlledWorkspaceDpiOverride(dpi);
            for (const auto& [lw, lh] : std::vector<std::pair<int, int>>{{1120, 820}, {860, 700}}) {
                const int pw = MulDiv(lw, static_cast<int>(dpi), 96);
                const int ph = MulDiv(lh, static_cast<int>(dpi), 96);
                SetWindowPos(session.parent, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                qiewer::psdedit::Resize(session.workspace, RECT{0, 0, pw, ph});
#ifdef WM_DPICHANGED_AFTERPARENT
                SendMessageW(session.workspace, WM_DPICHANGED_AFTERPARENT, 0, 0);
#endif
                RECT wsClient{};
                GetClientRect(session.workspace, &wsClient);
                for (HWND child : {preview, layerList, undo, redo, closeBtn}) {
                    RECT cr{};
                    GetWindowRect(child, &cr);
                    MapWindowPoints(HWND_DESKTOP, session.workspace, reinterpret_cast<LPPOINT>(&cr), 2);
                    if (cr.right <= cr.left || cr.bottom <= cr.top)
                        throw std::runtime_error("S5-2 control collapsed at DPI " + std::to_string(dpi));
                    if (cr.left < -2 || cr.top < -2 || cr.right > wsClient.right + 2 || cr.bottom > wsClient.bottom + 2)
                        throw std::runtime_error("S5-2 control escaped workspace bounds at DPI " + std::to_string(dpi));
                }
            }
            const int fh = fontHeightFor(layerList);
            if (dpi == 96u) h96 = fh;
            else if (dpi == 144u) h144 = fh;
            else if (dpi == 192u) h192 = fh;
        }
        if (!(h96 > 0 && h144 > h96 && h192 > h144))
            throw std::runtime_error("S5-2 font height did not scale monotonically across 96/144/192 DPI");
        qiewer::psdedit::SetControlledWorkspaceDpiOverride(0u);
        SetWindowPos(session.parent, nullptr, 0, 0, 1120, 820, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        qiewer::psdedit::Resize(session.workspace, RECT{0, 0, 1120, 820});
#ifdef WM_DPICHANGED_AFTERPARENT
        SendMessageW(session.workspace, WM_DPICHANGED_AFTERPARENT, 0, 0);
#endif
#endif

        // 2. T2/T3 runtime control styles; row actions live in the inspector.
        const LONG_PTR listStyle = GetWindowLongPtrW(layerList, GWL_STYLE);
        if ((listStyle & LBS_OWNERDRAWVARIABLE) == 0 || (listStyle & LBS_OWNERDRAWFIXED) != 0)
            throw std::runtime_error("T3 layer list does not use LBS_OWNERDRAWVARIABLE");
        if (HWND scaleTrack = GetDlgItem(session.workspace, kImageScaleTrackControlId)) {
            const LONG_PTR trackStyle = GetWindowLongPtrW(scaleTrack, GWL_STYLE);
            if ((trackStyle & TBS_AUTOTICKS) != 0 || (trackStyle & TBS_NOTICKS) == 0)
                throw std::runtime_error("T2 scale trackbar still uses TBS_AUTOTICKS");
        }
        std::string childStyleError;
        EnumChildWindows(session.workspace, [](HWND child, LPARAM lp) -> BOOL {
            auto* err = reinterpret_cast<std::string*>(lp);
            if ((GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_CLIENTEDGE) != 0) {
                *err = "T2 child control still has WS_EX_CLIENTEDGE";
                return FALSE;
            }
            wchar_t cls[64]{};
            GetClassNameW(child, cls, static_cast<int>(std::size(cls)));
            const LONG_PTR st = GetWindowLongPtrW(child, GWL_STYLE);
            if (_wcsicmp(cls, L"ComboBox") == 0 && (st & CBS_OWNERDRAWFIXED) == 0) {
                *err = "T2 ComboBox missing CBS_OWNERDRAWFIXED";
                return FALSE;
            }
            if (_wcsicmp(cls, L"Button") == 0 && (st & BS_OWNERDRAW) == 0) {
                *err = "T2 Button missing BS_OWNERDRAW";
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&childStyleError));
        if (!childStyleError.empty())
            throw std::runtime_error(childStyleError);

        // 3. Canvas wheel zoom vs layer list wheel scroll (never dirty document).
        int textRow = -1, bgRow = -1;
        for (int r = 0; r < static_cast<int>(SendMessageW(layerList, LB_GETCOUNT, 0, 0)); ++r) {
            const auto t = listBoxText(layerList, r);
            if (t.find(L"MoveText") != std::wstring::npos) textRow = r;
            if (t.find(L"Background") != std::wstring::npos) bgRow = r;
        }
        if (textRow < 0 || bgRow < 0) throw std::runtime_error("S5-2 fixture rows missing");
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(bgRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        const LRESULT selectedRowH = SendMessageW(layerList, LB_GETITEMHEIGHT, static_cast<WPARAM>(bgRow), 0);
        const LRESULT unselectedRowH = SendMessageW(layerList, LB_GETITEMHEIGHT, static_cast<WPARAM>(textRow), 0);
        const int rowHeight = MulDiv(42, static_cast<int>(GetDpiForWindow(layerList)), 96);
        if (selectedRowH != rowHeight || unselectedRowH != rowHeight)
            throw std::runtime_error("T3 layer list row height changed on selection");
        const double z0 = qiewer::psdedit::CanvasZoomScale(session.workspace);
        POINT canvasPt{400, 300};
        ClientToScreen(preview, &canvasPt);
        SendMessageW(preview, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(canvasPt.x, canvasPt.y));
        const double z1 = qiewer::psdedit::CanvasZoomScale(session.workspace);
        if (!(z1 > z0 + 0.01) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S5-2 canvas wheel zoom in failed or dirtied document");
        SendMessageW(preview, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), MAKELPARAM(canvasPt.x, canvasPt.y));
        const double z2 = qiewer::psdedit::CanvasZoomScale(session.workspace);
        if (!(z2 < z1 - 0.01) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S5-2 canvas wheel zoom out failed or dirtied document");
        POINT listPt{20, 20};
        ClientToScreen(layerList, &listPt);
        SendMessageW(layerList, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), MAKELPARAM(listPt.x, listPt.y));
        if (std::fabs(qiewer::psdedit::CanvasZoomScale(session.workspace) - z2) > 1e-6)
            throw std::runtime_error("S5-2 wheel over layer list unexpectedly changed canvas zoom");

        // 3. Focus, IME lifecycle, and capture-loss cancellation.
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(textRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        SetFocus(textEdit);
        SendMessageW(textEdit, WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(textEdit, WM_IME_ENDCOMPOSITION, 0, 0);
        if (!IsWindow(session.workspace) || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S5-2 IME lifecycle dirtied document or broke workspace");

        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(bgRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        HWND moveTool = GetDlgItem(session.workspace, kToolSelectMoveControlId);
        sendCommand(session.workspace, kToolSelectMoveControlId, BN_CLICKED, moveTool);
        SendMessageW(preview, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(400, 300));
        SendMessageW(preview, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(420, 300));
        SendMessageW(preview, WM_CANCELMODE, 0, 0);
        SendMessageW(preview, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(session.parent));
        if (GetCapture() == preview || qiewer::psdedit::IsDirty(session.workspace))
            throw std::runtime_error("S5-2 capture cancel left capture active or dirtied document");

        // 4. 50 consecutive interactive operations GDI/USER leak regression.
        const DWORD gdiBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD userBefore = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        SendMessageW(layerList, LB_SETCURSEL, static_cast<WPARAM>(textRow), 0);
        sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, layerList);
        for (int i = 0; i < 25; ++i) {
            SendMessageW(preview, WM_KEYDOWN, (i % 2 == 0) ? VK_RIGHT : VK_LEFT, 0);
            sendCommand(session.workspace, kUndoControlId, BN_CLICKED, undo);
        }
        const DWORD gdiAfter = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
        const DWORD userAfter = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
        std::cout << "PSD_S5_2_GUI_HANDLES gdi_before=" << gdiBefore << " gdi_after=" << gdiAfter
                  << " user_before=" << userBefore << " user_after=" << userAfter << '\n';
        if (gdiAfter > gdiBefore + 4u || userAfter > userBefore + 4u)
            throw std::runtime_error("S5-2 50-op GUI loop leaked GDI/USER handles");

        if (!qiewer::psdedit::RequestClose(session.workspace, false) || IsWindow(session.workspace))
            throw std::runtime_error("S5-2 workspace did not close cleanly");
        session.workspace = nullptr;
        std::cout << "PSD S5-2 DPI/IME/wheel/50-op GUI leak regression OK\n";
        return true;
    } catch (const std::exception& error) {
        std::cerr << "PSD S5-2 DPI/IME/wheel/50-op GUI regression failed: " << error.what() << '\n';
        return false;
    }
}

int RunPsdGuiSelfTest() {
    if (!runPsdQuickEditUiHistoryRegression()) return 1;
    if (!runPsdQuickEditImageTransactionRegression()) return 1;
    if (!runPsdQuickEditPart1UiRegression()) return 1;
    if (!runPsdQuickEditTextTranslationRegression()) return 1;
    if (!runPsdQuickEditBatchInlineRegression()) return 1;
    if (!runPsdQuickEditInitialPreviewPendingRegression()) return 1;
    if (!runPsdQuickEditS4Regression()) return 1;
    if (!runPsdQuickEditS5_2DpiAndLeakRegression()) return 1;
    std::cout << "psd_text_core UI lifecycle self-test OK\n";
    return 0;
}

int RunFullSelfTest() { return RunCoreSelfTest(true); }
#include "viewport_ui_measure.inc"

int RunControlledDeviceRecoveryHost(const std::filesystem::path& path) {
    try {
#if !defined(QIEWER_ENABLE_TEST_HOOKS)
        (void)path;
        throw std::runtime_error("device recovery requires controlled test hooks");
#else
        const auto source = std::filesystem::canonical(path);
        if (!InViewportUiBuild(source))
            throw std::runtime_error("stage a disposable PSD copy inside the project build directory");
        ControlledPsdGuiEnvironment controlled;
        struct RestoreRoot {
            std::wstring value;
            bool existed = false;
            RestoreRoot(const std::filesystem::path& dir) {
                wchar_t previous[32768]{};
                const DWORD n = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", previous,
                    static_cast<DWORD>(std::size(previous)));
                if (n && n < std::size(previous)) { existed = true; value.assign(previous, n); }
                if (!SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", dir.c_str()))
                    throw std::runtime_error("cannot set controlled test root");
            }
            ~RestoreRoot() {
                SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", existed ? value.c_str() : nullptr);
            }
        } restore(source.parent_path());
        PsdQuickEditUiSession session;
        RECT work{};
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0))
            throw std::runtime_error("cannot locate desktop work area");
        const HINSTANCE instance = GetModuleHandleW(nullptr);
        session.parent = CreateWindowExW(0, L"STATIC", L"Qiewer PSD device recovery test",
            WS_POPUP | WS_CLIPCHILDREN, work.left, work.top,
            std::min(1180L, work.right - work.left), std::min(920L, work.bottom - work.top),
            nullptr, nullptr, instance, nullptr);
        if (!session.parent || !SetWindowPos(session.parent, HWND_TOPMOST, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW))
            throw std::runtime_error("cannot show owned recovery host");
        qiewer::psdedit::OpenOptions options;
        options.parent = session.parent;
        options.instance = instance;
        options.path = source.wstring();
        options.generation = 1;
        options.animateEntry = false;
        options.deferShowUntilReady = true;
        session.workspace = qiewer::psdedit::Open(options);
        if (!session.workspace) throw std::runtime_error("cannot open PSD recovery workspace");
        HWND list = nullptr, preview = nullptr;
        if (!pumpUntil([&] {
                list = GetDlgItem(session.workspace, kLayerListControlId);
                preview = GetDlgItem(session.workspace, kImagePreviewControlId);
                return list && preview && SendMessageW(list, LB_GETCOUNT, 0, 0) > 0 &&
                    IsWindowEnabled(GetDlgItem(session.workspace, 1491));
            }, std::chrono::seconds(8)))
            throw std::runtime_error("PSD preview did not become ready");
        ShowWindow(session.workspace, SW_SHOW);
        selectCompleteLayerView(session.workspace);
        const HWND tool = GetDlgItem(session.workspace, kToolSelectMoveControlId);
        if (!tool) throw std::runtime_error("select/move tool unavailable");
        sendCommand(session.workspace, kToolSelectMoveControlId, BN_CLICKED, tool);
        const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
        bool edited = false;
        for (int row = 0; row < count; ++row) {
            if (listBoxText(list, row).find(L"[\u56fe\u50cf]") == std::wstring::npos) continue;
            SendMessageW(list, LB_SETCURSEL, row, 0);
            sendCommand(session.workspace, kLayerListControlId, LBN_SELCHANGE, list);
            SendMessageW(preview, WM_KEYDOWN, VK_RIGHT, 0);
            if (pumpUntil([&] { return qiewer::psdedit::IsDirty(session.workspace); },
                    std::chrono::milliseconds(750))) { edited = true; break; }
        }
        if (!edited) throw std::runtime_error("no editable image layer produced a history node");
        LRESULT result = -2;
        if (!pumpUntil([&] {
                result = qiewer::psdedit::RunControlledDeviceRecovery(session.workspace);
                return result != -2;
            }, std::chrono::seconds(8)))
            throw std::runtime_error("edited canvas did not settle before device recovery");
        std::cout << "PSD_DEVICE_RECOVERY result=" << result
                  << " cases=D2DERR_RECREATE_TARGET,DXGI_ERROR_DEVICE_REMOVED,DXGI_ERROR_DEVICE_RESET"
                  << " checks=document_revision_history_canvas_write_guard_recreate\n";
        return result == 0 ? 0 : 1;
#endif
    } catch (const std::exception& error) {
        std::cerr << "PSD_DEVICE_RECOVERY failed=" << error.what() << '\n';
        return 1;
    }
}


int RunS5_2RealAcceptance(const std::filesystem::path& testDir) {
    using namespace qiewer::psdedit;
    using Operation = psdtext::LayerOperation;
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct ComGuard {
        HRESULT hr;
        ~ComGuard() { if (SUCCEEDED(hr)) CoUninitialize(); }
    } comGuard{comHr};
    try {
        const std::filesystem::path stageDir = std::filesystem::current_path() / "test_artifacts" / "s5_2_acceptance";
        std::error_code ec;
        std::filesystem::remove_all(stageDir, ec);
        std::filesystem::create_directories(stageDir, ec);

        const auto coatingPath = testDir / L"\u6d82\u5c42 \u62f7\u8d1d.psd";
        if (!std::filesystem::is_regular_file(coatingPath))
            throw std::runtime_error("missing core sample coating copy PSD");
        const auto doc = std::make_shared<const psdtext::Document>(psdtext::Document::load(coatingPath));
        assert(doc->width() == 1000 && doc->height() == 1100 && doc->depth() == 8 && doc->colorMode() == 3);
        assert(doc->layerRecordCount() == 18);

        // Check 1: Full-res visual parity vs Photoshop saved merged composite.
        std::string note;
        const auto ref = doc->mergedCompositePreview(0, note);
        if (!ref || ref->width != doc->width() || ref->height != doc->height())
            throw std::runtime_error("failed to decode reference merged composite: " + note);
        ViewportResources resources;
        std::string sceneReason;
        const auto scene = resources.Prepare(doc, {}, {}, {}, {}, sceneReason);
        if (!scene) throw std::runtime_error("ViewportResources::Prepare failed: " + sceneReason);
        std::string renderNote;
        const auto gpu = RenderViewportSceneFullResolution(scene, renderNote, false, true);
        if (!gpu || gpu->width != doc->width() || gpu->height != doc->height())
            throw std::runtime_error("RenderViewportSceneFullResolution failed: " + renderNote);

        const uint32_t w = doc->width(), h = doc->height();
        uint64_t allAbs = 0, allClose = 0, intAbs = 0, intClose = 0, intPixels = 0;
        int allMax = 0, intMax = 0;
        auto isEdge = [&](uint32_t x, uint32_t y) {
            const uint32_t x0 = x > 0 ? x - 1 : 0, x1 = std::min(w - 1, x + 1);
            const uint32_t y0 = y > 0 ? y - 1 : 0, y1 = std::min(h - 1, y + 1);
            const size_t c = (static_cast<size_t>(y) * w + x) * 3u;
            for (uint32_t ny = y0; ny <= y1; ++ny) {
                for (uint32_t nx = x0; nx <= x1; ++nx) {
                    const size_t n = (static_cast<size_t>(ny) * w + nx) * 3u;
                    for (int ch = 0; ch < 3; ++ch) {
                        if (std::abs(static_cast<int>(ref->rgb[n + ch]) - static_cast<int>(ref->rgb[c + ch])) > 24)
                            return true;
                    }
                }
            }
            return false;
        };
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const size_t p = (static_cast<size_t>(y) * w + x) * 3u;
                const bool edge = isEdge(x, y);
                if (!edge) ++intPixels;
                for (int ch = 0; ch < 3; ++ch) {
                    const int err = std::abs(static_cast<int>(gpu->rgb[p + ch]) - static_cast<int>(ref->rgb[p + ch]));
                    allAbs += static_cast<uint64_t>(err);
                    allMax = std::max(allMax, err);
                    if (err <= 2) ++allClose;
                    if (!edge) {
                        intAbs += static_cast<uint64_t>(err);
                        intMax = std::max(intMax, err);
                        if (err <= 2) ++intClose;
                    }
                }
            }
        }
        const double allCh = 3.0 * static_cast<double>(w) * h;
        const double intCh = 3.0 * static_cast<double>(intPixels);
        const double allMae = static_cast<double>(allAbs) / allCh;
        const double allWithin2 = 100.0 * static_cast<double>(allClose) / allCh;
        const double intMae = intCh > 0 ? static_cast<double>(intAbs) / intCh : 0.0;
        const double intWithin2 = intCh > 0 ? 100.0 * static_cast<double>(intClose) / intCh : 0.0;
        std::cout << "PSD_S5_2_PARITY all_mae=" << allMae << " all_within_2_pct=" << allWithin2
                  << " all_max=" << allMax << " interior_mae=" << intMae
                  << " interior_within_2_pct=" << intWithin2 << " interior_max=" << intMax
                  << " interior_pixels=" << intPixels << '\n';
        if (intMae > 1.0 || intWithin2 < 99.5)
            throw std::runtime_error("core sample interior parity missed S5-2 gate");

        // Check 2: Text re-rasterization positioning for installed NotoSansSC-Medium layers.
        ComPtr<IDWriteFactory> dwFactory;
        ComPtr<IDWriteFontCollection> sysFonts;
        bool notoAvailable = false;
        std::wstring notoFamily;
        DWRITE_FONT_WEIGHT notoWeight = DWRITE_FONT_WEIGHT_MEDIUM;
        DWRITE_FONT_STYLE notoStyle = DWRITE_FONT_STYLE_NORMAL;
        DWRITE_FONT_STRETCH notoStretch = DWRITE_FONT_STRETCH_NORMAL;
        auto normKey = [](const std::wstring& s) {
            std::wstring out;
            for (wchar_t ch : s) {
                if (ch == L' ' || ch == L'-' || ch == L'_' || ch == L'\t') continue;
                out.push_back(static_cast<wchar_t>(std::towlower(ch)));
            }
            return out;
        };
        auto readAllLocalized = [](IDWriteLocalizedStrings* strings) {
            std::vector<std::wstring> out;
            if (!strings) return out;
            const UINT32 cnt = strings->GetCount();
            for (UINT32 k = 0; k < cnt; ++k) {
                UINT32 len = 0;
                if (FAILED(strings->GetStringLength(k, &len))) continue;
                std::wstring val(len + 1, L'\0');
                if (SUCCEEDED(strings->GetString(k, val.data(), len + 1))) {
                    val.resize(len);
                    out.push_back(std::move(val));
                }
            }
            return out;
        };
        if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwFactory.GetAddressOf()))) &&
            SUCCEEDED(dwFactory->GetSystemFontCollection(sysFonts.GetAddressOf()))) {
            const UINT32 famCount = sysFonts->GetFontFamilyCount();
            for (UINT32 fi = 0; fi < famCount && !notoAvailable; ++fi) {
                ComPtr<IDWriteFontFamily> fam;
                if (FAILED(sysFonts->GetFontFamily(fi, fam.GetAddressOf()))) continue;
                ComPtr<IDWriteLocalizedStrings> famStrings;
                std::vector<std::wstring> famNames;
                if (SUCCEEDED(fam->GetFamilyNames(famStrings.GetAddressOf())))
                    famNames = readAllLocalized(famStrings.Get());
                const UINT32 fc = fam->GetFontCount();
                for (UINT32 j = 0; j < fc && !notoAvailable; ++j) {
                    ComPtr<IDWriteFont> f;
                    if (FAILED(fam->GetFont(j, f.GetAddressOf()))) continue;
                    bool matched = false;
                    for (auto id : {DWRITE_INFORMATIONAL_STRING_POSTSCRIPT_NAME, DWRITE_INFORMATIONAL_STRING_FULL_NAME}) {
                        ComPtr<IDWriteLocalizedStrings> ls;
                        BOOL exists = FALSE;
                        if (SUCCEEDED(f->GetInformationalStrings(id, ls.GetAddressOf(), &exists)) && exists) {
                            for (const auto& s : readAllLocalized(ls.Get())) {
                                if (normKey(s) == L"notosansscmedium") { matched = true; break; }
                            }
                        }
                        if (matched) break;
                    }
                    if (!matched && f->GetWeight() == DWRITE_FONT_WEIGHT_MEDIUM) {
                        for (const auto& fn : famNames) {
                            if (normKey(fn) == L"notosanssc" || normKey(fn) == L"notosansscmedium") {
                                matched = true;
                                break;
                            }
                        }
                    }
                    if (matched && !famNames.empty()) {
                        notoFamily = famNames.front();
                        notoWeight = f->GetWeight();
                        notoStyle = f->GetStyle();
                        notoStretch = f->GetStretch();
                        notoAvailable = true;
                    }
                }
            }
        }
        std::cout << "PSD_S5_2_TEXT font_available=" << (notoAvailable ? 1 : 0) << '\n';
        if (notoAvailable) {
            for (size_t idx : {size_t{9}, size_t{10}, size_t{14}, size_t{15}}) {
                const auto rec = doc->layerRecordInfo(idx);
                if (!rec.text_index) continue;
                const auto spec = doc->renderSpec(*rec.text_index);
                const auto saved = doc->textLayerRaster(*rec.text_index, true);
                if (!saved) continue;
                auto toWide = [](const std::string& s) {
                    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
                    if (n <= 1) return std::wstring{};
                    std::wstring out(static_cast<size_t>(n), L'\0');
                    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
                    out.pop_back();
                    return out;
                };
                const double localToDocX = std::max(0.01, std::hypot(spec.transform_xx, spec.transform_xy));
                const double localToDocY = std::max(0.01, std::hypot(spec.transform_yx, spec.transform_yy));
                const double effectiveFontSize = spec.original_font_size * localToDocY;
                textraster::Request req;
                req.text = toWide(spec.original_text_utf8);
                req.family_name = notoFamily;
                req.font_size = static_cast<float>(effectiveFontSize);
                req.tracking = static_cast<float>(spec.tracking);
                req.horizontal_scale = static_cast<float>(spec.horizontal_scale * (localToDocX / localToDocY));
                req.vertical_scale = static_cast<float>(spec.vertical_scale);
                req.weight = notoWeight;
                req.style = notoStyle;
                req.stretch = notoStretch;
                req.faux_bold = spec.faux_bold;
                req.faux_italic = spec.faux_italic;
                req.underline = spec.underline;
                req.strikethrough = spec.strikethrough;
                const double boxW = spec.paragraph_text && spec.has_text_box
                    ? (spec.text_box_right - spec.text_box_left) * localToDocX : 0.0;
                const double boxH = spec.paragraph_text && spec.has_text_box
                    ? (spec.text_box_bottom - spec.text_box_top) * localToDocY : 0.0;
                req.word_wrap = spec.paragraph_text && boxW > 1.0;
                if (req.word_wrap) {
                    req.layout_width = static_cast<float>(boxW / std::max(0.001, static_cast<double>(req.horizontal_scale)));
                    req.layout_height = static_cast<float>(boxH / std::max(0.001, static_cast<double>(req.vertical_scale)));
                }
                const auto uncal = textraster::Rasterize(req);
                const double dwW = uncal.local_ink_right - uncal.local_ink_left;
                const double dwH = uncal.local_ink_bottom - uncal.local_ink_top;
                double calX = 1.0, calY = 1.0, anchorX = spec.origin_x, anchorY = spec.origin_y;
                if (spec.has_reference_raster_ink && dwW > 1.0 && dwH > 1.0) {
                    calX = std::clamp((spec.reference_ink_right - spec.reference_ink_left) / dwW, 0.10, 10.0);
                    calY = std::clamp((spec.reference_ink_bottom - spec.reference_ink_top) / dwH, 0.10, 10.0);
                    req.horizontal_scale = static_cast<float>(spec.horizontal_scale * (localToDocX / localToDocY) * calX);
                    req.vertical_scale = static_cast<float>(spec.vertical_scale * calY);
                    if (req.word_wrap) {
                        req.layout_width = static_cast<float>(boxW / std::max(0.001, static_cast<double>(req.horizontal_scale)));
                        req.layout_height = static_cast<float>(boxH / std::max(0.001, static_cast<double>(req.vertical_scale)));
                    }
                    const auto cal = textraster::Rasterize(req);
                    anchorX = spec.reference_ink_left - cal.local_ink_left;
                    anchorY = spec.reference_ink_top - cal.local_ink_top;
                    const double dx = (anchorX + cal.local_ink_left) - spec.reference_ink_left;
                    const double dy = (anchorY + cal.local_ink_top) - spec.reference_ink_top;
                    const double dw = (cal.local_ink_right - cal.local_ink_left) - (spec.reference_ink_right - spec.reference_ink_left);
                    const double dh = (cal.local_ink_bottom - cal.local_ink_top) - (spec.reference_ink_bottom - spec.reference_ink_top);
                    std::cout << "PSD_S5_2_TEXT_LAYER index=" << idx << " dx=" << dx << " dy=" << dy
                              << " dw=" << dw << " dh=" << dh << '\n';
                    if (std::fabs(dx) > 1.0 || std::fabs(dy) > 1.0 || std::fabs(dw) > 1.0 || std::fabs(dh) > 1.0)
                        throw std::runtime_error("text re-rasterization deviated > 1px on layer " + std::to_string(idx));
                }
            }
        }

        // Check 3: Feature-by-feature core sample checks + full-res edited copy writeback.
        auto working = *doc;
        assert(!working.operationCapability(11, Operation::MoveContainer).canCommitEdit);
        assert(!working.operationCapability(16, Operation::MoveContainer).canCommitEdit);
        const auto g1Cap = working.operationCapability(12, Operation::MoveGroup);
        const auto g2Cap = working.operationCapability(17, Operation::MoveGroup);
        assert(!g1Cap.canCommitEdit && !g1Cap.commitReason.empty());
        assert(!g2Cap.canCommitEdit && !g2Cap.commitReason.empty());
        assert(working.layerRecordInfo(9).parent_index == 12u);
        assert(working.layerRecordInfo(14).parent_index == 17u);
        working.setTextTranslation(*working.layerRecordInfo(9).text_index, 4, -2);
        working.setTextTranslation(*working.layerRecordInfo(14).text_index, -3, 2);

        // COATING (6) & 图层 6 (7)
        assert(!working.hasComplexLayerEffects(6));
        assert(working.layerRecordInfo(7).clipping_base_index == 6u);
        assert((working.operationTargets(6, Operation::MoveLinked) == std::vector<size_t>{6, 7}));
        const auto l6Idx = *working.layerRecordInfo(7).image_index;
        const auto l6Bounds = working.layerRecordInfo(7).bounds;
        const uint32_t l6w = static_cast<uint32_t>(l6Bounds.right - l6Bounds.left);
        const uint32_t l6h = static_cast<uint32_t>(l6Bounds.bottom - l6Bounds.top);
        psdtext::ImageRaster l6Solid{l6w, l6h, std::vector<uint8_t>(static_cast<size_t>(l6w) * l6h * 4u, 0)};
        for (size_t i = 0; i < static_cast<size_t>(l6w) * l6h; ++i) {
            l6Solid.rgba[i * 4 + 0] = 30;
            l6Solid.rgba[i * 4 + 1] = 180;
            l6Solid.rgba[i * 4 + 2] = 240;
            l6Solid.rgba[i * 4 + 3] = 255;
        }
        working.setImageRaster(l6Idx, l6Solid);
        working.setImageLayerBounds(l6Idx, l6Bounds.top + 5, l6Bounds.left + 8, l6Bounds.bottom + 5, l6Bounds.right + 8);

        // Image (0) Smart Object & 曲线 1 (1) mask default 255.
        assert(working.layerRecordInfo(1).clipping_base_index == 0u);
        const auto curvesMeta = working.layerMetadata(1);
        assert(curvesMeta.user_mask && curvesMeta.user_mask->default_value == 255u);
        assert(curvesMeta.user_mask->bounds.left == 0 && curvesMeta.user_mask->bounds.top == 0 &&
               curvesMeta.user_mask->bounds.right == 1000 && curvesMeta.user_mask->bounds.bottom == 1100);
        const auto imgBounds = working.layerRecordInfo(0).bounds;
        assert(imgBounds.left == -24 && imgBounds.top == -36 && imgBounds.right == 1025 && imgBounds.bottom == 1118);
        const auto imgIdx = *working.layerRecordInfo(0).image_index;
        working.setImageLayerBounds(imgIdx, imgBounds.top + 2, imgBounds.left + 3, imgBounds.bottom + 2, imgBounds.right + 3);

        // 图层 7 (2) empty layer import below visible layers.
        const auto l7Cap = working.operationCapability(2, Operation::ImportContent);
        assert(l7Cap.canPreview && l7Cap.canCommitEdit && l7Cap.canSavePSD && l7Cap.canExportFlattened);
        assert(!working.operationCapability(2, Operation::MoveContainer).canCommitEdit);
        const auto l7StableId = working.layerRecordInfo(2).stable_id;
        const auto l7Idx = *working.layerRecordInfo(2).image_index;
        psdtext::ImageRaster l7Pixels{200, 200, std::vector<uint8_t>(200u * 200u * 4u, 0)};
        for (size_t i = 0; i < 200u * 200u; ++i) {
            l7Pixels.rgba[i * 4 + 0] = 240;
            l7Pixels.rgba[i * 4 + 1] = 200;
            l7Pixels.rgba[i * 4 + 2] = 40;
            l7Pixels.rgba[i * 4 + 3] = 255;
        }
        working.setImageLayerBounds(l7Idx, 100, 100, 300, 300);
        working.setImageRaster(l7Idx, l7Pixels);

        // 图层 4 (3), 图层 4 拷贝 (4, transparency lock), 图层 5 (5, Screen blend).
        assert(working.layerRecordInfo(3).opacity == 82u);
        assert((working.layerRecordInfo(4).protection_flags & 1u) != 0u);
        assert(working.layerRecordInfo(5).blend_mode == "scrn");

        // Render full-res edited composite & write edited PSD copy.
        auto workingShared = std::make_shared<const psdtext::Document>(working);
        ViewportResources editRes;
        std::string editReason;
        auto editScene = editRes.Prepare(workingShared, {}, {}, {}, {}, editReason);
        if (!editScene) throw std::runtime_error("edited coating scene prepare failed: " + editReason);
        auto editFull = RenderViewportSceneFullResolution(editScene, editReason, false, true);
        if (!editFull) throw std::runtime_error("edited coating full-res render failed: " + editReason);
        const auto okEncoder = [](const std::vector<uint8_t>&, uint32_t, uint32_t) {
            return std::vector<uint8_t>{0xff, 0xd8, 0xff, 0xd9};
        };
        const auto editedOut = stageDir / "coating_copy_edited_s5_2.psd";
        const auto report = working.saveAs(editedOut, okEncoder, true, &*editFull, nullptr, true);
        assert(report.merged_composite_refreshed && report.thumbnail_refreshed);
        const auto reopened = psdtext::Document::load(editedOut);
        assert(reopened.layerRecordInfo(2).kind == psdtext::LayerKind::Raster);
        assert(reopened.layerRecordInfo(2).stable_id == l7StableId);
        assert(reopened.layerRecordInfo(7).clipping_base_index == 6u);
        assert(reopened.layerRecordInfo(9).parent_index == 12u);
        assert(reopened.layerRecordInfo(14).parent_index == 17u);
        assert(reopened.layerMetadata(1).user_mask && reopened.layerMetadata(1).user_mask->default_value == 255u);
        assert(reopened.layerRecordInfo(0).bounds.left == -21 && reopened.layerRecordInfo(0).bounds.top == -34);

        // Real-file fault injection: throwing JPEG encoder leaves target bytes 100% untouched.
        const auto faultTarget = stageDir / "fault_inject_target.psd";
        std::filesystem::copy_file(coatingPath, faultTarget, std::filesystem::copy_options::overwrite_existing);
        auto readAll = [](const std::filesystem::path& fp) {
            std::ifstream in(fp, std::ios::binary);
            return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        const auto origBytes = readAll(faultTarget);
        bool faultThrew = false;
        try {
            auto faultDoc = psdtext::Document::load(faultTarget);
            faultDoc.saveAs(faultTarget, [](const std::vector<uint8_t>&, uint32_t, uint32_t) -> std::vector<uint8_t> {
                throw std::runtime_error("injected thumbnail encoder failure");
            }, true, &*ref, nullptr, true);
        } catch (const std::exception&) {
            faultThrew = true;
        }
        assert(faultThrew);
        assert(readAll(faultTarget) == origBytes);
        for (const auto& entry : std::filesystem::directory_iterator(stageDir)) {
            assert(entry.path().extension() != ".tmp");
        }
        std::cout << "PSD_S5_2_FAULT_INJECTION bytes_identical=1 tmp_leftovers=0\n";

        // Check 4: Real large PSB (312x83mm.psb, CMYK 11792x3137, 158 layers).
        const auto psbPath = testDir / L"312x83mm.psb";
        if (!std::filesystem::is_regular_file(psbPath))
            throw std::runtime_error("missing real PSB sample 312x83mm.psb");
        const auto psbDoc = psdtext::Document::load(psbPath);
        assert(psbDoc.version() == 2 && psbDoc.width() == 11792 && psbDoc.height() == 3137);
        assert(psbDoc.colorMode() == 4 && psbDoc.layerRecordCount() == 158);
        bool checkedVisualDeny = false, checkedRenameAllow = false;
        for (size_t i = 0; i < psbDoc.layerRecordCount(); ++i) {
            const auto ri = psbDoc.layerRecordInfo(i);
            if (ri.section_type == psdtext::LayerSectionType::GroupEnd) continue;
            const auto mv = psbDoc.operationCapability(i, Operation::MoveContainer);
            if (!mv.canCommitEdit && !mv.canSavePSD) checkedVisualDeny = true;
            const auto rn = psbDoc.operationCapability(i, Operation::Rename);
            if (rn.canSavePSD && !(ri.protection_flags & 0x80000000u) && (ri.image_index || ri.text_index))
                checkedRenameAllow = true;
        }
        assert(checkedVisualDeny && checkedRenameAllow);
        std::cout << "PSD_S5_2_REAL_PSB version=2 dims=11792x3137 mode=CMYK layers=158 tier3_denied=1 rename_allowed=1\n";
        std::cout << "PSD_S5_2_ACCEPTANCE status=PASS\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "PSD_S5_2_ACCEPTANCE status=FAIL error=" << error.what() << '\n';
        return 1;
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 1) return RunFullSelfTest();
    if (argc == 2 && std::wstring(argv[1]) == L"--core") {
        _set_error_mode(_OUT_TO_STDERR);
        try {
            return RunCoreSelfTest(false);
        } catch (const std::exception& error) {
            std::cerr << "PSD core self-test failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--gui-batch-real")
        return runPsdQuickEditRealBatchRegression(std::filesystem::path(argv[2]), std::filesystem::path(argv[3]));
    if (argc == 3 && std::wstring_view(argv[1]) == L"--batch-interactive")
        return runPsdBatchInteractive(std::filesystem::path(argv[2]));
    if (argc == 2 && std::wstring(argv[1]) == L"--gui-batch")
        return runPsdQuickEditBatchInlineRegression() ? 0 : 1;
    if (argc == 2 && std::wstring(argv[1]) == L"--gui") return RunPsdGuiSelfTest();
    if (argc == 2 && std::wstring(argv[1]) == L"--gui-s4")
        return runPsdQuickEditS4Regression() ? 0 : 1;
    if (argc == 3 && std::wstring_view(argv[1]) == L"--acceptance-s5-2")
        return RunS5_2RealAcceptance(std::filesystem::path(argv[2]));
    if (argc == 3 && std::wstring_view(argv[1]) == L"--device-recovery")
        return RunControlledDeviceRecoveryHost(std::filesystem::path(argv[2]));
    if (argc == 3 && std::wstring_view(argv[1]) == L"--measure-real-ui")
        return MeasureRealViewportUi(std::filesystem::path(argv[2]));
    if (argc == 4 && std::wstring_view(argv[1]) == L"--measure-real-ui" &&
        std::wstring_view(argv[3]) == L"--verify-text-output")
        return MeasureRealViewportUi(std::filesystem::path(argv[2]), true);
    if (argc == 4 && std::wstring_view(argv[1]) == L"--compare-photoshop") {
        try {
            return ComparePhotoshopViewport(std::filesystem::path(argv[2]), std::filesystem::path(argv[3]));
        } catch (const std::exception& error) {
            std::cerr << "PSD_PHOTOSHOP failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 3 && std::wstring_view(argv[1]) == L"--measure-viewport") {
        try {
            return MeasureRealViewport(std::filesystem::path(argv[2]));
        } catch (const std::exception& error) {
            std::cerr << "PSD_VIEWPORT failed: " << error.what() << '\n';
            return 1;
        }
    }
    if (argc == 3 && std::wstring(argv[1]) == L"--inspect-real") {
        try {
            return InspectRealPsd(std::filesystem::path(argv[2]));
        } catch (...) {
            std::wcerr << L"PSD_INSPECT status=failed\n";
            return 1;
        }
    }
    std::wcerr << L"usage: QiewerPsdQuickEditTests [--core|--gui|--gui-s4|--gui-batch|--gui-batch-real <project-psd> <project-jpg>|--batch-interactive <project-copy.psd>|--inspect-real <psd-path>|"
                  L"--measure-viewport <psd-path>|--measure-real-ui <psd-copy> [--verify-text-output]|"
                  L"--compare-photoshop <psd-path> <reference-png>]\n";
    return 2;
}
