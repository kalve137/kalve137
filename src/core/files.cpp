// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/files.h"

#include "log/log.h"

#include <cstdio>
#include <format>
#include <fstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace kalve137::core {

namespace {

constexpr const char* kUnfinishedExtension = ".saving";
constexpr int kHeldRetries = 5;
constexpr std::chrono::milliseconds kHeldRetryDelay{200};

WriteObserver& observer()
{
    static WriteObserver current;
    return current;
}

void tell(WriteStep step, const std::filesystem::path& path)
{
    if (const WriteObserver current = observer()) {
        current(step, path);
    }
}

int processId()
{
#ifdef _WIN32
    return _getpid();
#else
    return getpid();
#endif
}

std::FILE* openForWriting(const std::filesystem::path& file)
{
#ifdef _WIN32
    std::FILE* opened = nullptr;
    return _wfopen_s(&opened, file.c_str(), L"wb") == 0 ? opened : nullptr;
#else
    return std::fopen(file.c_str(), "wb");
#endif
}

bool forceToDisk(std::FILE* file)
{
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return fsync(fileno(file)) == 0;
#endif
}

void forceNameToDisk([[maybe_unused]] const std::filesystem::path& file)
{
#ifndef _WIN32
    const std::filesystem::path parent = file.parent_path();
    const int folder = open(parent.empty() ? "." : parent.c_str(), O_RDONLY | O_DIRECTORY);
    const bool forced = folder >= 0 && fsync(folder) == 0;
    if (folder >= 0) {
        close(folder);
    }
    if (!forced) {
        K137_INFO(Io, "The folder of {} could not be forced to disk", log::utf8(file));
    }
#endif
}

class UnfinishedFile {
public:
    explicit UnfinishedFile(const std::filesystem::path& target) : m_target(linkTarget(target)), m_file(m_target)
    {
        m_file += std::format(".{}{}", processId(), kUnfinishedExtension);
    }
    ~UnfinishedFile()
    {
        if (m_created) {
            std::error_code error;
            std::filesystem::remove(m_file, error);
        }
    }
    UnfinishedFile(const UnfinishedFile&) = delete;
    UnfinishedFile& operator=(const UnfinishedFile&) = delete;

    const std::filesystem::path& path() const { return m_file; }
    const std::filesystem::path& target() const { return m_target; }

    enum class Force { Yes, No };

    void write(const std::string& contents, Force force)
    {
        std::FILE* out = openForWriting(m_file);
        m_created = out != nullptr;
        bool written = m_created && std::fwrite(contents.data(), 1, contents.size(), out) == contents.size() &&
                       std::fflush(out) == 0;
        const bool forced = written && force == Force::Yes && forceToDisk(out);
        written = m_created && std::fclose(out) == 0 && written;
        if (!written) {
            throw std::runtime_error("Could not write " + log::utf8(m_target));
        }
        if (forced) {
            tell(WriteStep::Forced, m_target);
        }
    }

private:
    std::filesystem::path m_target;
    std::filesystem::path m_file;
    bool m_created = false;
};

void replace(const std::filesystem::path& written, const std::filesystem::path& path)
{
    std::error_code error;
    std::filesystem::rename(written, path, error);
    if (!error) {
        return;
    }
    std::error_code unknown;
    const std::filesystem::file_status target = std::filesystem::status(path, unknown);
    const bool isFile = std::filesystem::is_regular_file(target);
    const bool isReadOnly =
        isFile && (target.permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none;
    const bool isHeld = isFile && !isReadOnly && error == std::errc::permission_denied;
    for (int i = 0; isHeld && error && i < kHeldRetries; ++i) {
        std::this_thread::sleep_for(kHeldRetryDelay);
        std::filesystem::rename(written, path, error);
    }
    if (error) {
        throw std::runtime_error("Could not replace " + log::utf8(path) +
                                 (isReadOnly ? ", it is read-only"
                                  : isHeld   ? ", another program holds it"
                                             : ""));
    }
}

} // namespace

std::optional<FileStamp> stampOf(const std::filesystem::path& file)
{
    std::error_code error;
    FileStamp stamp;
    stamp.size = std::filesystem::file_size(file, error);
    if (error) {
        return std::nullopt;
    }
    stamp.time = std::filesystem::last_write_time(file, error);
    if (error) {
        return std::nullopt;
    }
    return stamp;
}

bool isYoungerThan(const std::filesystem::directory_entry& file, std::chrono::minutes age)
{
    if (age <= std::chrono::minutes::zero()) {
        return false;
    }
    std::error_code error;
    const std::filesystem::file_time_type written = file.last_write_time(error);
    return error || std::filesystem::file_time_type::clock::now() - written < age;
}

std::string readFile(const std::filesystem::path& path)
{
    std::error_code error;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const std::streamoff size = in ? std::streamoff(in.tellg()) : -1;
    if (size < 0 || std::filesystem::is_directory(path, error)) {
        throw std::runtime_error("Could not open " + log::utf8(path));
    }
    in.seekg(0);
    std::string contents(static_cast<std::size_t>(size), '\0');
    in.read(contents.data(), size);
    if (in.gcount() != size) {
        throw std::runtime_error("Could not read all of " + log::utf8(path));
    }
    return contents;
}

std::filesystem::path linkTarget(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::is_symlink(path, error)) {
        return path;
    }
    std::filesystem::path target = std::filesystem::canonical(path, error);
    return error ? path : target;
}

std::optional<FileStamp> writeFileAtomically(const std::filesystem::path& path, const std::string& contents,
                                             const std::function<bool(const std::filesystem::path&)>& mayReplace)
{
    UnfinishedFile unfinished(path);
    unfinished.write(contents, UnfinishedFile::Force::Yes);
    const std::optional<FileStamp> stamp = stampOf(unfinished.path());
    if (!stamp) {
        throw std::runtime_error("Could not write " + log::utf8(path));
    }
    if (mayReplace && !mayReplace(unfinished.path())) {
        return std::nullopt;
    }
    replace(unfinished.path(), unfinished.target());
    forceNameToDisk(unfinished.target());
    tell(WriteStep::Replaced, unfinished.target());
    return stamp;
}

void writeFileUnforced(const std::filesystem::path& path, const std::string& contents)
{
    UnfinishedFile unfinished(path);
    unfinished.write(contents, UnfinishedFile::Force::No);
    replace(unfinished.path(), unfinished.target());
    tell(WriteStep::Replaced, unfinished.target());
}

void removeUnfinishedWrites(const std::filesystem::path& folder, std::string_view nameStart, std::chrono::minutes age)
{
    std::error_code error;
    std::error_code kept;
    for (std::filesystem::directory_iterator it(folder, error); !error && it != std::filesystem::end(it);
         it.increment(error)) {
        const std::filesystem::path& file = it->path();
        if (file.extension() == kUnfinishedExtension && log::utf8(file.filename()).starts_with(nameStart) &&
            !isYoungerThan(*it, age)) {
            std::filesystem::remove(file, kept);
        }
    }
}

void observeWrites(WriteObserver next)
{
    observer() = std::move(next);
}

} // namespace kalve137::core
