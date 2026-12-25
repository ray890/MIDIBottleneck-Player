#include "settings_file.h"
#include "../../synths/linux-integrated/settings_file_lock.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace midibn {
namespace gtkui {
namespace {

const char kPortableName[] = "MIDIBottleneck Player.ini";

std::string error_detail(const char* what, int code, const std::string& path)
{
    return std::string("Error ") + std::to_string(code) + " (" + std::strerror(code) + ") while " + what + " " + path;
}

void make_parent_folders(const std::string& path)
{
    // mkdir -p for the folder that holds the file (at most two missing levels: ~/.config and midibottleneck)
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos) return;   // a bare name is in the current folder; a folder of that name was made instead
    std::string folder = path.substr(0, slash);
    for (size_t i = 1; i <= folder.size(); ++i)
        if (i == folder.size() || folder[i] == '/') ::mkdir(folder.substr(0, i).c_str(), 0700);
}

class PosixSettingsIo : public app::SettingsIo {
public:
    explicit PosixSettingsIo(const std::string& path) : path_(path) {}

    ReadResult read(std::string& bytes, std::string& detail) override
    {
        bytes.clear();
        if (path_.empty()) return ReadResult::Missing;
        int fd = ::open(path_.c_str(), O_RDONLY);
        if (fd < 0) {
            if (errno == ENOENT || errno == ENOTDIR) return ReadResult::Missing;
            detail = error_detail("opening", errno, path_);
            return ReadResult::Failed;
        }
        char buffer[4096];
        for (;;) {
            ssize_t got = ::read(fd, buffer, sizeof(buffer));
            if (got < 0) {
                if (errno == EINTR) continue;
                int code = errno;
                ::close(fd);
                bytes.clear();
                detail = error_detail("reading", code, path_);
                return ReadResult::Failed;
            }
            if (got == 0) break;
            bytes.append(buffer, static_cast<size_t>(got));
            if (bytes.size() > midibn::app::kMaximumSettingsFileBytes) break;   // not our file; the parser calls it damaged
        }
        ::close(fd);
        return ReadResult::Ok;
    }

    bool write_atomic(const std::string& bytes, std::string& detail) override
    {
        if (path_.empty()) { detail = "No folder for the settings file was found."; return false; }
        if (lock_ && synths::SettingsFileLock::missed()) { detail = "Another program was saving its settings at the same time and did not finish."; return false; }   // as IniFile::save: never over its half-written file
        make_parent_folders(path_);
        const std::string temp = path_ + ".tmp";
        int fd = ::open(temp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0) { detail = error_detail("creating", errno, temp); return false; }
        size_t done = 0;
        while (done < bytes.size()) {
            ssize_t put = ::write(fd, bytes.data() + done, bytes.size() - done);
            if (put < 0) {
                if (errno == EINTR) continue;
                int code = errno;
                ::close(fd);
                ::unlink(temp.c_str());
                detail = error_detail("writing", code, temp);
                return false;
            }
            done += static_cast<size_t>(put);
        }
        int synced = ::fsync(fd) == 0 || errno == EINVAL ? 0 : errno;   // (EINVAL: a file system without fsync)
        if (::close(fd) != 0 && synced == 0) synced = errno;
        if (synced != 0) { ::unlink(temp.c_str()); detail = error_detail("writing", synced, temp); return false; }
        if (::rename(temp.c_str(), path_.c_str()) != 0) {
            int code = errno;
            ::unlink(temp.c_str());
            detail = error_detail("replacing", code, path_);
            return false;
        }
        return true;
    }

