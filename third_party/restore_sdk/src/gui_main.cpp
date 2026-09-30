#include "restore_engine.h"
#include "restore_pipeline.h"

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {
constexpr const char* kEngineVersion = "0.2.7-stage3-gate-candidate";
constexpr UINT WM_APP_STATUS = WM_APP + 1;
constexpr UINT WM_APP_PROGRESS = WM_APP + 2;
constexpr UINT WM_APP_PREVIEW = WM_APP + 3;
constexpr UINT WM_APP_FINISHED = WM_APP + 4;
constexpr int IDC_BACKEND = 1001;
constexpr int IDC_PROGRESS = 1002;
constexpr int IDC_STATUS = 1003;
constexpr int IDC_SKIN = 1004;
constexpr int IDC_DENOISE = 1005;

HWND g_hwnd = nullptr;
HWND g_backend = nullptr;
HWND g_skin = nullptr;
HWND g_denoise = nullptr;
HWND g_progress = nullptr;
HWND g_status = nullptr;
HFONT g_font = nullptr;
std::atomic_bool g_busy{false};
std::mutex g_preview_mutex;
cv::Mat g_original_preview;
cv::Mat g_result_preview;
std::wstring g_preview_name;

std::string pathUtf8(const fs::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}
std::wstring widenUtf8(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return std::wstring(s.begin(), s.end());
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}
void postStatus(std::wstring text) {
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_STATUS, 0, reinterpret_cast<LPARAM>(new std::wstring(std::move(text))));
}
bool supported(const fs::path& p) {
    std::wstring ext = p.extension().wstring();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return ext == L".jpg" || ext == L".jpeg" || ext == L".png" || ext == L".bmp" || ext == L".tif" || ext == L".tiff" || ext == L".webp";
}
cv::Mat makePreview(const cv::Mat& bgr) {
    if (bgr.empty()) return {};
    cv::Mat resized;
    const int max_side = std::max(bgr.cols, bgr.rows);
    if (max_side > 1600) {
        const double s = 1600.0 / static_cast<double>(max_side);
        cv::resize(bgr, resized, cv::Size(), s, s, cv::INTER_AREA);
    } else resized = bgr;
    cv::Mat bgra;
    if (resized.channels() == 4) bgra = resized.clone();
    else cv::cvtColor(resized, bgra, cv::COLOR_BGR2BGRA);
    return bgra;
}
void setPreview(const fs::path& path, const cv::Mat& original, const cv::Mat& result) {
    std::lock_guard<std::mutex> lock(g_preview_mutex);
    g_preview_name = path.filename().wstring();
    if (!original.empty()) g_original_preview = makePreview(original);
    if (result.empty()) g_result_preview.release(); else g_result_preview = makePreview(result);
    PostMessageW(g_hwnd, WM_APP_PREVIEW, 0, 0);
}
std::string csvEscape(const std::string& s) {
    if (s.find_first_of(",\"\n\r") == std::string::npos) return s;
    std::string o = "\"";
    for (char c : s) o += c == '"' ? "\"\"" : std::string(1, c);
    return o + '"';
}
void appendLog(const fs::path& out_dir, const fs::path& input, const fs::path& output,
               const restore::ProcessStats& s, const std::string& status, const std::string& error) {
    const fs::path log = out_dir / "restore_results.csv";
    static constexpr const char* hdr = "engine_version,file,status,backend,device,mode,megapixels,color_branch,load_ms,analysis_ms,compose_ms,tone_ms,wb_ms,scene_ms,density_ms,skin_ms,gamut_ms,chroma_nr_ms,encode_ms,total_ms,exact_skin_active,skin_residual_active,skin_active,skin_mode,skin_coverage,skin_max_dab,skin_anchors,scene_mode,scene_coverage,scene_strength,global_cast_conf,severe_cast_score,wb_applied_mag_p80,wb_applied_mag_p95,chroma_nr_active,chroma_nr_strength,chroma_noise_p90,chroma_guide_luma_noise_p90,chroma_guide_dark_fraction,chroma_y_plane_preserved,output,error";
    std::error_code ec;
    bool need_header = !fs::exists(log, ec) || fs::file_size(log, ec) == 0;
    std::ofstream f(log, std::ios::binary | std::ios::app);
    if (!f) return;
    if (need_header) f << hdr << '\n';
    f << kEngineVersion << ',' << csvEscape(pathUtf8(input.filename())) << ',' << status << ','
      << csvEscape(s.backend_used) << ',' << csvEscape(s.device_name) << ',' << csvEscape(s.mode) << ','
      << std::fixed << std::setprecision(4) << s.megapixels << ',' << csvEscape(s.color_branch) << ','
      << std::setprecision(3) << s.load_ms << ',' << s.analysis_ms << ',' << s.compose_ms << ',' << s.tone_ms << ',' << s.wb_ms << ',' << s.scene_ms << ','
      << s.density_ms << ',' << s.skin_ms << ',' << s.gamut_ms << ',' << s.chroma_nr_ms << ',' << s.encode_ms << ',' << s.total_ms << ','
      << (s.exact_skin_active ? 1 : 0) << ',' << (s.skin_residual_active ? 1 : 0) << ','
      << (s.skin_active ? 1 : 0) << ',' << csvEscape(s.skin_mode) << ',' << std::setprecision(6) << s.skin_coverage << ',' << s.skin_max_dab << ',' << s.skin_anchors << ','
      << csvEscape(s.scene_mode) << ',' << s.scene_coverage << ',' << s.scene_strength << ','
      << s.color.global_cast_conf << ',' << s.color.severe_cast_score << ','
      << s.color.wb_applied_mag_p80 << ',' << s.color.wb_applied_mag_p95 << ','
      << (s.chroma_nr_active ? 1 : 0) << ',' << s.chroma_nr_strength << ',' << s.chroma_noise_p90 << ','
      << s.chroma_guide_luma_noise_p90 << ',' << s.chroma_guide_dark_fraction << ',' << (s.chroma_y_plane_preserved ? 1 : 0) << ','
      << csvEscape(pathUtf8(output)) << ',' << csvEscape(error) << '\n';
}


