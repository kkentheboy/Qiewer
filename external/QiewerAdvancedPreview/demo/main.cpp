#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <shellapi.h>
#include <objbase.h>
#include <qiewer_preview/preview_session.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <filesystem>

using namespace qiewer::preview;
namespace fs = std::filesystem;
static constexpr UINT WM_APP_PREPARED = WM_APP + 31;

struct WorkerResult {
    std::uint64_t generation = 0;
    std::wstring path;
    std::wstring error;
    PreparedPreview prepared;
    bool ok = false;
};
struct HarnessState {
    PreviewSession session;
    std::wstring path;
    PreviewProbeResult probe;
    std::atomic<std::uint64_t> generation{0};
    bool loading = false;
    bool left = false, right = false, light = false;
    POINT last{};
};
static HarnessState g;
static std::mutex workersMutex;
static std::condition_variable workersCv;
static int workers = 0;
static std::atomic<bool> shuttingDown{false};

template<class Fn> static bool Launch(Fn&& fn) {
    { std::lock_guard<std::mutex> lock(workersMutex); ++workers; }
    try {
        std::thread([job=std::forward<Fn>(fn)]() mutable {
            try { job(); } catch (...) {}
            { std::lock_guard<std::mutex> lock(workersMutex); --workers; }
            workersCv.notify_all();
        }).detach();
        return true;
    } catch (...) {
        { std::lock_guard<std::mutex> lock(workersMutex); --workers; }
        workersCv.notify_all();
        return false;
    }
}
static void WaitWorkers() { std::unique_lock<std::mutex> lock(workersMutex); workersCv.wait(lock,[]{return workers==0;}); }

static void Title(HWND hwnd) {
    std::wstring t=L"Qiewer PreviewCore Harness 0.3.1";
    if (!g.path.empty()) {
        t += L"  —  " + fs::path(g.path).filename().wstring();
        if (g.loading) t += L"  —  loading…";
        else if (g.session.ActiveMode()==AdvancedPreviewMode::Model3D) t += L"  —  Model3D";
        else if (g.session.ActiveMode()==AdvancedPreviewMode::PbrMaterial) t += L"  —  PBR";
        else if (g.session.ActiveMode()==AdvancedPreviewMode::Hdr360) t += L"  —  HDR360";
        else if (g.session.Presentation()==SessionPresentation::BrowsePreview2D) t += L"  —  Preview2D";
    } else t += L"  —  drop/open a supported file";
    SetWindowTextW(hwnd,t.c_str());
}

static void StartOpen(HWND hwnd,const std::wstring& path) {
    auto ext=ProbeExtensionOnly(path);
    if (!ext.browseable) { MessageBoxW(hwnd,L"Unsupported file.",L"Harness",MB_ICONINFORMATION); return; }
    const auto gen=++g.generation; g.path=path; g.probe=ProbeFileLightweight(path); g.loading=true; g.session.ClearForNavigation(); Title(hwnd);
    Launch([hwnd,path,gen,probe=g.probe] {
        HRESULT co=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        auto r=std::make_unique<WorkerResult>(); r->generation=gen; r->path=path;
        try {
            AdvancedPreviewMode mode=AdvancedPreviewMode::None;
            if (HasCapability(probe.capabilities,PreviewCapability::Model3D)) mode=AdvancedPreviewMode::Model3D;
            else if (HasCapability(probe.capabilities,PreviewCapability::Hdr360)) mode=AdvancedPreviewMode::Hdr360;
            else if (HasCapability(probe.capabilities,PreviewCapability::PbrMaterial)) mode=AdvancedPreviewMode::PbrMaterial;
            if (mode!=AdvancedPreviewMode::None) r->ok=g.session.PrepareAdvanced(path,gen,mode,r->prepared,r->error);
            else r->ok=g.session.PrepareBrowse2D(path,gen,r->prepared,r->error);
        } catch (...) { r->ok=false; r->error=L"Unexpected load failure."; }
        if (!shuttingDown.load()) { auto* raw=r.release(); if(!PostMessageW(hwnd,WM_APP_PREPARED,0,reinterpret_cast<LPARAM>(raw))) delete raw; }
        if (SUCCEEDED(co)) CoUninitialize();
    });
}

static void OpenDialog(HWND hwnd) {
    wchar_t path[32768]{}; OPENFILENAMEW o{}; o.lStructSize=sizeof(o);o.hwndOwner=hwnd;o.lpstrFile=path;o.nMaxFile=_countof(path);
    o.lpstrFilter=L"Preview files\0*.fbx;*.obj;*.stl;*.glb;*.gltf;*.exr;*.hdr;*.pic;*.tga;*.dds;*.png;*.jpg;*.jpeg;*.tif;*.tiff\0All files\0*.*\0";
    o.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_EXPLORER;
    if(GetOpenFileNameW(&o)) StartOpen(hwnd,path);
}

