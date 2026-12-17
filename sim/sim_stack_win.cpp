// Windows has no alternate exception stack for a Boost.Context fiber. Observe
// its protected pages from the parent so diagnostics can use a healthy stack.
#include "sim_stack.h"
#include "sim_stack_report.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr char kGuardMessage[] = "TelaOS stack guard";

struct Guard {
    unsigned long long begin = 0;
    unsigned long long end = 0;
    unsigned long long top = 0;
    unsigned long long watch = 0;
    unsigned long long scenario = 0;
    DWORD thread = 0;
};

void readGuard(HANDLE process, const DEBUG_EVENT& event, Guard& guard) {
    const auto& info = event.u.DebugString;
    std::array<char, 128> message{};
    if (info.fUnicode || info.nDebugStringLength >= message.size() ||
        !ReadProcessMemory(process, info.lpDebugStringData, message.data(), info.nDebugStringLength, nullptr))
        return;
    Guard reported;
    if (std::sscanf(message.data(), "TelaOS stack guard %llx %llx %llx %llu %llx",
                    &reported.begin, &reported.end, &reported.top, &reported.watch, &reported.scenario) == 5 &&
        reported.begin < reported.end && reported.end < reported.top) {
        reported.thread = event.dwThreadId;
        guard = reported;
    }
}

struct FunctionSymbol {
    DWORD rva;
    std::string name;
};