void appendStageTrace(const fs::path& out_dir, const fs::path& input, const char* stage) {
    try {
        fs::create_directories(out_dir);
        std::ofstream f(out_dir / "restore_stage_trace.log", std::ios::binary | std::ios::app);
        if (!f) return;
        const auto now = std::chrono::system_clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count();
        f << ms << ',' << csvEscape(pathUtf8(input.filename())) << ',' << (stage ? stage : "") << '\n';
        f.flush();
    } catch (...) {}
}

fs::path executableDir() {
    std::wstring buf(32768, L'\0');
    const DWORD n=GetModuleFileNameW(nullptr,buf.data(),static_cast<DWORD>(buf.size()));
    if(n==0 || n>=buf.size()) return fs::current_path();
    buf.resize(n); return fs::path(buf).parent_path();
}

void worker(std::vector<fs::path> files, restore::Backend requested, bool skin_enabled, bool chroma_enabled) {
    std::string backend_used, device_name, error;
    if (!restore::configureBackend(requested, backend_used, device_name, error)) {
        postStatus(L"后端初始化失败：" + widenUtf8(error));
        g_busy = false; PostMessageW(g_hwnd, WM_APP_FINISHED, 0, 0); return;
    }
    restore::ProductionSettings production_settings;
    production_settings.backend = requested;
    production_settings.enable_skin_v5 = true;
    (void)skin_enabled;
    production_settings.enable_chroma_only = chroma_enabled;
    production_settings.enable_scene = true;
    production_settings.enable_gamut_guard = true;
    production_settings.enable_large_mp_scheduler = true;
    production_settings.cascade_root = executableDir() / L"haarcascades";

    restore::Options save_options;
    save_options.backend = requested;
    save_options.preserve_metadata = true;
    save_options.copy_original = true;

    int ok_count = 0;
    struct PerImageBackendCleanup {
        ~PerImageBackendCleanup() { restore::releaseBackendCaches(); }
    };
    for (size_t i = 0; i < files.size(); ++i) {
        // Construct this before image Mats so their destructors run first; then flush only
        // OpenCL reserved buffers. All continue/failure paths are covered by RAII.
        PerImageBackendCleanup backend_cleanup;
        const auto total0 = Clock::now();
        const fs::path& path = files[i];
        PostMessageW(g_hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(i), static_cast<LPARAM>(files.size()));
        std::wstringstream ss; ss << L"处理中 " << (i + 1) << L"/" << files.size() << L"  " << path.filename().wstring(); postStatus(ss.str());

        restore::ProcessStats st; st.backend_used = backend_used; st.device_name = device_name;
        restore::SourceMetadata metadata;
        const fs::path trace_out_dir = path.parent_path() / "restore_cpp_output";
        production_settings.stage_callback = [path, trace_out_dir](const char* stage) {
            appendStageTrace(trace_out_dir, path, stage);
            std::wstringstream stage_text;
            stage_text << L"处理中  " << path.filename().wstring() << L"  |  " << widenUtf8(stage ? stage : "");
            postStatus(stage_text.str());
        };
        cv::Mat img;
        auto t = Clock::now();
        if (!restore::loadImage(path, img, metadata, error)) {
            const fs::path out_dir = path.parent_path() / "restore_cpp_output"; fs::create_directories(out_dir);
            st.load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
            st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
            appendLog(out_dir, path, {}, st, "failed", error); continue;
        }
        st.load_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        setPreview(path, img, {});
        restore::ProductionDiagnostics production;
        cv::Mat out = restore::processProductionImage(img, metadata, production_settings, st, production, error);
        if (out.empty()) {
            const fs::path out_dir = path.parent_path() / "restore_cpp_output"; fs::create_directories(out_dir);
            st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
            appendLog(out_dir, path, {}, st, "failed", error); continue;
        }

        const fs::path out_dir = path.parent_path() / "restore_cpp_output"; fs::create_directories(out_dir);
        std::wstring ext = path.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c){ return static_cast<wchar_t>(std::towlower(c)); });
        const fs::path out_path = out_dir / fs::path(path.stem().wstring() + L"__restore_v0207.jpg");
        t = Clock::now();
        error.clear();
        const bool saved_result = restore::saveImagePreservingMetadata(path, out_path, out, metadata, save_options, error);
        st.encode_ms = std::chrono::duration<double, std::milli>(Clock::now() - t).count();
        bool copied = false;
        if (saved_result) {
            std::error_code copy_ec, eq_ec;
            const fs::path copy_path = out_dir / path.filename();
            copied = fs::exists(copy_path, eq_ec) && fs::equivalent(path, copy_path, eq_ec) && !eq_ec;
            if (!copied) { fs::copy_file(path, copy_path, fs::copy_options::overwrite_existing, copy_ec); copied = !copy_ec; }
            if (copy_ec && error.empty()) error = "result saved; original copy failed: " + copy_ec.message();
        }
        st.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - total0).count();
        appendLog(out_dir, path, out_path, st, (saved_result && copied) ? "ok" : "failed", error);
        if (!(saved_result && copied)) continue;
        ++ok_count;
        setPreview(path, img, out);
        std::wstringstream done;
        done << L"完成  " << path.filename().wstring() << L"  |  " << widenUtf8(st.mode)
             << L"  |  " << std::fixed << std::setprecision(0) << st.total_ms << L" ms"
             << L"  |  " << widenUtf8(st.backend_used);
        postStatus(done.str());
    }
    PostMessageW(g_hwnd, WM_APP_PROGRESS, static_cast<WPARAM>(files.size()), static_cast<LPARAM>(files.size()));
    std::wstringstream summary; summary << L"批处理完成：" << ok_count << L"/" << files.size() << L"。结果保存在 restore_cpp_output。"; postStatus(summary.str());
    g_busy = false; PostMessageW(g_hwnd, WM_APP_FINISHED, 0, 0);
}

