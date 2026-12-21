#include "ui.hpp"

#include "imgui.h"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

#include <d3d11.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windows.h>

#include <memory>
#include <stdexcept>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace nhoe {
bool read_live(const fs::path& path,void* data,unsigned size) {
    HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (file==INVALID_HANDLE_VALUE) return false;
    DWORD bytes{};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok=GetFileInformationByHandle(file,&info) && !info.nFileSizeHigh && info.nFileSizeLow==size &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) &&
        ReadFile(file,data,size,&bytes,nullptr) && bytes==size;
    CloseHandle(file);
    return ok;
}
namespace {

struct ReleaseCom {
    template<class Interface>
    void operator()(Interface* value) const { value->Release(); }
};
template<class Interface>
using Com = std::unique_ptr<Interface, ReleaseCom>;

constexpr wchar_t window_class[] = L"EDUP-NHOE-Installer";
HWND window = nullptr;
UINT resize_width = 0;
UINT resize_height = 0;
float pending_dpi_scale = 0.0f;

LRESULT CALLBACK window_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, message, wparam, lparam)) {
        return 1;
    }
    switch (message) {
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        limits->ptMinTrackSize.x = 525;
        limits->ptMinTrackSize.y = 420;
        return 0;
    }
    case WM_SIZE:
        if (wparam != SIZE_MINIMIZED) {
            resize_width = LOWORD(lparam);
            resize_height = HIWORD(lparam);
        }
        return 0;
    case WM_DPICHANGED: {
        pending_dpi_scale = static_cast<float>(HIWORD(wparam)) / 96.0f;
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

Com<ID3D11RenderTargetView> render_target(IDXGISwapChain* swap, ID3D11Device* device) {
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&texture)))) {
        throw std::runtime_error("Cannot access the installer window buffer.");
    }
    const Com<ID3D11Texture2D> backbuffer(texture);
    ID3D11RenderTargetView* output = nullptr;
    if (FAILED(device->CreateRenderTargetView(backbuffer.get(), nullptr, &output))) {
        throw std::runtime_error("Cannot create the installer window renderer.");
    }
    return Com<ID3D11RenderTargetView>(output);
}

} // namespace

fs::path choose_path(bool folder, const fs::path& initial) {
    IFileOpenDialog* file_dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&file_dialog)))) {
        throw std::runtime_error("Cannot open the Windows file picker.");
    }
    const Com<IFileOpenDialog> dialog(file_dialog);
    DWORD options = 0;
    if (FAILED(dialog->GetOptions(&options)) ||
        FAILED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                                  (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST)))) {
        throw std::runtime_error("Cannot configure the Windows file picker.");
    }
    dialog->SetTitle(folder ? L"Choose the Elite Dangerous folder" : L"Choose a release ZIP");
    if (!folder) {
        const COMDLG_FILTERSPEC type = {L"Release ZIPs", L"*.zip"};
        dialog->SetFileTypes(1, &type);
    }
    if (!initial.empty()) {
        auto preferred = initial;
        preferred.make_preferred();
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(preferred.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            const Com<IShellItem> start(item);
            dialog->SetFolder(start.get());
        }
    }
    const auto shown = dialog->Show(window);
    if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        return {};
    }
    IShellItem* item = nullptr;
    if (FAILED(shown) || FAILED(dialog->GetResult(&item))) {
        throw std::runtime_error("Cannot read the folder picker selection.");
    }
    const Com<IShellItem> selection(item);
    wchar_t* name = nullptr;
    if (FAILED(selection->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
        throw std::runtime_error("Choose a local file or folder.");
    }
    const fs::path path(name);
    CoTaskMemFree(name);
    return path;
}

static void open_on_desktop(const wchar_t* target, const char* error) {
    const auto result = ShellExecuteW(window, L"open", target, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        throw std::runtime_error(error);
    }
}

void open_path(const fs::path& path) {
    open_on_desktop(path.c_str(), "Cannot open this file or folder in the desktop.");
}

void open_url(const char* url) {
    const auto target = fs::u8path(url);
    open_on_desktop(target.c_str(), "Cannot open the guide in your browser.");
}

bool portable_installer() {
    const auto exe = executable_path();
    if (!plain_file(exe) || (GetFileAttributesW(exe.c_str()) & FILE_ATTRIBUTE_READONLY)) return false;
    const auto folder = CreateFileW(exe.parent_path().c_str(), FILE_ADD_FILE,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (folder == INVALID_HANDLE_VALUE) return false;
    CloseHandle(folder);
    return true;
}

void restart_installer(const std::string& bytes, const std::string&) {
    const auto image = inspect_pe_bytes(bytes);
    const auto exe = executable_path();
    if (!image.x64 || image.dll || !portable_installer())
        throw std::runtime_error("Expected a portable Windows installer.");
    const auto hash = digest_file(exe);
    const auto previous = exe.parent_path() / (".edup-nhoe-" + hash + ".old");

    // Keep the running image available for rollback until the new process starts.
    const bool stale = plain_file(previous) && digest_file(previous) == hash;
    if (!MoveFileExW(exe.c_str(), previous.c_str(), stale ? MOVEFILE_REPLACE_EXISTING : 0))
        throw std::runtime_error("Cannot move the running installer. Close other copies and use a writable folder.");
    try {
        atomic_write(exe, bytes);
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        SetEnvironmentVariableW(L"EDUP_NHOE_PREVIOUS_SHA256", fs::path(hash).c_str());
        std::wstring command = L"\"" + exe.wstring() + L"\"";
        const bool started = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                            exe.parent_path().c_str(), &startup, &process);
        SetEnvironmentVariableW(L"EDUP_NHOE_PREVIOUS_SHA256", nullptr);
        if (!started)
            throw std::runtime_error("Cannot restart the updated installer.");
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        PostQuitMessage(0);
    } catch (...) {
        if (!MoveFileExW(previous.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING))
            throw std::runtime_error("Restore the previous installer from " + utf8(previous));
        throw;
    }
}

