/* ==========================================================================
 *  rosepan_paths.cpp  --  the three roots, resolved once
 *
 *  See rosepan_paths.h for the layout and why it is that layout.
 *
 *  This replaces a twenty-candidate probe that ran per file open: the resolver
 *  used to try $ROSEPAN_DATA_DIR, the executable's directory and seven of its
 *  ancestors, ".", "..", "../..", "../../..", "data", "../data" and
 *  "../../data", each with two path variants, and took the first that opened.
 *  Three things were wrong with it.  It cost up to sixty failed opens per miss,
 *  on a loader that misses often by design.  It was silent -- a stray bin/ in
 *  any ancestor directory won, and the game read the wrong data with no
 *  diagnostic.  And it could not be pointed anywhere, which is the only thing
 *  that helps on a platform where the data is not near the binary at all.
 *
 *  Now each root is decided once, logged, and joined to directly.  Discovery
 *  still walks the same neighbourhood so a build tree needs no configuration,
 *  but a candidate only wins by holding a sentinel that says what it is, and
 *  the answer is written into rosepan.ini so it is visible and editable.
 *
 *  PORT DEVIATION, deliberate, same as libmc.cpp: this file uses
 *  std::filesystem directly rather than going through rosepan_file.  It has to
 *  test for directories and create them, and rosepan_file is a stream API with
 *  no notion of either.  File existence still goes through SDL so that an
 *  Android APK asset -- which is not a filesystem path at all -- answers.
 * ======================================================================== */

#include "rosepan_paths.h"

#include "../rosepan_config.h"

#ifdef __PROSPERO__
#include "../rosepan_ps5.h"
#endif

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_stdinc.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <cstdlib>
#include <cstring>