std::vector<FunctionSymbol> readFunctions(const wchar_t* imagePath) {
    // DbgHelp can walk PE unwind records. Its symbol lookup doesn't reliably
    // expose MinGW's function names, which the linker keeps in the COFF table.
    std::ifstream file(std::filesystem::path(imagePath), std::ios::binary);
    IMAGE_DOS_HEADER dos{};
    if (!file.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return {};
    file.seekg(dos.e_lfanew);
    DWORD signature;
    IMAGE_FILE_HEADER header{};
    if (!file.read(reinterpret_cast<char*>(&signature), sizeof(signature)) || signature != IMAGE_NT_SIGNATURE ||
        !file.read(reinterpret_cast<char*>(&header), sizeof(header)) || !header.PointerToSymbolTable)
        return {};
    std::vector<IMAGE_SECTION_HEADER> sections(header.NumberOfSections);
    file.seekg(header.SizeOfOptionalHeader, std::ios::cur);
    file.read(reinterpret_cast<char*>(sections.data()), sections.size() * sizeof(sections.front()));
    file.seekg(header.PointerToSymbolTable);
    std::vector<IMAGE_SYMBOL> symbols(header.NumberOfSymbols);
    DWORD stringSize = 0;
    if (!file.read(reinterpret_cast<char*>(symbols.data()), symbols.size() * sizeof(symbols.front())) ||
        !file.read(reinterpret_cast<char*>(&stringSize), sizeof(stringSize)) || stringSize < sizeof(stringSize))
        return {};
    std::vector<char> strings(stringSize);
    if (!file.read(strings.data() + sizeof(stringSize), stringSize - sizeof(stringSize)))
        return {};

    std::vector<FunctionSymbol> functions;
    for (size_t i = 0; i < symbols.size();) {
        const auto& symbol = symbols[i];
        i += 1 + symbol.NumberOfAuxSymbols;
        if (!ISFCN(symbol.Type) || symbol.SectionNumber < 1 ||
            static_cast<size_t>(symbol.SectionNumber) > sections.size())
            continue;
        const auto& section = sections[symbol.SectionNumber - 1];
        const DWORD offset = symbol.N.Name.Long;
        const bool shortName = symbol.N.Name.Short != 0;
        if (!shortName && (offset < sizeof(stringSize) || offset >= strings.size()))
            continue;
        const char* name = shortName ? reinterpret_cast<const char*>(symbol.N.ShortName) : strings.data() + offset;
        const size_t limit = shortName ? sizeof(symbol.N.ShortName) : strings.size() - offset;
        const auto* end = static_cast<const char*>(std::memchr(name, '\0', limit));
        functions.push_back({section.VirtualAddress + symbol.Value, std::string(name, end ? end - name : limit)});
    }
    std::sort(functions.begin(), functions.end(), [](const FunctionSymbol& a, const FunctionSymbol& b) {
        return a.rva < b.rva;
    });
    return functions;
}

unsigned printFrames(HANDLE process, DWORD threadId, const Guard& guard, DWORD64 imageBase,
                     const wchar_t* imagePath) {
    HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, threadId);
    if (!thread)
        return 0;
    CONTEXT context{};
    context.ContextFlags = CONTEXT_FULL;
    if (!GetThreadContext(thread, &context)) {
        CloseHandle(thread);
        return 0;
    }
    const auto functions = readFunctions(imagePath);
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
    const bool symbols = SymInitialize(process, ".", TRUE) != FALSE;
    STACKFRAME64 frame{};
    frame.AddrPC = {context.Rip, 0, AddrModeFlat};
    frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
    frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
    unsigned count = 0;
    while (frame.AddrPC.Offset && count < 128) {
        const auto address = frame.AddrPC.Offset;
        const auto stack = frame.AddrStack.Offset;
        if (stack < guard.begin || stack >= guard.top)
            break;
        bool next = symbols &&
            StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr,
                        SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
        // The first step can reproduce the initial frame.
        if (next && frame.AddrStack.Offset == stack && frame.AddrPC.Offset == address)
            next = StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &context, nullptr,
                               SymFunctionTableAccess64, SymGetModuleBase64, nullptr);
        const auto end = next ? std::min(frame.AddrStack.Offset, guard.top) : stack;
        const auto module = symbols ? SymGetModuleBase64(process, address) : 0;
        if (module && module == imageBase) {
            const auto rva = address - module - (count != 0);
            auto function = std::upper_bound(functions.begin(), functions.end(), rva,
                [](DWORD64 offset, const FunctionSymbol& symbol) { return offset < symbol.rva; });
            if (function != functions.begin()) {
                --function;
                int status;
                char* name = abi::__cxa_demangle(function->name.c_str(), nullptr, nullptr, &status);
                std::fprintf(stderr, "[sim] %6llu  %s\n", end > stack ? end - stack : 0,
                             name ? name : function->name.c_str());
                std::free(name);
                ++count;
                if (!next || end <= stack)
                    break;
                continue;
            }
        }
        alignas(SYMBOL_INFO) std::array<char, sizeof(SYMBOL_INFO) + MAX_SYM_NAME> buffer{};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer.data());
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = MAX_SYM_NAME;
        const bool named = symbols && SymFromAddr(process, address, nullptr, symbol) &&
            (address == symbol->Address || (symbol->Size && address - symbol->Address < symbol->Size));
        IMAGEHLP_MODULE64 image{};
        image.SizeOfStruct = sizeof(image);
        const bool known = module && SymGetModuleInfo64(process, module, &image);
        std::fprintf(stderr, "[sim] %6llu  %s+0x%llx\n",
                     end > stack ? end - stack : 0, named ? symbol->Name : known ? image.ModuleName : "?",
                     named ? address - symbol->Address : address - module);
        ++count;
        if (!next || end <= stack)
            break;
    }
    if (symbols)
        SymCleanup(process);
    CloseHandle(thread);
    return count;
}

HANDLE inheritHandle(DWORD standardHandle) {
    HANDLE copy = nullptr;
    const HANDLE handle = GetStdHandle(standardHandle);
    if (handle && handle != INVALID_HANDLE_VALUE)
        DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS);
    return copy;
}

}  // namespace