void startFiles(std::vector<fs::path> files) {
    std::vector<fs::path> expanded;
    for (const auto& p : files) {
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            for (const auto& e : fs::directory_iterator(p, ec)) if (!ec && e.is_regular_file() && supported(e.path())) expanded.push_back(e.path());
        } else if (supported(p)) expanded.push_back(p);
    }
    if (expanded.empty()) { SetWindowTextW(g_status, L"没有可处理的图片。支持 JPG / PNG / BMP / TIFF / WebP。"); return; }
    std::sort(expanded.begin(), expanded.end());
    if (g_busy.exchange(true)) { SetWindowTextW(g_status, L"当前正在处理，请等待完成后再拖入。"); return; }
    restore::Backend backend = restore::Backend::Auto;
    const int sel = static_cast<int>(SendMessageW(g_backend, CB_GETCURSEL, 0, 0));
    if (sel == 1) backend = restore::Backend::GPUOpenCL; else if (sel == 2) backend = restore::Backend::CPU;
    const bool skin = SendMessageW(g_skin, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool chroma = SendMessageW(g_denoise, BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(g_backend, FALSE); EnableWindow(g_skin, FALSE); EnableWindow(g_denoise, FALSE);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, static_cast<LPARAM>(expanded.size())); SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    std::thread(worker, std::move(expanded), backend, skin, chroma).detach();
}