namespace
{

/* Android hands SDL_GetBasePath() an "assets://" URL rather than a path: the
 * shipped resources live inside the APK and only SDL's I/O layer can open
 * them.  Anything that would hand such a string to std::filesystem has to be
 * skipped, so it is worth one predicate. */
bool IsAssetUrl(const char *path)
{
    return path != nullptr && std::strncmp(path, "assets://", 9) == 0;
}

bool IsSlash(char ch)
{
    return ch == '/' || ch == '\\';
}

/* Existence through SDL, so an APK asset and a real file both answer. */
bool FileExists(const std::string &path)
{
#ifdef __PROSPERO__
    /* (a title's stat is not relied on: the file is opened) */
    return RosePan_Ps5IsFile(path.c_str()) != 0;
#endif
    SDL_IOStream *io = SDL_IOFromFile(path.c_str(), "rb");
    if (io == nullptr)
    {
        return false;
    }
    SDL_CloseIO(io);
    return true;
}

bool DirExists(const std::string &path)
{
#ifdef __PROSPERO__
    /* The console's /data is case-sensitive, and a disc's folders are often
     * copied in lower case (data/cmntex). */
    char spelt[1024];
    return RosePan_Ps5ResolveCase(path.c_str(), spelt, sizeof(spelt)) != 0 &&
           !RosePan_Ps5IsFile(spelt);
#endif
    std::error_code ec;
    return std::filesystem::is_directory(path, ec);
}

/*
 * One separator, one trailing slash: '/' throughout, exactly one at the end, so
 * every join is a plain concatenation.
 *
 * Forward slashes on Windows too.  Win32 accepts them everywhere, and the
 * alternative is a data_folder line in rosepan.ini reading "C:\games\ff2/",
 * which is what mixing SDL_GetBasePath's separator with ours produces.  A path
 * the player is expected to edit should not look like that.
 */
std::string WithTrailingSlash(std::string path)
{
    if (path.empty())
    {
        return "./";
    }
    for (char &ch : path)
    {
        if (ch == '\\')
        {
            ch = '/';
        }
    }
    while (path.size() > 1 && path.back() == '/')
    {
        path.pop_back();
    }
    if (path.back() != '/')
    {
        path += '/';
    }
    return path;
}

/*
 * Normalize a PS2-style name: drop the "device:" prefix, any leading slashes
 * and the ";version" suffix, and turn '\' into '/'.  What comes back is
 * relative to whichever root the caller is about to join it to.
 */
std::string NormalizePs2Path(const char *name)
{
    if (name == nullptr)
    {
        return std::string();
    }

    const char *src = std::strchr(name, ':');
    src = (src != nullptr) ? src + 1 : name;

    while (IsSlash(*src))
    {
        src++;
    }

    std::string out;
    for (; *src != '\0' && *src != ';'; src++)
    {
        out += (*src == '\\') ? '/' : *src;
    }
    return out;
}

/*
 * Reduce a caller-supplied name to a relative path that cannot leave the root
 * it is about to be joined to: no drive letter, no leading separator, no "."
 * or ".." component.  Used for the user directory, where the names come from
 * the ROM ("host0:../bin/data/scene/sceneXX.slt") and must not write outside
 * it.
 */
std::string SanitizeRelative(const char *name)
{
    std::string flat = NormalizePs2Path(name);
    std::string out;
    std::size_t i = 0;

    while (i < flat.size())
    {
        const std::size_t end = flat.find('/', i);
        const std::string part =
            flat.substr(i, end == std::string::npos ? std::string::npos : end - i);

        if (!part.empty() && part != "." && part != "..")
        {
            if (!out.empty())
            {
                out += '/';
            }
            out += part;
        }

        if (end == std::string::npos)
        {
            break;
        }
        i = end + 1;
    }

    return out;
}

/* Drop the last component of a directory path.  Empty when there is nothing
 * left to drop, which is how the ancestor walk terminates. */
std::string ParentOf(const std::string &path)
{
    std::size_t len = path.size();

    while (len > 0 && IsSlash(path[len - 1]))
    {
        len--;
    }
    while (len > 0 && !IsSlash(path[len - 1]))
    {
        len--;
    }
    while (len > 0 && IsSlash(path[len - 1]))
    {
        len--;
    }

    return (len == 0) ? std::string() : path.substr(0, len);
}

/*
 * The neighbourhood a root can be discovered in: the executable's directory
 * and its ancestors, then the working directory and its ancestors.
 *
 * The executable's directory comes first and is the one that does not move.
 * The working directory is anything at all -- a multi-config generator adds a
 * per-configuration level, and an IDE, debugger or launcher sets it to
 * whatever it likes -- so it is a fallback, not a basis.
 */
void AppendSearchRoots(std::vector<std::string> *out)
{
#ifdef __PROSPERO__
    /* A title has no working directory (a relative path is refused) and its
     * executable is in /app0: the game's files go in the user folder,
     * /data/RosePan, or, packaged with the title, in /app0. */
    out->push_back(RosePan_Ps5UserDir());
    out->push_back(RosePan_Ps5AppDir());
    return;
#endif
    const char *base = SDL_GetBasePath();

    if (base != nullptr && base[0] != '\0' && !IsAssetUrl(base))
    {
        std::string dir = base;
        for (int level = 0; level < 8 && !dir.empty(); level++)
        {
            out->push_back(dir);
            dir = ParentOf(dir);
        }
    }

    std::string cwd = ".";
    for (int level = 0; level < 4; level++)
    {
        out->push_back(cwd);
        cwd += "/..";
    }
}

/* ---- the user directory ------------------------------------------------- */

/*
 * Carry a build tree's settings and card over the one time the destination is
 * empty.
 *
 * Until this module existed both lived beside the executable, and moving where
 * they are read from without moving the files themselves would present as the
 * player's saves and settings having vanished.  Guarded on the destination
 * being absent, so it runs once and never overwrites anything.
 */
void MigrateLegacyUserData(const std::string &user_dir)
{
#ifdef __PROSPERO__
    (void)user_dir;
    return; /* (nothing was ever beside the title's executable) */
#endif
    const char *base = SDL_GetBasePath();

    if (base == nullptr || base[0] == '\0' || IsAssetUrl(base))
    {
        return;
    }

    const std::filesystem::path legacy(base);
    const std::filesystem::path target(user_dir);
    std::error_code ec;

    if (std::filesystem::equivalent(legacy, target, ec))
    {
        return;
    }

    struct Item
    {
        const char *name;
        bool        directory;
    };
    static const Item items[] = {
        {"rosepan.ini", false},
        {"memcard", true},
    };

    for (const Item &item : items)
    {
        const std::filesystem::path from = legacy / item.name;
        const std::filesystem::path to   = target / item.name;

        if (std::filesystem::exists(to, ec) || !std::filesystem::exists(from, ec))
        {
            continue;
        }

        if (item.directory)
        {
            std::filesystem::copy(from, to,
                                  std::filesystem::copy_options::recursive, ec);
        }
        else
        {
            std::filesystem::copy_file(from, to, ec);
        }

        if (ec)
        {
            SDL_Log("RosePan paths: could not carry %s over from %s: %s",
                    item.name, base, ec.message().c_str());
            ec.clear();
        }
        else
        {
            SDL_Log("RosePan paths: carried %s over from %s", item.name, base);
        }
    }
}

/*
 * Each of the three roots is computed exactly once, by whichever thread asks
 * first, through a function-local static.  That initialization is serialized by
 * the language, and it has to be: the IOP emulation reads game data on its own
 * thread (MyCdRead() -> sceCdRead()), so the root can genuinely be asked for
 * from two threads at the same time.  A hand-rolled "if (!dir.empty())" cache
 * would be a data race here, not merely a redundant computation.
 */
std::string ComputeUserDir()
{
    std::string dir;

#ifdef __PROSPERO__
    char *pref = SDL_strdup(RosePan_Ps5UserDir());
#else
    char *pref = SDL_GetPrefPath("Mikompilation", "RosePan");
#endif
    if (pref != nullptr && pref[0] != '\0')
    {
        dir = WithTrailingSlash(pref);
        SDL_free(pref);
    }
    else
    {
        if (pref != nullptr)
        {
            SDL_free(pref);
        }
        /* SDL could not name a per-user directory (no HOME, a sandbox with
         * nothing writable).  A relative directory keeps the writers working
         * rather than turning every save into a failure. */
        dir = "RosePan/";
        SDL_Log("RosePan paths: SDL_GetPrefPath failed (%s); writing under %s",
                SDL_GetError(), dir.c_str());
    }

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    MigrateLegacyUserData(dir);

    SDL_Log("RosePan paths: user   = %s", dir.c_str());
    return dir;
}

const std::string &UserDir()
{
    static const std::string dir = ComputeUserDir();
    return dir;
}

/* ---- the data root ----------------------------------------------------- */

/* A disc copied file by file can keep the ISO 9660 version suffix in its host
 * names ("SLUS_214.48;1").  The plain name wins; the suffixed one
 * is the fallback.  Returns the spelling that exists, or an empty string. */
std::string ExistingIsoSpelling(const std::string &path)
{
    if (FileExists(path))
    {
        return path;
    }
    const std::string versioned = path + ";1";
    if (FileExists(versioned))
    {
        return versioned;
    }
#ifdef __PROSPERO__
    /* The console's /data is case-sensitive, and a disc's files are often
     * copied in lower case (data/cmntex/loading.bin). */
    char spelt[1024];
    for (const std::string &name : {path, versioned})
    {
        if (RosePan_Ps5ResolveCase(name.c_str(), spelt, sizeof(spelt)) && FileExists(spelt))
        {
            return spelt;
        }
    }
#endif
    return std::string();
}

/* What makes a directory the game's: Rule of Rose reads loose files off the
 * disc ("cdrom0:\DATA\CMNTEX\LOADING.BIN", "data/...", "mov/..."), no
 * archive, so the data root is the disc's root -- the folder holding DATA --
 * copied file by file.  DATA/CMNTEX is the one directory the ELF names in full. */
bool LooksLikeDataRoot(const std::string &dir)
{
    const std::string root = WithTrailingSlash(dir);

    return DirExists(root + "DATA/CMNTEX");
}

std::string DiscoverDataDir()
{
    std::vector<std::string> candidates;

    AppendSearchRoots(&candidates);

    /* A "data" subdirectory of any of those, which is how the old resolver's
     * "data", "../data" and "../../data" entries were reachable. */
    const std::size_t direct = candidates.size();
    for (std::size_t i = 0; i < direct; i++)
    {
        candidates.push_back(WithTrailingSlash(candidates[i]) + "data");
    }

    for (const std::string &candidate : candidates)
    {
        if (LooksLikeDataRoot(candidate))
        {
            return candidate;
        }
    }

    return std::string();
}

/* Which source the data root came from, for RosePan_PathDataDirSource().  Set by
 * ComputeDataDir() on the way out, so it is written exactly once under the same
 * static-initialization guard that produces the root itself. */
const char *g_data_source = "not found";

std::string ComputeDataDir()
{
    std::string dir;

    /* [paths] data_folder is one of the three sources below, so the file has to
     * have been read before any of them is consulted.  RosePan_ConfigLoad() needs
     * only the user directory, which is resolved independently of this one, so
     * the two cannot deadlock. */
    RosePan_ConfigLoad();

    /*
     * The environment first, so this keeps the precedence the rest of the
     * settings have -- defaults < file < environment -- and a test run against
     * another copy of the data does not have to disturb the file to get it.
     * Deliberately NOT written back for the same reason: an override is a
     * one-off by intent, and persisting it would silently make it permanent.
     */
    const char *env = std::getenv("ROSEPAN_DATA_DIR");
    if (env != nullptr && env[0] != '\0')
    {
        dir = WithTrailingSlash(env);
        g_data_source = "ROSEPAN_DATA_DIR";
        SDL_Log("RosePan paths: data   = %s  (from ROSEPAN_DATA_DIR)", dir.c_str());
        if (!LooksLikeDataRoot(dir))
        {
            SDL_Log("RosePan paths: warning -- no DATA/CMNTEX under "
                    "ROSEPAN_DATA_DIR; the game will not find its files");
        }
        return dir;
    }

    const char       *configured = rosepan_config.paths.data_folder;
    const std::string wanted =
        (configured[0] != '\0') ? WithTrailingSlash(configured) : std::string();

    if (!wanted.empty() && LooksLikeDataRoot(wanted))
    {
        dir = wanted;
        g_data_source = "rosepan.ini";
        SDL_Log("RosePan paths: data   = %s  (from rosepan.ini)", dir.c_str());
        /* Write the tidied form back, so a hand-typed line acquires its
         * trailing slash and loses its backslashes once rather than looking
         * different from every other path in the file forever.  A no-op when
         * the value is already in that form. */
        RosePan_ConfigSetDataFolder(dir.c_str());
        return dir;
    }

    /*
     * Either nothing is configured, or what is configured no longer holds the
     * game -- so look, and prefer what is found.
     *
     * Falling back rather than failing is the point.  The value in the file is
     * an absolute path that discovery itself wrote, and a build tree that moves
     * or a copy of the game handed to someone else takes every such path with
     * it.  Honouring a stale line over a data folder sitting right beside the
     * executable would turn a rename into "the game stopped working", with the
     * cause a line the player never typed.
     */
    const std::string found = DiscoverDataDir();
    if (!found.empty())
    {
        dir = WithTrailingSlash(found);
        g_data_source = "found automatically";
        if (!wanted.empty())
        {
            SDL_Log("RosePan paths: [paths] data_folder = %s holds no DATA/CMNTEX"
                    "; using %s instead", wanted.c_str(),
                    dir.c_str());
        }
        SDL_Log("RosePan paths: data   = %s  (discovered)", dir.c_str());

        /* Record it, so the file says where the game is reading from and the
         * player can repoint it without having to guess the key.  Not on the
         * PS5: the player cannot pick a folder there, so it is looked for at
         * each launch (/data/RosePan, else the title's own folder). */
#ifndef __PROSPERO__
        RosePan_ConfigSetDataFolder(dir.c_str());
#endif
        return dir;
    }

    /* Configured, wrong, and nothing better anywhere.  Keep what was asked for:
     * the loader's diagnostics then name the folder the player chose, which is
     * the thing they can act on. */
    if (!wanted.empty())
    {
        dir = wanted;
        g_data_source = "rosepan.ini";
        SDL_Log("RosePan paths: data   = %s  (from rosepan.ini)", dir.c_str());
        SDL_Log("RosePan paths: warning -- no DATA/CMNTEX there, and "
                "none found near the executable either; the game will not find "
                "its files");
        return dir;
    }

#ifdef __PROSPERO__
    /* The console has no file dialog: say where the files go. */
    RosePan_Ps5Notify("RosePan: game files not found. Copy the disc's files "
                      "(the DATA folder and the rest of the disc's root) to %s",
                      RosePan_Ps5UserDir());
#endif

    /* Nothing found.  The executable's directory is the honest guess and gives
     * the loader's diagnostics a sensible path to name. */
    const char *base = SDL_GetBasePath();
    dir = WithTrailingSlash((base != nullptr && base[0] != '\0') ? base : ".");
    SDL_Log("RosePan paths: no DATA/CMNTEX found near the "
            "executable or the working directory.  Set [paths] data_folder in "
            "%srosepan.ini to the folder holding the game's files.",
            UserDir().c_str());
    SDL_Log("RosePan paths: data   = %s  (fallback)", dir.c_str());
    return dir;
}

const std::string &DataDir()
{
    static const std::string dir = ComputeDataDir();
    return dir;
}

/* ---- the assets root --------------------------------------------------- */

std::string ComputeAssetsDir()
{
    std::string dir;

#ifdef __PROSPERO__
    /* The title folder, read-only. */
    dir = RosePan_Ps5AppDir();
    SDL_Log("RosePan paths: assets = %s", dir.c_str());
    return dir;
#endif

    const char *base = SDL_GetBasePath();

    /* Android: the resources are in the APK and SDL_IOFromFile reads them from
     * a bare relative path.  There is nothing to probe and nothing to log a
     * path for. */
    if (IsAssetUrl(base))
    {
        dir = "";
        SDL_Log("RosePan paths: assets = <APK>");
        return dir;
    }

    std::vector<std::string> candidates;
    AppendSearchRoots(&candidates);

    for (const std::string &candidate : candidates)
    {
        if (DirExists(WithTrailingSlash(candidate) + "resources/shaders"))
        {
            dir = WithTrailingSlash(candidate);
            SDL_Log("RosePan paths: assets = %s", dir.c_str());
            return dir;
        }
    }

    dir = WithTrailingSlash((base != nullptr && base[0] != '\0') ? base : ".");
    SDL_Log("RosePan paths: assets = %s  (no resources/shaders found there -- "
            "shaders and controller mappings will be missing)", dir.c_str());
    return dir;
}

const std::string &AssetsDir()
{
    static const std::string dir = ComputeAssetsDir();
    return dir;
}

/* Copy `value` out, or fail rather than truncate: a silently shortened path is
 * a wrong path. */
int Emit(const std::string &value, char *out, size_t out_size)
{
    if (out == nullptr || out_size == 0)
    {
        return 0;
    }
    if (value.size() + 1 > out_size)
    {
        SDL_Log("RosePan paths: path does not fit %zu bytes: %s", out_size,
                value.c_str());
        out[0] = '\0';
        return 0;
    }
    std::memcpy(out, value.c_str(), value.size() + 1);
    return 1;
}

} // namespace