namespace SimStack {

std::optional<int> monitor() {
    if (IsDebuggerPresent())
        return std::nullopt;

    std::array<wchar_t, 32768> imagePath{};
    const DWORD imageLength = GetModuleFileNameW(nullptr, imagePath.data(), imagePath.size());
    if (!imageLength || imageLength >= imagePath.size()) {
        std::fprintf(stderr, "[sim] cannot find simulator executable\n");
        return 1;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = inheritHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = inheritHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = inheritHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    std::wstring command = GetCommandLineW();
    const BOOL created = CreateProcessW(imagePath.data(), command.data(), nullptr, nullptr, TRUE,
                                        DEBUG_ONLY_THIS_PROCESS, nullptr, nullptr, &startup, &process);
    const DWORD createError = created ? ERROR_SUCCESS : GetLastError();
    for (HANDLE handle : {startup.hStdInput, startup.hStdOutput, startup.hStdError}) {
        if (handle)
            CloseHandle(handle);
    }
    if (!created) {
        std::fprintf(stderr, "[sim] cannot start stack monitor (Win32 error %lu)\n", createError);
        return 1;
    }
    CloseHandle(process.hThread);

    Guard guard;
    DWORD64 imageBase = 0;
    DEBUG_EVENT event{};
    bool startupBreakpoint = true;
    DWORD result = 1;
    while (WaitForDebugEvent(&event, INFINITE)) {
        DWORD status = DBG_CONTINUE;
        switch (event.dwDebugEventCode) {
            case CREATE_PROCESS_DEBUG_EVENT:
                imageBase = reinterpret_cast<uintptr_t>(event.u.CreateProcessInfo.lpBaseOfImage);
                if (event.u.CreateProcessInfo.hFile)
                    CloseHandle(event.u.CreateProcessInfo.hFile);
                break;
            case LOAD_DLL_DEBUG_EVENT:
                if (event.u.LoadDll.hFile)
                    CloseHandle(event.u.LoadDll.hFile);
                break;
            case OUTPUT_DEBUG_STRING_EVENT:
                readGuard(process.hProcess, event, guard);
                break;
            case EXCEPTION_DEBUG_EVENT: {
                const auto& record = event.u.Exception.ExceptionRecord;
                if (startupBreakpoint && record.ExceptionCode == EXCEPTION_BREAKPOINT) {
                    startupBreakpoint = false;
                    break;
                }
                status = DBG_EXCEPTION_NOT_HANDLED;
                if (event.dwThreadId != guard.thread || record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION ||
                    record.NumberParameters < 2)
                    break;
                const auto address = record.ExceptionInformation[1];
                if (address < guard.begin || address >= guard.end)
                    break;
                std::fprintf(stderr, kOverflowHeader, static_cast<size_t>(guard.top - guard.end),
                             static_cast<size_t>(guard.watch));
                std::array<char, kScenarioCapacity + 1> scenario{};
                if (ReadProcessMemory(process.hProcess, reinterpret_cast<const void*>(guard.scenario),
                                      scenario.data(), kScenarioCapacity, nullptr) && scenario[0])
                    std::fprintf(stderr, "%s%s\n", kScenarioPrefix, scenario.data());
                std::fputs(kFramesHeader, stderr);
                const unsigned frames = printFrames(process.hProcess, event.dwThreadId, guard, imageBase,
                                                    imagePath.data());
                std::fprintf(stderr, "[sim] stack: at least %llu bytes, %u frames\n", guard.top - address, frames);
                std::fflush(stderr);
                TerminateProcess(process.hProcess, 3);
                status = DBG_CONTINUE;
                break;
            }
            case EXIT_PROCESS_DEBUG_EVENT:
                result = event.u.ExitProcess.dwExitCode;
                break;
        }
        if (!ContinueDebugEvent(event.dwProcessId, event.dwThreadId, status) ||
            event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT)
            break;
    }
    CloseHandle(process.hProcess);
    return static_cast<int>(result);
}

void registerGuard(const void* guard, size_t span, const void* top, size_t watch, const char* scenario) {
    const auto base = reinterpret_cast<uintptr_t>(guard);
    char message[128];
    std::snprintf(message, sizeof message, "%s %llx %llx %llx %llu %llx", kGuardMessage,
                  static_cast<unsigned long long>(base), static_cast<unsigned long long>(base + span),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(top)),
                  static_cast<unsigned long long>(watch),
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(scenario)));
    OutputDebugStringA(message);
}

}  // namespace SimStack
