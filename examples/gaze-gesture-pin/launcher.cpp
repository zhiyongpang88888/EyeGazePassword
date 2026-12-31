#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <array>
#include <string>

namespace {

int show_error(const wchar_t* message) {
    MessageBoxW(nullptr, message, L"眼控密码", MB_OK | MB_ICONERROR);
    return 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
    std::array<wchar_t, 32768> module_path{};
    const DWORD length = GetModuleFileNameW(nullptr, module_path.data(), module_path.size());
    if (length == 0 || length == module_path.size()) {
        return show_error(L"无法找到启动程序所在的文件夹。");
    }

    const std::wstring executable(module_path.data(), length);
    const auto separator = executable.find_last_of(L"\\/");
    if (separator == std::wstring::npos) {
        return show_error(L"无法找到启动程序所在的文件夹。");
    }
    const auto folder = executable.substr(0, separator + 1);
    const auto python = folder + L".venv\\Scripts\\pythonw.exe";
    const auto script = folder + L"app.py";
    if (GetFileAttributesW(python.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return show_error(L"缺少项目的 Python 环境，请先运行同一文件夹中的 setup.bat。");
    }
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return show_error(L"缺少 app.py。请将启动程序放回眼控密码项目文件夹。");
    }

    std::wstring command = L"\"" + python + L"\" -B \"" + script + L"\"";
    if (arguments && *arguments) {
        command += L" ";
        command += arguments;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(python.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.c_str(), &startup, &process)) {
        return show_error(L"无法启动眼控密码。可运行 run.bat 查看具体错误。");
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return 0;
}
