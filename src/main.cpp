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

#include "client/client.h"
#include "client/gameconfig.h"
#include "framework/core/graphicalapplication.h"
#include "framework/core/resourcemanager.h"
#include "framework/luaengine/luainterface.h"
#include "framework/platform/platform.h"
#ifdef ANDROID
#include <android/log.h>
#define ALOGD(...) __android_log_print(ANDROID_LOG_DEBUG, "OTClientMobile", __VA_ARGS__)
#else
#define ALOGD(...)
#endif
#ifdef FRAMEWORK_EDITOR
#include "tools/datdump.h"
#endif
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <ctime>

#ifndef ANDROID
#if ENABLE_DISCORD_RPC == 1
#include "client/game.h"
#include "client/localplayer.h"
#include <framework/discord/discord.h>
#endif
#endif

#ifdef FRAMEWORK_NET
#include <framework/net/protocolhttp.h>
#endif

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef ANDROID
extern "C" {
#endif

namespace {

bool shouldShowHelp(const std::vector<std::string>& args)
{
    for (const auto& arg : args) {
        if (arg == "--help" || arg == "-h" || arg == "/?")
            return true;
    }
    return false;
}

std::string parseUserDir(const std::vector<std::string>& args)
{
    static const std::string prefix = "--user-dir=";
    for (const auto& arg : args) {
        if (arg.starts_with(prefix))
            return arg.substr(prefix.size());
    }
    return {};
}

void printHelp(const std::string& executableName)
{
    std::cout << "Usage: " << executableName << " [options]\n\n"
                 "General options:\n"
                 "  --help, -h, /?              Show this help message and exit\n"
                 "  --user-dir=<path>           Use <path> for configs/profiles instead of the default user dir\n"
                 "  --encrypt <password>        Encrypt assets (requires ENABLE_ENCRYPTION == 1 && ENABLE_ENCRYPTION_BUILDER == 1 build)\n\n"
                 "DAT debugging:\n"
                 "  --dump-dat-to-json=<path|ver> Dump the specified Tibia DAT file or version as JSON (requires FRAMEWORK_EDITOR build)\n"
                 "    --dump-dat-output=<path>    Write JSON to file instead of stdout\n"
                 "    --dump-dat-compact          Emit compact (single-line) JSON\n";
}

// Soul Eater: tells the player what is wrong and stops
[[noreturn]] void stopWithMessage(const std::string& message)
{
#ifdef _WIN32
    MessageBoxA(nullptr, message.c_str(), "Soul Eater", MB_OK | MB_ICONERROR);
#endif
    g_logger.error(message);
    std::exit(1);
}

// --check-files=<report file>: reads every code file the way the game does, writes which ones are refused, starts nothing
int checkFiles(const std::string& reportFile)
{
    std::ofstream report(reportFile, std::ios::binary);
    const bool list = g_resources.loadFileList();
    report << "list " << (list ? "ok" : "BAD") << "\n";
    size_t good = 0, bad = 0;
    for (const auto& file : g_resources.listDirectoryFiles("/", true, false, true)) {
        const auto path = file.starts_with("/") ? file : "/" + file;
        if (!path.ends_with(".lua") && !path.ends_with(".otui") && !path.ends_with(".otmod") && !path.ends_with(".html"))
            continue;
        try {
            g_resources.readFileContents(path);
            ++good;
        } catch (const std::exception& e) {
            ++bad;
            report << "refused " << path << " (" << e.what() << ")\n";
        }
    }
    for (const auto& path : g_resources.getChangedFiles(""))
        report << "changed or missing " << path << "\n";
    report << "accepted " << good << " refused " << bad << "\n" << "proof " << g_resources.clientProof("check") << "\n";
    return list && bad == 0 ? 0 : 2;
}

std::string buildStartupTimestamp()
{
    std::time_t now = std::time(nullptr);
    std::tm localTime{};
#ifdef _WIN32
    localtime_s(&localTime, &now);
#else
    localtime_r(&now, &localTime);
#endif

    char buffer[64];
    if (std::strftime(buffer, sizeof(buffer), "%b %d %Y %H:%M:%S", &localTime) == 0) {
        return "unknown";
    }

    return buffer;
}

} // namespace

int main(const int argc, const char* argv[])
{
    std::vector<std::string> args(argv, argv + argc);
    g_logger.info("Application started at {}", buildStartupTimestamp());

    // process args encoding
    g_platform.init(args);
    ALOGD("main: platform init done");

    // initialize resources
#ifdef ANDROID
    // Unzip Android assets/data.zip
        ALOGD("main: starting unZipAssetData...");
        g_androidManager.unZipAssetData();
        ALOGD("main: unZipAssetData complete");
        g_resources.init(nullptr);
        ALOGD("main: resources init done");
#else
    g_resources.init(args[0].data());
#endif

    // a --user-dir override isolates all persisted state (configs, remember
    // password, bot profiles) under a caller-chosen dir; set before init.lua
    // resolves the write dir via setupUserWriteDir. see #1540
    if (const auto userDir = parseUserDir(args); !userDir.empty()) {
        g_resources.setUserDirOverride(userDir);
    }

#if ENABLE_ENCRYPTION == 1 && ENABLE_ENCRYPTION_BUILDER == 1
    if (std::find(args.begin(), args.end(), "--encrypt") != args.end()) {
        g_lua.init();
        g_resources.runEncryption(args.size() >= 3 ? args[2] : std::string(ENCRYPTION_PASSWORD));
        g_logger.info("Encryption complete");
#ifdef WIN32
        MessageBoxA(NULL, "Encryption complete", "Success", 0);
#endif
        return 0;
    }
#endif

    if (g_resources.launchCorrect(args)) {
        return 0; // started other executable
    }

    // find script init.lua and run it
    ALOGD("main: discovering work dir...");
    if (!g_resources.discoverWorkDir("init.lua"))
        g_logger.fatal("Unable to find work directory, the application cannot be initialized.");
    ALOGD("main: work dir found: %s", g_resources.getWorkDir().c_str());

    if (shouldShowHelp(args)) {
        printHelp(args[0]);
        return 0;
    }

#ifndef ANDROID
    for (const auto& arg : args) {
        if (arg.starts_with("--check-files="))
            return checkFiles(arg.substr(14));
    }

    // Soul Eater file lock: without a good list, or with a broken start-up part, the updater could not repair anything
    static const std::string reinstall = "\n\nPlease download the game again:\nhttps://soul-eater.com/downloads";
    if (!g_resources.loadFileList())
        stopWithMessage("The list of game files (se_files.lst) is missing or damaged." + reinstall);
    for (const auto& part : { "modules/corelib/", "modules/gamelib/", "modules/modulelib/", "modules/startup/", "modules/updater/" }) {
        if (const auto changed = g_resources.getChangedFiles(part); !changed.empty())
            stopWithMessage("This game file was changed or is missing:\n" + changed.front() + reinstall);
    }
    try {
        g_resources.readFileContents("/init.lua");
    } catch (const std::exception&) {
        stopWithMessage("This game file was changed:\ninit.lua" + reinstall);
    }
#ifdef _WIN32
    _putenv_s("LOCAL_LUA_DEBUGGER_VSCODE", "");
#endif
#endif

#ifdef FRAMEWORK_EDITOR
    if (const auto dumpRequest = datdump::parseRequest(args); dumpRequest) {
        return datdump::run(*dumpRequest) ? 0 : 1;
    }
#endif

    // initialize application framework and otclient
    ALOGD("main: initializing app framework...");
    const auto drawEvents = ApplicationDrawEventsPtr(&g_client, [](ApplicationDrawEvents*) {});
    g_app.init(args, new GraphicalApplicationContext(g_gameConfig.getSpriteSize(), drawEvents));
    ALOGD("main: app framework initialized");

#ifndef ANDROID
#if ENABLE_DISCORD_RPC == 1
    std::function<bool()> canUpdate = []() -> bool { return g_game.isOnline(); };
    std::function<void(std::string&)> onUpdate = [](std::string& info) {
#if SHOW_CHARACTER_NAME_RPC == 1
            info = "Name: " + g_game.getCharacterName();
#endif
#if SHOW_CHARACTER_LEVEL_RPC == 1
            const auto& level = std::to_string(g_game.getLocalPlayer()->getLevel());
            info += info.empty() ? "Level: " + level : "[" + level + "]";
#endif
#if SHOW_CHARACTER_WORLD_RPC == 1
            if (!info.empty()) info += "\n";
            info += "World: " + g_game.getWorldName();
#endif
    };
    g_discord.init(canUpdate, onUpdate);
#endif
#endif

    ALOGD("main: initializing client...");
    g_client.init(args);
#ifdef FRAMEWORK_NET
    g_http.init();
#endif

    ALOGD("main: running init.lua...");
    if (!g_lua.safeRunScript("init.lua"))
        g_logger.fatal("Unable to run script init.lua!");
    ALOGD("main: init.lua executed successfully");

    // the run application main loop
    g_app.run();

    // unload modules
    g_app.deinit();

    // terminate everything and free memory
    g_client.terminate();
    g_app.terminate();
#ifdef FRAMEWORK_NET
    g_http.terminate();
#endif
    return 0;
}
#ifdef ANDROID
}
#endif