int run_gui() {
    const auto hash = utf8(environment("EDUP_NHOE_PREVIOUS_SHA256"));
    if (is_digest(hash)) {
        SetEnvironmentVariableW(L"EDUP_NHOE_PREVIOUS_SHA256", nullptr);
        const auto previous = executable_path().parent_path() / (".edup-nhoe-" + hash + ".old");
        try {
            if (plain_file(previous) && digest_file(previous) == hash) {
                for (int i = 0; i < 40 && !DeleteFileW(previous.c_str()); ++i) Sleep(50);
            }
        } catch (...) {}
    }
    struct Ole {
        Ole() {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
                throw std::runtime_error("Cannot initialize the Windows file picker.");
            }
        }
        ~Ole() { CoUninitialize(); }
    } ole;
    const auto module = GetModuleHandleW(nullptr);
    ImGui_ImplWin32_EnableDpiAwareness();
    const auto scale = ImGui_ImplWin32_GetDpiScaleForMonitor(
        MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, window_message, 0, 0, module, nullptr,
                        LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, window_class, nullptr};
    if (!RegisterClassExW(&wc)) {
        throw std::runtime_error("Cannot register the installer window.");
    }
    window = CreateWindowExW(0, window_class, L"EDUP-NHOE Installer", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, static_cast<int>(1080 * scale), static_cast<int>(770 * scale),
        nullptr, nullptr, module, nullptr);
    if (!window) {
        UnregisterClassW(window_class, module);
        throw std::runtime_error("Cannot open the installer window.");
    }
    struct WindowCleanup {
        HINSTANCE module;
        ~WindowCleanup() {
            if (IsWindow(window)) {
                DestroyWindow(window);
            }
            UnregisterClassW(window_class, module);
        }
    } cleanup{module};

    DXGI_SWAP_CHAIN_DESC swap_desc{};
    swap_desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swap_desc.BufferCount = 2;
    swap_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swap_desc.OutputWindow = window;
    swap_desc.SampleDesc.Count = 1;
    swap_desc.Windowed = TRUE;
    swap_desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* swap_raw = nullptr;
    ID3D11Device* device_raw = nullptr;
    ID3D11DeviceContext* context_raw = nullptr;
    const auto create = [&](D3D_DRIVER_TYPE driver) {
        return D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
            &swap_desc, &swap_raw, &device_raw, nullptr, &context_raw);
    };
    if (FAILED(create(D3D_DRIVER_TYPE_HARDWARE)) && FAILED(create(D3D_DRIVER_TYPE_WARP))) {
        throw std::runtime_error("Cannot initialize the DirectX renderer.");
    }
    const Com<IDXGISwapChain> swap(swap_raw);
    const Com<ID3D11Device> device(device_raw);
    const Com<ID3D11DeviceContext> context(context_raw);
    auto target = render_target(swap.get(), device.get());

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    configure_ui(scale);
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(device.get(), context.get());
    ShowWindow(window, SW_SHOWDEFAULT);
    UpdateWindow(window);
    bool done = false;
    while (!done) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            done |= message.message == WM_QUIT;
        }
        if (done) {
            break;
        }
        if (IsIconic(window)) {
            Sleep(25);
            continue;
        }
        if (resize_width && resize_height) {
            context->OMSetRenderTargets(0, nullptr, nullptr);
            target.reset();
            if (FAILED(swap->ResizeBuffers(0, resize_width, resize_height, DXGI_FORMAT_UNKNOWN, 0))) {
                throw std::runtime_error("Cannot resize the installer window.");
            }
            target = render_target(swap.get(), device.get());
            resize_width = resize_height = 0;
        }
        if (pending_dpi_scale > 0.0f) {
            ImGui_ImplDX11_InvalidateDeviceObjects();
            rescale_ui(pending_dpi_scale);
            ImGui_ImplDX11_CreateDeviceObjects();
            pending_dpi_scale = 0.0f;
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        render_ui();
        ImGui::Render();
        auto* view = target.get();
        constexpr float clear[4]{0.063f, 0.102f, 0.145f, 1.0f};
        context->OMSetRenderTargets(1, &view, nullptr);
        context->ClearRenderTargetView(view, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (swap->Present(1, 0) == DXGI_STATUS_OCCLUDED) {
            Sleep(25);
        }
    }
    shutdown_ui();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    return 0;
}
} // namespace nhoe