extern "C" {

const char *RosePan_PathUserDir(void)
{
    return UserDir().c_str();
}

const char *RosePan_PathDataDir(void)
{
    return DataDir().c_str();
}

const char *RosePan_PathAssetsDir(void)
{
    return AssetsDir().c_str();
}

const char *RosePan_PathDataDirSource(void)
{
    DataDir();
    return g_data_source;
}

int RosePan_PathLooksLikeDataDir(const char *dir)
{
    if (dir == nullptr || dir[0] == '\0')
    {
        return 0;
    }
    return LooksLikeDataRoot(dir) ? 1 : 0;
}

int RosePan_PathResolveData(const char *ps2_name, char *out, size_t out_size)
{
    const std::string relative = NormalizePs2Path(ps2_name);

    if (relative.empty())
    {
        if (out != nullptr && out_size != 0)
        {
            out[0] = '\0';
        }
        return 0;
    }

    const std::string root = DataDir();

    /*
     * Three spellings of the same file, all against the one root.  The ROM's
     * table is written relative to the ELF's directory, so every game path
     * arrives as "../bin/data/..." -- dropping that "../" is what lets the data
     * sit in the root itself, which is how every install of this port is laid
     * out.  "bin2" is the second extracted-tree spelling in circulation.
     */
    std::string tried[3];
    int         count = 0;

    tried[count++] = root + relative;

    if (relative.compare(0, 3, "../") == 0)
    {
        tried[count++] = root + relative.substr(3);
    }

    {
        const std::string bare =
            (relative.compare(0, 3, "../") == 0) ? relative.substr(3) : relative;

        if (bare.compare(0, 4, "bin/") == 0)
        {
            tried[count++] = root + "bin2/" + bare.substr(4);
        }
    }

    for (int i = 0; i < count; i++)
    {
        const std::string found = ExistingIsoSpelling(tried[i]);
        if (!found.empty())
        {
            return Emit(found, out, out_size);
        }
    }

    if (out != nullptr && out_size != 0)
    {
        out[0] = '\0';
    }
    return 0;
}

int RosePan_PathResolveAsset(const char *relative, char *out, size_t out_size)
{
    if (relative == nullptr || relative[0] == '\0')
    {
        if (out != nullptr && out_size != 0)
        {
            out[0] = '\0';
        }
        return 0;
    }

    const std::string path = AssetsDir() + relative;

    if (!FileExists(path))
    {
        if (out != nullptr && out_size != 0)
        {
            out[0] = '\0';
        }
        return 0;
    }

    return Emit(path, out, out_size);
}

int RosePan_PathResolveUser(const char *relative, char *out, size_t out_size)
{
    const std::string safe = SanitizeRelative(relative);

    if (safe.empty())
    {
        if (out != nullptr && out_size != 0)
        {
            out[0] = '\0';
        }
        return 0;
    }

    return Emit(UserDir() + safe, out, out_size);
}

int RosePan_PathPrepareUser(const char *relative, char *out, size_t out_size)
{
    char path[1024];

    if (RosePan_PathResolveUser(relative, path, sizeof(path)) == 0)
    {
        if (out != nullptr && out_size != 0)
        {
            out[0] = '\0';
        }
        return 0;
    }

    /* Writers do not create their own directories, and the ROM's debug dumpers
     * name subdirectories that have never existed on the host. */
    const std::string full(path);
    const std::size_t slash = full.find_last_of('/');
    if (slash != std::string::npos)
    {
        const std::string parent = full.substr(0, slash);
        std::error_code   ec;

        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            SDL_Log("RosePan paths: could not create %s: %s", parent.c_str(),
                    ec.message().c_str());
            if (out != nullptr && out_size != 0)
            {
                out[0] = '\0';
            }
            return 0;
        }
    }

    return Emit(full, out, out_size);
}

}
