/*
 * Copyright (c) 2010-2026 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "framework/core/application.h"
#if defined(WIN32) && defined(CRASH_HANDLER)

#include <windows.h>

// imagehlp.h, not dbghelp.h: other files in the same unity build include imagehlp.h and the two clash
#ifdef _MSC_VER
#pragma warning (push)
#pragma warning (disable:4091) // warning C4091: 'typedef ': ignored on left of '' when no variable is declared
#include <imagehlp.h>
#pragma warning (pop)
#else
#include <imagehlp.h>
#endif
#include <minidumpapiset.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>

#include <framework/core/graphicalapplication.h>

// Soul Eater crash reporter.
// Writes crashreport.log (reason, crashing module + offset, call stack as module + offset) and a small
// crash-<date>.dmp into the game folder. It uses no heap and no dbghelp for the text part, so it still works when
// memory is damaged; the old reporter crashed inside dbghelp (StackWalk) and never ran for heap corruption.
// Also catches heap corruption (0xC0000374, seen first by a vectored handler), abort(), std::terminate,
// pure virtual calls and invalid C runtime parameters. The offsets are matched to code lines with the .pdb that
// the build keeps (SoulEater-Windows-symbols, never shipped to players).

const char* getExceptionName(const DWORD exceptionCode)
{
    switch (exceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION:         return "Access violation (bad memory read/write)";
        case EXCEPTION_DATATYPE_MISALIGNMENT:    return "Datatype misalignment";
        case EXCEPTION_BREAKPOINT:               return "Breakpoint";
        case EXCEPTION_SINGLE_STEP:              return "Single step";
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:    return "Array bounds exceeded";
        case EXCEPTION_FLT_DENORMAL_OPERAND:     return "Float denormal operand";
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:       return "Float divide by zero";
        case EXCEPTION_FLT_INEXACT_RESULT:       return "Float inexact result";
        case EXCEPTION_FLT_INVALID_OPERATION:    return "Float invalid operation";
        case EXCEPTION_FLT_OVERFLOW:             return "Float overflow";
        case EXCEPTION_FLT_STACK_CHECK:          return "Float stack check";
        case EXCEPTION_FLT_UNDERFLOW:            return "Float underflow";
        case EXCEPTION_INT_DIVIDE_BY_ZERO:       return "Integer divide by zero";
        case EXCEPTION_INT_OVERFLOW:             return "Integer overflow";
        case EXCEPTION_PRIV_INSTRUCTION:         return "Privileged instruction";
        case EXCEPTION_IN_PAGE_ERROR:            return "In page error";
        case EXCEPTION_ILLEGAL_INSTRUCTION:      return "Illegal instruction";
        case EXCEPTION_NONCONTINUABLE_EXCEPTION: return "Noncontinuable exception";
        case EXCEPTION_STACK_OVERFLOW:           return "Stack overflow";
        case EXCEPTION_INVALID_DISPOSITION:      return "Invalid disposition";
        case EXCEPTION_GUARD_PAGE:               return "Guard page";
        case EXCEPTION_INVALID_HANDLE:           return "Invalid handle";
        case 0xC0000374:                         return "Heap corruption (memory damaged earlier)";
        case 0xC0000409:                         return "Stack buffer overrun / fail fast";
        case 0xE06D7363:                         return "Uncaught C++ exception";
    }
    return "Unknown exception";
}

namespace
{
    volatile LONG g_seCrashing = 0;
    char g_seDir[MAX_PATH] = { '.', 0 };
    char g_seBuild[256] = { 0 };

    void seAppend(const HANDLE file, const char* text)
    {
        DWORD written = 0;
        WriteFile(file, text, static_cast<DWORD>(lstrlenA(text)), &written, nullptr);
    }

    // "module.exe+0x1234" for an address, without dbghelp
    void seModuleOf(const DWORD64 address, char* out, const size_t outSize)
    {
        HMODULE module = nullptr;
        if (address && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                          reinterpret_cast<LPCSTR>(address), &module) && module) {
            char path[MAX_PATH] = { 0 };
            const DWORD length = GetModuleFileNameA(module, path, MAX_PATH);
            const char* name = path;
            for (DWORD i = 0; i < length; ++i) {
                if (path[i] == '\\' || path[i] == '/')
                    name = path + i + 1;
            }
            snprintf(out, outSize, "%s+0x%llx", name, static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(module)));
        } else {
            snprintf(out, outSize, "unknown address 0x%llx", static_cast<unsigned long long>(address));
        }
    }

    void seWriteStack(const HANDLE file, const CONTEXT* context)
    {
#ifdef _WIN64
        CONTEXT c = *context;
        seAppend(file, "call stack (newest first):\r\n");
        for (int i = 0; i < 64 && c.Rip; ++i) {
            char where[MAX_PATH + 64];
            seModuleOf(c.Rip, where, sizeof(where));
            char line[MAX_PATH + 96];
            snprintf(line, sizeof(line), "  %2d: %s\r\n", i, where);
            seAppend(file, line);

            DWORD64 imageBase = 0;
            const PRUNTIME_FUNCTION function = RtlLookupFunctionEntry(c.Rip, &imageBase, nullptr);
            if (!function) {
                // leaf function: the return address is on top of the stack
                if (!c.Rsp)
                    break;
                c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp);
                c.Rsp += 8;
            } else {
                PVOID handlerData = nullptr;
                DWORD64 establisherFrame = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, c.Rip, function, &c, &handlerData, &establisherFrame, nullptr);
            }
        }
#else
        (void)context;
        seAppend(file, "call stack: not available in 32-bit builds\r\n");
#endif
    }

    void seSafeStack(const HANDLE file, const CONTEXT* context)
    {
#ifdef _MSC_VER
        __try {
            seWriteStack(file, context);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            seAppend(file, "  (call stack stopped: damaged stack)\r\n");
        }
#else
        seWriteStack(file, context);
#endif
    }

    void seWriteDump(const HANDLE file, EXCEPTION_POINTERS* pointers)
    {
        SYSTEMTIME t;
        GetLocalTime(&t);
        char path[MAX_PATH + 64];
        snprintf(path, sizeof(path), "%s\\crash-%04d%02d%02d-%02d%02d%02d.dmp", g_seDir,
                 t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);

        const HANDLE dump = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (dump == INVALID_HANDLE_VALUE) {
            seAppend(file, "dump: could not create the file\r\n");
            return;
        }

        MINIDUMP_EXCEPTION_INFORMATION info{};
        info.ThreadId = GetCurrentThreadId();
        info.ExceptionPointers = pointers;
        info.ClientPointers = FALSE;
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpScanMemory | MiniDumpWithThreadInfo);
        const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, type,
                                          pointers ? &info : nullptr, nullptr, nullptr);
        CloseHandle(dump);

        char line[MAX_PATH + 96];
        snprintf(line, sizeof(line), ok ? "dump: %s\r\n" : "dump: failed (%s)\r\n", path);
        seAppend(file, line);
    }

    // Writes one crash entry. Only the first crash is reported (a crash inside the reporter stops here).
    void seReport(const char* reason, const DWORD code, EXCEPTION_POINTERS* pointers)
    {
        if (InterlockedExchange(&g_seCrashing, 1) != 0)
            return;

        char path[MAX_PATH + 32];
        snprintf(path, sizeof(path), "%s\\crashreport.log", g_seDir);
        const HANDLE file = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;

        SYSTEMTIME t;
        GetLocalTime(&t);
        const DWORD64 address = pointers && pointers->ExceptionRecord
            ? reinterpret_cast<DWORD64>(pointers->ExceptionRecord->ExceptionAddress) : 0;
        char where[MAX_PATH + 64];
        if (address)
            seModuleOf(address, where, sizeof(where));
        else
            snprintf(where, sizeof(where), "(see call stack)");

        char header[1024];
        snprintf(header, sizeof(header),
                 "\r\n== Soul Eater client crashed %04d-%02d-%02d %02d:%02d:%02d\r\n"
                 "%s\r\n"
                 "reason: %s (0x%08lX)\r\n"
                 "where: %s\r\n"
                 "thread: %lu\r\n",
                 t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                 g_seBuild, reason, static_cast<unsigned long>(code), where,
                 static_cast<unsigned long>(GetCurrentThreadId()));
        seAppend(file, header);

        if (pointers && pointers->ContextRecord) {
            seSafeStack(file, pointers->ContextRecord);
        } else {
            CONTEXT context{};
            RtlCaptureContext(&context);
            seSafeStack(file, &context);
        }
        FlushFileBuffers(file);

        seWriteDump(file, pointers);
        seAppend(file, "Please send this file and the .dmp file named above to the Soul Eater team.\r\n");
        FlushFileBuffers(file);
        CloseHandle(file);
    }

    LONG CALLBACK seUnhandledException(EXCEPTION_POINTERS* pointers)
    {
        const DWORD code = pointers->ExceptionRecord->ExceptionCode;
        const bool first = g_seCrashing == 0;
        seReport(getExceptionName(code), code, pointers);
        if (first) {
            char message[MAX_PATH + 200];
            snprintf(message, sizeof(message),
                     "Soul Eater has crashed.\n\nA crash report was saved to:\n%s\\crashreport.log\n\nPlease send it to the Soul Eater team.",
                     g_seDir);
            MessageBoxA(nullptr, message, "Soul Eater crashed", MB_OK | MB_ICONERROR | MB_TOPMOST);
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Heap corruption ends the program without calling the unhandled-exception filter; a vectored handler sees it first.
    LONG CALLBACK seVectoredException(EXCEPTION_POINTERS* pointers)
    {
        const DWORD code = pointers->ExceptionRecord->ExceptionCode;
        if (code == 0xC0000374 || code == 0xC0000409)
            seReport(getExceptionName(code), code, pointers);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void seOnAbort(int)
    {
        seReport("abort() - the program stopped itself after a failed check", 0, nullptr);
    }

    void seOnTerminate()
    {
        seReport("std::terminate - uncaught C++ exception", 0, nullptr);
        std::abort();
    }

#ifdef _MSC_VER
    void seOnPureCall()
    {
        seReport("pure virtual function call (object used after it was destroyed)", 0, nullptr);
        std::abort();
    }

    void seOnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t)
    {
        seReport("invalid parameter passed to a C runtime function", 0, nullptr);
        std::abort();
    }
#endif
}

void installCrashHandler()
{
    const DWORD length = GetCurrentDirectoryA(sizeof(g_seDir), g_seDir);
    if (length == 0 || length >= sizeof(g_seDir)) {
        g_seDir[0] = '.';
        g_seDir[1] = 0;
    }

    const std::string build = fmt::format("version {} - built {} ({}, {}) - branch {}",
                                          g_app.getVersion(), g_app.getBuildDate(), g_app.getBuildType(),
                                          g_app.getBuildArch(), g_app.getBuildCommit());
    snprintf(g_seBuild, sizeof(g_seBuild), "%s", build.c_str());

    SetUnhandledExceptionFilter(seUnhandledException);
    AddVectoredExceptionHandler(1, seVectoredException);
    signal(SIGABRT, seOnAbort);
    std::set_terminate(seOnTerminate);
#ifdef _MSC_VER
    _set_purecall_handler(seOnPureCall);
    _set_invalid_parameter_handler(seOnInvalidParameter);
#endif
}

#endif
