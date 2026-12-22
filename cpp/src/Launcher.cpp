#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <shellapi.h>

#include <string>
#include <vector>

namespace {
std::wstring quotedArgument(const std::wstring& argument) {
    if (argument.empty()) {
        return L"\"\"";
    }
    if (argument.find_first_of(L" \t\"") == std::wstring::npos) {
        return argument;
    }

    std::wstring quoted;
    quoted.push_back(L'"');
    std::size_t backslashes = 0;
    for (wchar_t character : argument) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'"') {
            quoted.append(backslashes * 2, L'\\');
            quoted.append(L"\\\"");
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(character);
        }
        backslashes = 0;
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

int fail(const wchar_t* message) {
    MessageBoxW(nullptr, message, L"Ipe Library", MB_OK | MB_ICONERROR);
    return 1;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::vector<wchar_t> modulePath(32768);
    const DWORD length = GetModuleFileNameW(nullptr, modulePath.data(), static_cast<DWORD>(modulePath.size()));
    if (length == 0 || length >= modulePath.size()) {
        return fail(L"Cannot determine the application directory.");
    }

    const std::wstring path(modulePath.data(), length);
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return fail(L"Cannot determine the application directory.");
    }
    const std::wstring directory = path.substr(0, slash);
    const std::wstring application = directory + L"\\resources\\IpeLibraryCore.exe";
    const std::wstring config = directory + L"\\ipe-library.ini";

    std::vector<std::wstring> arguments;
    int argumentCount = 0;
    LPWSTR* argumentValues = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!argumentValues || argumentCount < 1) {
        if (argumentValues) LocalFree(argumentValues);
        return fail(L"Cannot read the command-line arguments.");
    }
    arguments.assign(argumentValues + 1, argumentValues + argumentCount);
    LocalFree(argumentValues);

    std::wstring commandLine = quotedArgument(application);
    for (const std::wstring& argument : arguments) {
        commandLine.push_back(L' ');
        commandLine.append(quotedArgument(argument));
    }

    std::vector<wchar_t> mutableCommandLine(commandLine.begin(), commandLine.end());
    mutableCommandLine.push_back(L'\0');

    if (!SetEnvironmentVariableW(L"IPE_LIBRARY_CONFIG", config.c_str())) {
        return fail(L"Cannot configure the application.");
    }

    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(application.c_str(), mutableCommandLine.data(),
            nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        return fail(L"Cannot start resources\\IpeLibraryCore.exe. Check that the resources folder is present.");
    }

    DWORD exitCode = 1;
    if (WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0) {
        GetExitCodeProcess(process.hProcess, &exitCode);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}