static LRESULT CALLBACK WndProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE:{std::wstring e;if(!g.session.Initialize(hwnd,e)){MessageBoxW(hwnd,e.c_str(),L"D3D11",MB_ICONERROR);return -1;}DragAcceptFiles(hwnd,TRUE);Title(hwnd);return 0;}
    case WM_APP_PREPARED:{std::unique_ptr<WorkerResult> r(reinterpret_cast<WorkerResult*>(lp));if(r&&r->generation==g.generation.load()&&!shuttingDown.load()){g.loading=false;if(r->ok)g.session.Commit(std::move(r->prepared),r->generation,g.path);else MessageBoxW(hwnd,r->error.c_str(),L"Open failed",MB_ICONERROR);Title(hwnd);InvalidateRect(hwnd,nullptr,FALSE);}return 0;}
    case WM_SIZE:if(wp!=SIZE_MINIMIZED)g.session.Resize(LOWORD(lp),HIWORD(lp));return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PAINT:{PAINTSTRUCT ps;BeginPaint(hwnd,&ps);g.session.Render();EndPaint(hwnd,&ps);return 0;}
    case WM_DROPFILES:{HDROP h=(HDROP)wp;wchar_t p[32768]{};if(DragQueryFileW(h,0,p,_countof(p)))StartOpen(hwnd,p);DragFinish(h);return 0;}
    case WM_MOUSEWHEEL:g.session.Zoom((float)GET_WHEEL_DELTA_WPARAM(wp));InvalidateRect(hwnd,nullptr,FALSE);return 0;
    case WM_LBUTTONDOWN:g.light=g.session.ActiveMode()!=AdvancedPreviewMode::Hdr360&&((wp&MK_SHIFT)!=0);g.left=!g.light;g.last={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};SetCapture(hwnd);return 0;
    case WM_RBUTTONDOWN:g.right=true;g.last={GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};SetCapture(hwnd);return 0;
    case WM_LBUTTONUP:g.left=g.light=false;if(!g.right)ReleaseCapture();return 0;
    case WM_RBUTTONUP:g.right=false;if(!g.left&&!g.light)ReleaseCapture();return 0;
    case WM_MOUSEMOVE:if(g.left||g.right||g.light){POINT p{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};float dx=(float)(p.x-g.last.x),dy=(float)(p.y-g.last.y);g.last=p;if(g.light)g.session.OrbitLight(dx,dy);else if(g.left)g.session.Orbit(dx,dy);if(g.right)g.session.Pan(dx,dy);InvalidateRect(hwnd,nullptr,FALSE);}return 0;
    case WM_LBUTTONDBLCLK:g.session.FocusAtScreen(GET_X_LPARAM(lp),GET_Y_LPARAM(lp));InvalidateRect(hwnd,nullptr,FALSE);return 0;
    case WM_KEYDOWN:
        if((GetKeyState(VK_CONTROL)&0x8000)&&wp=='O'){OpenDialog(hwnd);return 0;}
        if(wp=='F'){g.session.Execute(PreviewCommand::Fit);InvalidateRect(hwnd,nullptr,FALSE);return 0;}
        if(wp=='R'){g.session.Execute(PreviewCommand::Reset);InvalidateRect(hwnd,nullptr,FALSE);return 0;}
        if(wp=='V'){g.session.Execute(PreviewCommand::ToggleHdr360);InvalidateRect(hwnd,nullptr,FALSE);return 0;}
        if(wp=='1'||wp=='2'||wp=='3'){g.session.Execute(wp=='1'?PreviewCommand::ShapeSphere:wp=='2'?PreviewCommand::ShapePlane:PreviewCommand::ShapeCube);InvalidateRect(hwnd,nullptr,FALSE);return 0;}
        break;
    case WM_DESTROY:shuttingDown.store(true);++g.generation;WaitWorkers();g.session.ClearForNavigation();PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

int WINAPI wWinMain(HINSTANCE inst,HINSTANCE,LPWSTR cmd,int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSEXW wc{sizeof(wc)};wc.style=CS_HREDRAW|CS_VREDRAW|CS_DBLCLKS;wc.lpfnWndProc=WndProc;wc.hInstance=inst;wc.hCursor=LoadCursor(nullptr,IDC_ARROW);wc.lpszClassName=L"QiewerPreviewHarness";RegisterClassExW(&wc);
    HWND hwnd=CreateWindowExW(0,wc.lpszClassName,L"Qiewer PreviewCore Harness",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,1100,760,nullptr,nullptr,inst,nullptr);if(!hwnd)return 1;ShowWindow(hwnd,show);UpdateWindow(hwnd);
    if(cmd&&*cmd){std::wstring p=cmd;if(p.size()>1&&p.front()==L'"'&&p.back()==L'"')p=p.substr(1,p.size()-2);if(fs::exists(p))StartOpen(hwnd,p);}
    MSG m{};while(GetMessageW(&m,nullptr,0)>0){TranslateMessage(&m);DispatchMessageW(&m);}return (int)m.wParam;
}
