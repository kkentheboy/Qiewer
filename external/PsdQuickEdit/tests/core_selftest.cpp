#include "psd_quick_edit.h"
#include "psd_text_core.h"
#include "../../../src/performance_metrics.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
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
std::vector<uint8_t> makeRasterPsd(bool twoTextLayers = false){
    constexpr int w=8,h=4;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,100); a32(b,100); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto rec=makeRasterLayerRecord("RasterText",makeTySh(u"Hello",u"ArialMT",0,twoTextLayers),w,h);
    std::vector<uint8_t> li; a16(li,twoTextLayers ? 2 : 1); li.insert(li.end(),rec.begin(),rec.end());
    if(twoTextLayers){
        const auto second=makeRasterLayerRecord("OtherText",makeTySh(u"Other",u"TimesNewRomanPSMT",1,true),w,h);
        li.insert(li.end(),second.begin(),second.end());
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
    if(li.size()&1) li.push_back(0);
    std::vector<uint8_t> lm; a32(lm,static_cast<uint32_t>(li.size())); lm.insert(lm.end(),li.begin(),li.end()); a32(lm,0);
    auto txt2=makeTxt2(); block(lm,"Txt2",txt2,4);
    a32(b,static_cast<uint32_t>(lm.size())); b.insert(b.end(),lm.begin(),lm.end());
    // Merged composite: raw 8-bit RGBA, 100x100. The thumbnail refresh path
    // starts from this Photoshop-style composite instead of rebuilding the
    // entire layer stack.
    a16(b,0);
    for(int c=0;c<4;++c){
        for(int y=0;y<100;++y){
            for(int x=0;x<100;++x){
                uint8_t v = c==0 ? 40 : (c==1 ? 80 : (c==2 ? 120 : 255));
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

std::vector<uint8_t> makePlainRasterLayerRecord(const char* name, int w, int h, bool smart=false, uint32_t lockFlags=0){
    std::vector<uint8_t> rec;
    a32(rec,5); a32(rec,6); a32(rec,static_cast<uint32_t>(5+h)); a32(rec,static_cast<uint32_t>(6+w));
    a16(rec,4);
    const uint32_t rawLen = static_cast<uint32_t>(2 + w*h);
    for(int16_t id : {int16_t(-1),int16_t(0),int16_t(1),int16_t(2)}){
        a16(rec,static_cast<uint16_t>(id)); a32(rec,rawLen);
    }
    str(rec,"8BIMnorm"); rec.push_back(255); rec.push_back(0); rec.push_back(0); rec.push_back(0);
    std::vector<uint8_t> extra; a32(extra,0); a32(extra,0);
    const std::size_t nameLen=std::char_traits<char>::length(name);
    extra.push_back(static_cast<uint8_t>(nameLen));
    for(std::size_t i=0;i<nameLen;++i) extra.push_back(static_cast<uint8_t>(name[i]));
    while(extra.size()%4) extra.push_back(0);
    if(smart) block(extra,"SoLd",std::vector<uint8_t>{1,2,3,4},2);
    if(lockFlags!=0){
        std::vector<uint8_t> lspfData;
        a32(lspfData, lockFlags);
        block(extra,"lspf",lspfData,2);
    }
    a32(rec,static_cast<uint32_t>(extra.size())); rec.insert(rec.end(),extra.begin(),extra.end());
    return rec;
}
std::vector<uint8_t> makePlainRasterPsd(bool smart=false, bool mergedRle=false, uint32_t lockFlags=0){
    constexpr int w=4,h=3;
    std::vector<uint8_t> b;
    str(b,"8BPS"); a16(b,1); for(int i=0;i<6;++i)b.push_back(0); a16(b,4); a32(b,20); a32(b,20); a16(b,8); a16(b,3);
    a32(b,0); a32(b,0);
    auto rec=makePlainRasterLayerRecord("Photo",w,h,smart,lockFlags);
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

void write(const std::filesystem::path&p,const std::vector<uint8_t>&d){std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(d.data()),d.size());}
std::vector<uint8_t> read(const std::filesystem::path&p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
bool contains(const std::vector<uint8_t>&d,const std::string&s){return std::search(d.begin(),d.end(),s.begin(),s.end())!=d.end();}
bool containsBytes(const std::vector<uint8_t>&d,const std::vector<uint8_t>&s){return std::search(d.begin(),d.end(),s.begin(),s.end())!=d.end();}

// These IDs intentionally mirror the production controls. The regression must
// enter the real WndProc WM_COMMAND path, rather than introduce a test-only
// edit/undo API or call the internal handlers directly.
constexpr int kLayerListControlId = 1001;
constexpr int kTextEditControlId = 1002;
constexpr int kLayerNameControlId = 1008;
constexpr int kImagePreviewControlId = 1107;
constexpr int kToolTextControlId = 1302;
constexpr int kTextCancelControlId = 1310;
constexpr int kTextConfirmControlId = 1311;
constexpr int kUndoControlId = 1312;
constexpr int kRedoControlId = 1313;
constexpr int kPropertyScrollControlId = 1490;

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
                   IsWindowEnabled(layerList) != FALSE &&
                   SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 2;
        }, std::chrono::seconds(5));
        if (!listReady) throw std::runtime_error("PSD layer list was not ready within 5 seconds");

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
        if (windowText(textEdit).empty())
            throw std::runtime_error("PSD exact-preview race text layer was not loaded");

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
                    IsWindowEnabled(layerList) != FALSE &&
                    SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 2;
            }, std::chrono::seconds(5))) {
            throw std::runtime_error("PSD workspace reopen after close race was not ready");
        }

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
        HWND textTool = GetDlgItem(session.workspace, kToolTextControlId);
        HWND preview = GetDlgItem(session.workspace, kImagePreviewControlId);
        HWND layerNameEdit = GetDlgItem(session.workspace, kLayerNameControlId);
        if (!textTool || !preview || !layerNameEdit)
            throw std::runtime_error("PSD text-tool controls were not created");

        RECT originalWorkspaceClient{};
        if (!GetClientRect(session.workspace, &originalWorkspaceClient) ||
            originalWorkspaceClient.right <= originalWorkspaceClient.left ||
            originalWorkspaceClient.bottom <= originalWorkspaceClient.top)
            throw std::runtime_error("PSD workspace client rectangle is invalid");

        sendCommand(session.workspace, kToolTextControlId, BN_CLICKED, textTool);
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
        const int expectedScrollMaximum = std::max<int>(
            initialScroll.nMin,
            initialScroll.nMax - static_cast<int>(initialScroll.nPage) + 1);
        if (expectedScrollMaximum <= initialScroll.nMin)
            throw std::runtime_error("PSD Inspector scrollbar cannot reach its bottom");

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
        constexpr int kToolImageId = 1303;
        constexpr int kToolTransformId = 1304;
        constexpr int kToolBatchId = 1305;
        constexpr int kMoreCommandsId = 1491;

        HWND layerList = nullptr;
        HWND infoLabel = nullptr;
        HWND searchEdit = nullptr;
        HWND closeButton = nullptr;
        HWND moreCommands = nullptr;
        HWND toolSelectMove = nullptr;
        HWND toolText = nullptr;
        HWND toolImage = nullptr;
        HWND toolTransform = nullptr;
        HWND toolBatch = nullptr;
        HWND textEdit = nullptr;

        const bool openReady = pumpUntil([&]() {
            layerList = GetDlgItem(session.workspace, kLayerListControlId);
            infoLabel = GetDlgItem(session.workspace, kInfoLabelId);
            searchEdit = GetDlgItem(session.workspace, kLayerSearchEditId);
            closeButton = GetDlgItem(session.workspace, kCloseButtonId);
            moreCommands = GetDlgItem(session.workspace, kMoreCommandsId);
            toolSelectMove = GetDlgItem(session.workspace, kToolSelectMoveId);
            toolText = GetDlgItem(session.workspace, kToolTextControlId);
            toolImage = GetDlgItem(session.workspace, kToolImageId);
            toolTransform = GetDlgItem(session.workspace, kToolTransformId);
            toolBatch = GetDlgItem(session.workspace, kToolBatchId);
            textEdit = GetDlgItem(session.workspace, kTextEditControlId);
            return parentState.readyCount.load() >= 1 &&
                   layerList && infoLabel && searchEdit && closeButton &&
                   moreCommands && toolSelectMove && toolText && toolImage &&
                   toolTransform && toolBatch && textEdit &&
                   SendMessageW(layerList, LB_GETCOUNT, 0, 0) >= 2;
        }, std::chrono::seconds(5));
        if (!openReady || !parentState.readyOk.load())
            throw std::runtime_error("PSD workspace did not reach early OPEN_READY reveal state");

        if (!hasVisibleStyle(session.workspace) ||
            (IsWindowVisible(session.parent) && !IsWindowVisible(session.workspace)))
            throw std::runtime_error("PSD workspace was not revealed on early OPEN_READY");
        if (IsWindowEnabled(layerList) || IsWindowEnabled(moreCommands) ||
            IsWindowEnabled(toolSelectMove) || IsWindowEnabled(toolText) ||
            IsWindowEnabled(toolImage) || IsWindowEnabled(toolTransform) ||
            IsWindowEnabled(toolBatch)) {
            throw std::runtime_error("Pending PSD workspace left interactive controls enabled");
        }
        if (!IsWindowEnabled(closeButton))
            throw std::runtime_error("Pending PSD workspace disabled Exit button");
        if (windowText(infoLabel).find(L"\u6b63\u5728\u751f\u6210\u7f16\u8f91\u9884\u89c8") == std::wstring::npos)
            throw std::runtime_error("Pending PSD workspace info label did not show pending preview status");

        setTextThroughProductionCommand(session.workspace, searchEdit, L"TextA");
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) != 1 || hasVisibleStyle(textEdit))
            throw std::runtime_error("Search filter while preview pending failed or activated editor mode prematurely");
        setTextThroughProductionCommand(session.workspace, searchEdit, L"");
        if (SendMessageW(layerList, LB_GETCOUNT, 0, 0) < 2 || hasVisibleStyle(textEdit))
            throw std::runtime_error("Clearing search filter while preview pending broke layer count or activated editor");

        SendMessageW(layerList, LB_SETCURSEL, 0, 0);
        sendCommand(session.workspace, kToolTextControlId, BN_CLICKED, toolText);
        if (hasVisibleStyle(textEdit))
            throw std::runtime_error("Tool command while initial preview pending was not ignored");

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
            !IsWindowEnabled(toolText) || !IsWindowEnabled(toolImage) ||
            !IsWindowEnabled(toolTransform) || !IsWindowEnabled(toolBatch) ||
            !IsWindowEnabled(closeButton)) {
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

int RunCoreSelfTest(bool includeGui){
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
    auto rasterReport = rd.saveAs(rout, [](const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
        assert(!rgb.empty() && w > 0 && h > 0);
        return std::vector<uint8_t>{0xff,0xd8,0xff,0xd9};
    });
    assert(rasterReport.thumbnail_refreshed);
    auto rd2=psdtext::Document::load(rout);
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
    if (includeGui) return RunPsdGuiSelfTest();
    std::cout << "psd_text_core core self-test OK\n";
    return 0;
}

int RunPsdGuiSelfTest() {
    if (!runPsdQuickEditUiHistoryRegression()) return 1;
    if (!runPsdQuickEditInitialPreviewPendingRegression()) return 1;
    std::cout << "psd_text_core UI lifecycle self-test OK\n";
    return 0;
}

int RunFullSelfTest() { return RunCoreSelfTest(true); }
int wmain(int argc, wchar_t** argv) {
    if (argc == 1) return RunFullSelfTest();
    if (argc == 2 && std::wstring(argv[1]) == L"--core") return RunCoreSelfTest(false);
    if (argc == 2 && std::wstring(argv[1]) == L"--gui") return RunPsdGuiSelfTest();
    if (argc == 3 && std::wstring(argv[1]) == L"--inspect-real") {
        try {
            return InspectRealPsd(std::filesystem::path(argv[2]));
        } catch (...) {
            std::wcerr << L"PSD_INSPECT status=failed\n";
            return 1;
        }
    }
    std::wcerr << L"usage: QiewerPsdQuickEditTests [--core|--gui|--inspect-real <psd-path>]\n";
    return 2;
}
