#include "platform/Resources.h"

#ifdef PSP_PLATFORM

#include "platform/storage/AssetPak.h"
#include "platform/Storage.h"
#include "platform/Log.h"
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#include <pspiofilemgr.h>

// No std::filesystem on PSP — ms0: device paths break its parser.
// Use POSIX stat() through newlib instead.
namespace
{
bool pspPathExists(const std::string& path)
{
    struct stat st;
    return ::stat(path.c_str(), &st) == 0;
}

std::string normalizeDir(std::string path)
{
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\') && path[path.size() - 2] != ':')
        path.pop_back();
    return path;
}

std::string joinSub(const std::string& base, const char* sub)
{
    if (base.empty())
        return std::string(sub);
    if (base.back() == '/' || base.back() == '\\')
        return base + sub;
    return base + "/" + sub;
}

std::string parentDir(const std::string& path)
{
    const std::size_t slash = path.find_last_of("/\\");
    if (slash == std::string::npos)
        return std::string();
    if (slash > 0 && path[slash - 1] == ':')
        return path.substr(0, slash + 1);
    return path.substr(0, slash);
}

bool hasAssetsMarker(const std::string& dir)
{
    const std::string normalized = normalizeDir(dir);
    if (normalized.empty())
        return false;
    return pspPathExists(joinSub(normalized, "assets.pak")) ||
           pspPathExists(joinSub(normalized, "assets/font.txt")) ||
           pspPathExists(joinSub(normalized, "assets/default.png"));
}

std::string detectBaseDir()
{
    static std::string cached;
    static bool initialized = false;
    if (initialized)
        return cached;

    initialized = true;

    const char* candidates[] = {
        "ms0:/PSP/GAME/OptiCraft",
        "ef0:/PSP/GAME/OptiCraft",
        "ms0:/PSP/GAME/OptiCraftHeritage",
        "ef0:/PSP/GAME/OptiCraftHeritage",
    };

    char cwd[512] = {};
    if (getcwd(cwd, sizeof(cwd)) != nullptr && cwd[0] != '\0')
    {
        const std::string cwdDir = normalizeDir(cwd);
        if (hasAssetsMarker(cwdDir))
        {
            cached = cwdDir;
            MC_LOG_INFO("resources", "[PSP] baseDir from cwd: %s\n", cached.c_str());
            return cached;
        }
    }

    for (const char* candidate : candidates)
    {
        if (hasAssetsMarker(candidate))
        {
            cached = candidate;
            MC_LOG_INFO("resources", "[PSP] baseDir from candidate: %s\n", cached.c_str());
            return cached;
        }
    }

    // Fall back to cwd when available, otherwise the historical default.
    if (cwd[0] != '\0')
        cached = normalizeDir(cwd);
    else
        cached = "ms0:/PSP/GAME/OptiCraft";

    MC_LOG_INFO("resources", "[PSP] baseDir fallback: %s\n", cached.c_str());
    return cached;
}
}

std::string PlatformResources::baseDir()
{
    return detectBaseDir();
}

std::string PlatformResources::assetsDir()
{
    return joinSub(baseDir(), "assets");
}

std::string PlatformResources::audioDir()
{
    return joinSub(baseDir(), "resources");
}

std::string PlatformResources::resolveExisting(const std::string& path)
{
    const std::string root = baseDir();
    const bool mounted = AssetPak::mountFrom(root);
    if (mounted && AssetPak::exists(path))
        return AssetPak::makePath(path);

    std::string resolved;
    if (path.rfind("assets/", 0) == 0)
        resolved = joinSub(assetsDir(), path.substr(7).c_str());
    else if (path.rfind("resources/", 0) == 0)
        resolved = joinSub(audioDir(), path.substr(10).c_str());
    else
        resolved = joinSub(root, path.c_str());

    if (pspPathExists(resolved))
        return resolved;

    // CWD-relative fallback: useful when launched from PPSSPP mapped folders.
    std::string cwdRelative = path;
    if (!cwdRelative.empty() && cwdRelative[0] == '/')
        cwdRelative.erase(cwdRelative.begin());
    if (pspPathExists(cwdRelative))
        return cwdRelative;

    static int s_resolveFailLogBudget = 64;
    if (s_resolveFailLogBudget > 0)
    {
        --s_resolveFailLogBudget;
        MC_LOG_WARN("resources", "[PSP] resolve miss: path=%s root=%s mounted=%d resolved=%s cwd=%s\n",
                    path.c_str(), root.c_str(), mounted ? 1 : 0, resolved.c_str(), cwdRelative.c_str());
    }
    return std::string();
}

std::string PlatformResources::resolveAsset(const std::string& input)
{
    std::string path = input;
    if (!path.empty() && path[0] == '/')
        path.erase(path.begin());
    return resolveExisting("assets/" + path);
}

long PlatformResources::fileSize(const std::string& path)
{
    if (AssetPak::isPakPath(path))
        return AssetPak::size(AssetPak::keyOf(path));
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    return file ? static_cast<long>(file.tellg()) : -1L;
}

unsigned char* PlatformResources::loadFile(const std::string& path, unsigned int* outSize)
{
    if (AssetPak::isPakPath(path))
        return AssetPak::load(AssetPak::keyOf(path), outSize);

    if (outSize)
        *outSize = 0;
    const long size = fileSize(path);
    if (size <= 0)
        return nullptr;

    unsigned char* data = static_cast<unsigned char*>(std::malloc(static_cast<std::size_t>(size)));
    if (!data)
        return nullptr;

    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(data), size))
    {
        std::free(data);
        return nullptr;
    }
    if (outSize)
        *outSize = static_cast<unsigned int>(size);
    return data;
}

#endif // PSP_PLATFORM