    // LINUXGAPS2 (as PLAYERIDEAS on Windows): the whole damaged file, copied beside it under a name that is still free.
    bool keeps_copies() const override { return !path_.empty(); }
    bool keep_copy(std::string& where, std::string& detail) override
    {
        const int from = ::open(path_.c_str(), O_RDONLY);
        if (from < 0) { detail = error_detail("opening", errno, path_); return false; }
        std::string copy;
        int to = -1, code = 0;
        for (int number = 1; number <= 99 && to < 0; ++number) {
            copy = app::damaged_settings_copy_name(path_, number);
            to = ::open(copy.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
            code = errno;
            if (to < 0 && code != EEXIST) break;
        }
        if (to < 0) { ::close(from); detail = error_detail("creating", code, copy); return false; }
        char piece[65536];
        code = 0;
        for (;;) {
            const ssize_t got = ::read(from, piece, sizeof(piece));
            if (got < 0 && errno == EINTR) continue;
            if (got < 0) code = errno;
            if (got <= 0) break;
            for (ssize_t done = 0; done < got && code == 0;) {
                const ssize_t put = ::write(to, piece + done, static_cast<size_t>(got - done));
                if (put >= 0) done += put;
                else if (errno != EINTR) code = errno;
            }
            if (code != 0) break;
        }
        if (code == 0 && ::fsync(to) != 0 && errno != EINVAL) code = errno;
        if (::close(to) != 0 && code == 0) code = errno;
        ::close(from);
        if (code != 0) { ::unlink(copy.c_str()); detail = error_detail("copying", code, path_); return false; }
        where = copy;
        return true;
    }

    void lock() override { if (!path_.empty()) lock_.reset(new synths::SettingsFileLock(path_)); }   //
    void unlock() override { lock_.reset(); }

private:
    std::unique_ptr<synths::SettingsFileLock> lock_;
    std::string path_;
};

}   // namespace

std::string program_folder()
{
    char buffer[4096];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0) return std::string();
    const std::string exe(buffer, static_cast<size_t>(length));
    const size_t slash = exe.find_last_of('/');
    if (slash == std::string::npos) return std::string();
    return exe.substr(0, slash == 0 ? 1 : slash);
}

std::string default_settings_path(const std::string& programFolder, bool* portable)
{
    if (portable) *portable = false;
    if (!programFolder.empty()) {
        // Portable use: a regular file with this exact name next to the program switches it on (same rule as Windows).
        // In the package the program sits in "bin"; then the package's main folder (with start-player.sh) is checked too,
        // after the program's own folder. The first one found wins.
        std::string folders[2] = { programFolder, std::string() };
        const size_t slash = programFolder.find_last_of('/');
        if (slash != std::string::npos && slash > 0 && programFolder.compare(slash + 1, std::string::npos, "bin") == 0)
            folders[1] = programFolder.substr(0, slash);
        else if (programFolder == "/bin") folders[1] = "/";
        for (const std::string& folder : folders) {
            if (folder.empty()) continue;
            const std::string candidate = (folder == "/" ? std::string() : folder) + "/" + kPortableName;
            struct stat info;
            if (::stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode)) {
                if (portable) *portable = true;
                return candidate;
            }
        }
    }
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0] == '/') return std::string(xdg) + "/midibottleneck/settings.ini";
    const char* home = std::getenv("HOME");
    if (home && home[0] == '/') return std::string(home) + "/.config/midibottleneck/settings.ini";
    return std::string();
}

std::string default_settings_path()
{
    return default_settings_path(program_folder(), nullptr);
}

namespace {
// "NAME", or "MIDIBottleneck Player NAME" in portable mode, in the settings file's folder.
std::string beside_settings(const std::string& explicitSettingsPath, const char* name)
{
    bool portable = false;
    const std::string base = explicitSettingsPath.empty() ? default_settings_path(program_folder(), &portable) : explicitSettingsPath;
    if (base.empty()) return std::string();
    const size_t slash = base.find_last_of('/');
    const std::string folder = slash == std::string::npos ? std::string() : base.substr(0, slash + 1);   // "" = the current folder
    if (slash == std::string::npos && explicitSettingsPath.empty()) return std::string();
    return folder + (portable ? "MIDIBottleneck Player " : "") + name;
}
}   // namespace

std::string default_synth_settings_path(const std::string& explicitSettingsPath) { return beside_settings(explicitSettingsPath, "synth.ini"); }

std::string read_last_folder(const std::string& explicitSettingsPath)
{
    std::string folder, detail;
    PosixSettingsIo file(beside_settings(explicitSettingsPath, "last-folder.txt"));
    if (file.read(folder, detail) != app::SettingsIo::ReadResult::Ok) return std::string();
    if (!folder.empty() && folder.back() == '\n') folder.pop_back();
    struct stat info;
    return !folder.empty() && folder[0] == '/' && ::stat(folder.c_str(), &info) == 0 && S_ISDIR(info.st_mode) ? folder : std::string();
}

void write_last_folder(const std::string& explicitSettingsPath, const std::string& folder)
{
    std::string detail;
    PosixSettingsIo(beside_settings(explicitSettingsPath, "last-folder.txt")).write_atomic(folder + "\n", detail);
}

std::unique_ptr<app::SettingsIo> make_settings_io(const std::string& explicitPath)
{
    return std::unique_ptr<app::SettingsIo>(new PosixSettingsIo(explicitPath.empty() ? default_settings_path() : explicitPath));
}

}   // namespace gtkui
}   // namespace midibn