void paintMat(HDC dc, const RECT& r, const cv::Mat& bgra) {
    HBRUSH panel = CreateSolidBrush(RGB(29,31,34)); FillRect(dc, &r, panel); DeleteObject(panel);
    if (bgra.empty()) return;
    const double sx = static_cast<double>(r.right-r.left-18)/bgra.cols, sy = static_cast<double>(r.bottom-r.top-18)/bgra.rows;
    const double scale = std::max(0.01, std::min(sx,sy));
    const int w = std::max(1, static_cast<int>(std::lround(bgra.cols*scale))), h = std::max(1, static_cast<int>(std::lround(bgra.rows*scale)));
    const int x = r.left + ((r.right-r.left)-w)/2, y = r.top + ((r.bottom-r.top)-h)/2;
    BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bmi.bmiHeader.biWidth=bgra.cols; bmi.bmiHeader.biHeight=-bgra.rows;
    bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
    SetStretchBltMode(dc, HALFTONE);
    StretchDIBits(dc,x,y,w,h,0,0,bgra.cols,bgra.rows,bgra.data,&bmi,DIB_RGB_COLORS,SRCCOPY);
}
void layout(HWND h) {
    RECT rc{}; GetClientRect(h,&rc); const int w=rc.right, hh=rc.bottom;
    MoveWindow(g_backend,88,22,140,28,TRUE); MoveWindow(g_skin,236,24,110,24,TRUE); MoveWindow(g_denoise,354,24,130,24,TRUE);
    MoveWindow(g_progress,490,25,std::max(100,w-510),20,TRUE); MoveWindow(g_status,20,std::max(0,hh-48),std::max(100,w-40),28,TRUE);
}

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM w, LPARAM l) {
    switch(msg) {
    case WM_CREATE: {
        DragAcceptFiles(h, TRUE);
        g_font = CreateFontW(-18,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Microsoft YaHei UI");
        CreateWindowW(L"STATIC",L"处理后端",WS_CHILD|WS_VISIBLE,20,24,66,24,h,nullptr,nullptr,nullptr);
        g_backend=CreateWindowW(L"COMBOBOX",L"",WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,88,22,140,120,h,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BACKEND)),nullptr,nullptr);
        SendMessageW(g_backend,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"自动（优先 GPU）")); SendMessageW(g_backend,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"GPU / OpenCL")); SendMessageW(g_backend,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"CPU")); SendMessageW(g_backend,CB_SETCURSEL,0,0);
        g_skin=CreateWindowW(L"BUTTON",L"Skin v5 最终肤色（自动）",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,236,24,110,24,h,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SKIN)),nullptr,nullptr); SendMessageW(g_skin,BM_SETCHECK,BST_CHECKED,0); EnableWindow(g_skin,FALSE);
        g_denoise=CreateWindowW(L"BUTTON",L"彩噪修复（仅 Cr/Cb）",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,354,24,130,24,h,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DENOISE)),nullptr,nullptr); SendMessageW(g_denoise,BM_SETCHECK,BST_CHECKED,0);
        g_progress=CreateWindowExW(0,PROGRESS_CLASSW,L"",WS_CHILD|WS_VISIBLE,490,25,400,20,h,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROGRESS)),nullptr,nullptr);
        g_status=CreateWindowW(L"STATIC",L"拖入图片或文件夹开始。最终阶段仅做 Python V13 Chroma-only；Y 不参与降噪。",WS_CHILD|WS_VISIBLE|SS_LEFT,20,540,800,28,h,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)),nullptr,nullptr);
        for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(g_font),TRUE);
        return 0;
    }
    case WM_SIZE: layout(h); InvalidateRect(h,nullptr,FALSE); return 0;
    case WM_DROPFILES: {
        HDROP drop=reinterpret_cast<HDROP>(w); const UINT count=DragQueryFileW(drop,0xFFFFFFFF,nullptr,0); std::vector<fs::path> files; files.reserve(count);
        for(UINT i=0;i<count;++i){UINT len=DragQueryFileW(drop,i,nullptr,0);std::wstring p(static_cast<size_t>(len)+1,L'\0');DragQueryFileW(drop,i,p.data(),len+1);p.resize(len);files.emplace_back(p);} DragFinish(drop); startFiles(std::move(files)); return 0;
    }
    case WM_APP_STATUS: { auto* text=reinterpret_cast<std::wstring*>(l); if(text){SetWindowTextW(g_status,text->c_str());delete text;} return 0; }
    case WM_APP_PROGRESS: SendMessageW(g_progress,PBM_SETRANGE32,0,l); SendMessageW(g_progress,PBM_SETPOS,w,0); return 0;
    case WM_APP_PREVIEW: InvalidateRect(h,nullptr,FALSE); return 0;
    case WM_APP_FINISHED: EnableWindow(g_backend,TRUE); EnableWindow(g_skin,FALSE); EnableWindow(g_denoise,TRUE); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc=BeginPaint(h,&ps); RECT rc{}; GetClientRect(h,&rc); HBRUSH bg=CreateSolidBrush(RGB(22,24,27));FillRect(dc,&rc,bg);DeleteObject(bg);
        SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(225,228,232));SelectObject(dc,g_font);TextOutW(dc,20,72,L"原图",2);TextOutW(dc,rc.right/2+10,72,L"Restore",7);
        RECT left{20,100,std::max<LONG>(30,rc.right/2-6),std::max<LONG>(130,rc.bottom-64)}; RECT right{std::max<LONG>(40,rc.right/2+6),100,std::max<LONG>(50,rc.right-20),std::max<LONG>(130,rc.bottom-64)};
        cv::Mat orig,result;std::wstring name;{std::lock_guard<std::mutex> lock(g_preview_mutex);orig=g_original_preview;result=g_result_preview;name=g_preview_name;}
        paintMat(dc,left,orig);paintMat(dc,right,result);
        if(orig.empty()){SetTextColor(dc,RGB(155,160,166));RECT tx=left;tx.left+=30;tx.right=right.right-30;tx.top+=80;DrawTextW(dc,L"将图片或文件夹拖入窗口\n支持批量处理",-1,&tx,DT_CENTER|DT_WORDBREAK|DT_NOPREFIX);}
        if(!name.empty()){SetTextColor(dc,RGB(170,175,181));RECT nr{20,rc.bottom-78,rc.right-20,rc.bottom-56};DrawTextW(dc,name.c_str(),-1,&nr,DT_CENTER|DT_END_ELLIPSIS|DT_SINGLELINE|DT_NOPREFIX);}
        EndPaint(h,&ps);return 0;
    }
    case WM_DESTROY: DragAcceptFiles(h,FALSE);if(g_font)DeleteObject(g_font);g_hwnd=nullptr;PostQuitMessage(0);return 0;
    default:return DefWindowProcW(h,msg,w,l);
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR,int show){
    INITCOMMONCONTROLSEX icc{sizeof(icc),ICC_PROGRESS_CLASS};InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{};wc.cbSize=sizeof(wc);wc.style=CS_HREDRAW|CS_VREDRAW;wc.lpfnWndProc=WndProc;wc.hInstance=instance;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);wc.lpszClassName=L"RestoreCppGuiWindow";
    if(!RegisterClassExW(&wc))return 1;
    g_hwnd=CreateWindowExW(0,wc.lpszClassName,L"RestoreCpp v0.2.7 - Golden-first V13 port",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,1120,760,nullptr,nullptr,instance,nullptr);
    if(!g_hwnd)return 2;ShowWindow(g_hwnd,show);UpdateWindow(g_hwnd);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);
}
