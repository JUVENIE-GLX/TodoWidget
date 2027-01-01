#include "window.hpp"

using namespace todo;

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int) {
    // One writer per data directory. A second shortcut click restores the
    // existing window. A portable copy in another directory stays independent.
    const wchar_t* failure = L"无法启动待办。请检查程序目录的访问权限。";
    try {
        auto dir = dataDirectory();
        auto lower = dir;
        CharLowerBuffW(lower.data(), DWORD(lower.size()));
        std::wstring name = L"TodoWidget." + std::to_wstring(std::hash<std::wstring>{}(lower));
        Handle mutex(CreateMutexW(nullptr, FALSE, (L"Local\\" + name).c_str()));
        if (!mutex) throw std::runtime_error("Instance lock");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            for (int i = 0; i < 100; ++i) {
                if (auto hwnd = FindWindowW(name.c_str(), nullptr)) {
                    DWORD pid = 0;
                    GetWindowThreadProcessId(hwnd, &pid);
                    AllowSetForegroundWindow(pid);
                    PostMessageW(hwnd, restoreRequest, 0, 0);
                    return 0;
                }
                Sleep(10);
            }
            return 1;
        }
        failure = L"无法打开待办。请检查 todo_data.json 和 todo_settings.json 的内容及文件权限。"
                  L"\n原文件不会被空列表覆盖。";
        Widget app(dir);
        return app.run(instance, name);
    } catch (const std::exception&) {
        MessageBoxW(nullptr, failure, L"待办", MB_OK | MB_ICONERROR);
        return 1;
    }
}
