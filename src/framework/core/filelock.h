#pragma once

// Soul Eater: the client only runs its own game files.
// se_files.lst (next to init.lua) lists the SHA-256 of every code file and is signed on the server; the public key is
// below, the private one never leaves the server. A changed or added code file is refused when it is read.
// Header-only on purpose: used by resourcemanager.cpp only.

#include <physfs.h>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "framework/util/crypt.h"

#if defined(ANDROID) || defined(__EMSCRIPTEN__)
#define SE_FILE_LOCK 0
#else
#define SE_FILE_LOCK 1
#endif

namespace se_filelock {

inline constexpr const char* LIST_NAME = "se_files.lst";
inline constexpr const char* LIST_HEAD = "SEFILES1\n";
inline constexpr const char* SIG_MARK = "\nSIG ";

inline constexpr const char* PUBLIC_KEY =
    "-----BEGIN PUBLIC KEY-----\n"
    "MIIBojANBgkqhkiG9w0BAQEFAAOCAY8AMIIBigKCAYEAmShsOXUwoZwCpb4SGJ0Z\n"
    "SbeAMie64ZXYlfAe72SxHpxBHK4gqH2/6yVZtV4+BA1lcRvB0vQFRzdTIfxPclzu\n"
    "lTHgUm0JHuXG+P+0wWPwZFRdGMLAp/mbAerrbgX9zEC+KOpv15Dwk65RJvvvtY/Z\n"
    "/ucDch22scktJNxSFqo8ToS6AFpxIYUI5VyePvF/pnjEAUYbSym+4qBOyGTMVFi+\n"
    "dfPWqIKsusGk1ULrFJB6fj1wpqVdcdFOEShhbjKhP50fJCIx/flHG1up6kXf1OjR\n"
    "8GUhFZzu+gshKblhtU06G/BWiBm4hFt29i2sFftz7kkmYL04liVOnq0cgpIull4z\n"
    "m4FnBpsyyr6Mo/OUWeHwNhVu0pNW02qoqZfeoxM4N35tAWc99aJiHmc+ZW/fA2DF\n"
    "PkUGhbvhJueMVyO3hp3vjjcwM5sORqV1FFEEy009qzJe33rTuhXI2DJdja/1jN2b\n"
    "KfSzNy/zJCxM21lyCVwwhoiACPdlh4gGF1Y9WauB4IGPAgMBAAE=\n"
    "-----END PUBLIC KEY-----\n";

// filled in on the server after the build (same length), proves to the game server that this is our program
inline const volatile char PROOF_SLOT[] = "SE-PROOF-SLOT:0000000000000000000000000000000000000000000000000000000000000000";
inline constexpr size_t PROOF_PREFIX = 14;

struct State
{
    std::mutex mutex;
    bool valid{ false };
    std::string listHash;                                       // SHA-256 of the whole list file in use
    std::unordered_set<std::string> allowed;                    // "<sha256> <file name>"
    std::map<std::string, std::unordered_set<std::string>> own; // path -> its allowed hashes (files the updater can fetch)
    std::set<std::string> refused;
};

inline State& state()
{
    static State s;
    return s;
}

inline std::string lower(std::string s)
{
    std::ranges::transform(s, s.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::string baseName(const std::string& path)
{
    const auto slash = path.find_last_of("/\\");
    return lower(slash == std::string::npos ? path : path.substr(slash + 1));
}

// file types that can hold program code
inline bool isCode(const std::string& path)
{
#if SE_FILE_LOCK == 1
    const auto name = baseName(path);
    return name.ends_with(".lua") || name.ends_with(".otui") || name.ends_with(".otmod") || name.ends_with(".html");
#else
    return false;
#endif
}

// through PhysFS, which also handles game folders with accents or Arabic letters in their name
inline bool readGameFile(const std::string& path, std::string& out)
{
    PHYSFS_File* file = PHYSFS_openRead(path.c_str());
    if (!file)
        return false;
    const auto size = PHYSFS_fileLength(file);
    out.assign(size > 0 ? static_cast<size_t>(size) : 0, '\0');
    const bool ok = size >= 0 && PHYSFS_readBytes(file, out.data(), out.size()) == size;
    PHYSFS_close(file);
    return ok;
}

inline bool signatureOk(const std::string& body, const std::string& signature)
{
    BIO* bio = BIO_new_mem_buf(PUBLIC_KEY, -1);
    if (!bio)
        return false;
    EVP_PKEY* key = PEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr);
    BIO_free(bio);
    if (!key)
        return false;

    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    const bool ok = ctx && !signature.empty() &&
        EVP_DigestVerifyInit(ctx, nullptr, EVP_sha256(), nullptr, key) == 1 &&
        EVP_DigestVerifyUpdate(ctx, body.data(), body.size()) == 1 &&
        EVP_DigestVerifyFinal(ctx, reinterpret_cast<const unsigned char*>(signature.data()), signature.size()) == 1;
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    return ok;
}

// reads and checks the list; on failure an earlier good list stays in use
inline bool load()
{
    std::string text;
    if (!readGameFile(LIST_NAME, text) || !text.starts_with(LIST_HEAD))
        return false;

    const auto mark = text.rfind(SIG_MARK);
    if (mark == std::string::npos)
        return false;
    const auto body = text.substr(0, mark + 1);
    auto encoded = text.substr(mark + std::string(SIG_MARK).size());
    while (!encoded.empty() && std::isspace(static_cast<unsigned char>(encoded.back())))
        encoded.pop_back();
    if (!signatureOk(body, g_crypt.base64Decode(encoded)))
        return false;

    std::unordered_set<std::string> allowed;
    std::map<std::string, std::unordered_set<std::string>> own;
    std::istringstream lines(body);
    std::string line;
    std::getline(lines, line); // head
    while (std::getline(lines, line)) {
        // "<R|K> <sha256> <path>": R = the updater can fetch it, K = only known
        if (line.size() < 68 || line[1] != ' ' || line[66] != ' ')
            continue;
        const auto hash = line.substr(2, 64);
        const auto path = line.substr(67);
        allowed.insert(hash + " " + baseName(path));
        if (line[0] == 'R')
            own[path].insert(hash);
    }
    if (allowed.empty())
        return false;

    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    s.allowed = std::move(allowed);
    s.own = std::move(own);
    s.listHash = g_crypt.sha256(text);
    s.valid = true;
    return true;
}

inline bool accepts(const std::string& path, const std::string& contents)
{
    const auto hash = g_crypt.sha256(contents);
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    if (s.valid && s.allowed.contains(hash + " " + baseName(path)))
        return true;
    s.refused.insert(path);
    return false;
}

inline std::vector<std::string> refused()
{
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    return { s.refused.begin(), s.refused.end() };
}

// files of ours that are missing or changed on this computer (only below prefix, when one is given)
inline std::vector<std::string> problems(const std::string& prefix)
{
    std::vector<std::string> bad;
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    for (const auto& [path, hashes] : s.own) {
        if (!path.starts_with(prefix))
            continue;
        std::string contents;
        if (!readGameFile(path, contents) || !hashes.contains(g_crypt.sha256(contents)))
            bad.push_back(path);
    }
    return bad;
}

// answers the game server's question at login: "2 <exe> <file list> <key> <seal>", every part a SHA-256.
// The server compares the first three with the programs, lists and key we gave out (data/scripts/systems/client_check.lua).
inline std::string proof(const std::string& text, const std::string& exeHash)
{
    std::string secret;
    for (size_t i = PROOF_PREFIX; i + 1 < sizeof(PROOF_SLOT); ++i)
        secret.push_back(PROOF_SLOT[i]);

    std::string listHash;
    {
        auto& s = state();
        const std::scoped_lock lock(s.mutex);
        listHash = s.listHash;
    }
    if (listHash.empty())
        listHash = "-";

    const auto keyHash = g_crypt.sha256(PUBLIC_KEY);
    const auto seal = g_crypt.sha256(secret + "|2|" + text + "|" + exeHash + "|" + listHash + "|" + keyHash);
    return "2 " + exeHash + " " + listHash + " " + keyHash + " " + seal;
}

} // namespace se_filelock