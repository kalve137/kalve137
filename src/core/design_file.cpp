// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/design_file.h"

#include "log/log.h"

#define ZSTD_STATIC_LINKING_ONLY
#include <miniz.h>
#include <zstd.h>

#include <algorithm>
#include <ctime>
#include <format>
#include <map>
#include <memory>
#include <new>
#include <stdexcept>
#include <utility>

namespace kalve137::core {

namespace {

constexpr const char* kTextEntry = "design.json";
constexpr std::string_view kZipStart = "PK";
constexpr int kBlockLevel = 3;
constexpr int kWindowLog = 26;
static_assert(std::uint64_t{1} << kWindowLog == kWidestWindow);

[[noreturn]] void failDamaged()
{
    throw std::runtime_error("The design file is damaged");
}

bool isWithinLimits(std::uint64_t unpacked, std::uint64_t packed)
{
    return unpacked <= kMostUnpackedBytes && unpacked / kMostUnpackedPerPackedByte <= packed;
}

std::string blockEntry(std::size_t index)
{
    return std::format("shapes/{}.zst", index + 1);
}

std::size_t checked(std::size_t result)
{
    if (ZSTD_isError(result) != 0) {
        throw std::runtime_error(std::string("Could not pack the shapes: ") + ZSTD_getErrorName(result));
    }
    return result;
}

void padToLimit(std::string& packed, std::uint64_t unpacked)
{
    if (isWithinLimits(unpacked, packed.size())) {
        return;
    }
    const std::string filler(unpacked / kMostUnpackedPerPackedByte - packed.size(), '\0');
    const std::size_t end = packed.size();
    packed.resize(end + ZSTD_SKIPPABLEHEADERSIZE + filler.size());
    checked(ZSTD_writeSkippableFrame(packed.data() + end, packed.size() - end, filler.data(), filler.size(), 0));
}

MZ_TIME_T fixedTime()
{
    std::tm start{};
    start.tm_year = 80;
    start.tm_mday = 1;
    start.tm_hour = 12;
    start.tm_isdst = -1;
    return std::mktime(&start);
}

class ZipWriter {
public:
    ZipWriter()
    {
        if (mz_zip_writer_init_heap(&m_zip, 0, 0) == MZ_FALSE) {
            throw std::runtime_error("Could not pack the design");
        }
    }
    ~ZipWriter() { mz_zip_writer_end(&m_zip); }
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;

    void add(const std::string& name, const std::string& contents, int level)
    {
        MZ_TIME_T time = fixedTime();
        if (mz_zip_writer_add_mem_ex_v2(&m_zip, name.c_str(), contents.data(), contents.size(), nullptr, 0,
                                        static_cast<mz_uint>(level), 0, 0, &time, nullptr, 0, nullptr, 0) == MZ_FALSE) {
            throw std::runtime_error("Could not pack " + name);
        }
    }

    std::string finish()
    {
        void* buffer = nullptr;
        std::size_t size = 0;
        if (mz_zip_writer_finalize_heap_archive(&m_zip, &buffer, &size) == MZ_FALSE) {
            throw std::runtime_error("Could not pack the design");
        }
        const std::unique_ptr<void, decltype(&mz_free)> owned(buffer, &mz_free);
        return {static_cast<const char*>(buffer), size};
    }

private:
    mz_zip_archive m_zip{};
};

class ZipReader {
public:
    explicit ZipReader(std::string_view bytes) : m_size(bytes.size())
    {
        if (mz_zip_reader_init_mem(&m_zip, bytes.data(), bytes.size(), 0) == MZ_FALSE) {
            failDamaged();
        }
        try {
            for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&m_zip); ++i) {
                mz_zip_archive_file_stat entry;
                if (mz_zip_reader_file_stat(&m_zip, i, &entry) == MZ_FALSE ||
                    !m_entries.emplace(entry.m_filename, entry).second) {
                    failDamaged();
                }
            }
        } catch (...) {
            mz_zip_reader_end(&m_zip);
            throw;
        }
    }
    ~ZipReader() { mz_zip_reader_end(&m_zip); }
    ZipReader(const ZipReader&) = delete;
    ZipReader& operator=(const ZipReader&) = delete;

    std::size_t count() const { return m_entries.size(); }

    std::string read(const std::string& name)
    {
        const auto found = m_entries.find(name);
        if (found == m_entries.end()) {
            failDamaged();
        }
        const mz_zip_archive_file_stat& entry = found->second;
        if (entry.m_is_supported == MZ_FALSE || entry.m_comp_size > m_size ||
            !isWithinLimits(entry.m_uncomp_size, entry.m_comp_size) ||
            entry.m_uncomp_size > kMostUnpackedBytes - m_unpacked) {
            failDamaged();
        }
        m_unpacked += entry.m_uncomp_size;
        std::string contents(static_cast<std::size_t>(entry.m_uncomp_size), '\0');
        if (mz_zip_reader_extract_to_mem(&m_zip, entry.m_file_index, contents.data(), contents.size(), 0) == MZ_FALSE) {
            failDamaged();
        }
        return contents;
    }

private:
    mz_zip_archive m_zip{};
    std::uint64_t m_size;
    std::uint64_t m_unpacked = 0;
    std::map<std::string, mz_zip_archive_file_stat> m_entries;
};

} // namespace

std::string packBlock(std::string_view bytes)
{
    const std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context(ZSTD_createCCtx(), &ZSTD_freeCCtx);
    if (!context) {
        throw std::bad_alloc();
    }
    checked(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, kBlockLevel));
    checked(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_windowLog, kWindowLog));
    checked(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_enableLongDistanceMatching, 1));
    checked(ZSTD_CCtx_setParameter(context.get(), ZSTD_c_checksumFlag, 1));
    std::string packed(ZSTD_compressBound(bytes.size()), '\0');
    packed.resize(checked(ZSTD_compress2(context.get(), packed.data(), packed.size(), bytes.data(), bytes.size())));
    padToLimit(packed, bytes.size());
    packed.shrink_to_fit();
    return packed;
}

std::string unpackBlock(std::string_view packed, std::uint64_t size)
{
    ZSTD_FrameHeader header;
    if (ZSTD_getFrameHeader(&header, packed.data(), packed.size()) != 0 || header.frameContentSize != size ||
        header.windowSize > kWidestWindow || !isWithinLimits(size, packed.size())) {
        failDamaged();
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (ZSTD_decompress(bytes.data(), bytes.size(), packed.data(), packed.size()) != bytes.size()) {
        failDamaged();
    }
    return bytes;
}

std::string toZipBytes(const std::string& text, const std::vector<ShapeBlock>& blocks)
{
    ZipWriter zip;
    zip.add(kTextEntry, text, MZ_BEST_SPEED);
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        zip.add(blockEntry(i), blocks[i].packed, MZ_NO_COMPRESSION);
    }
    return zip.finish();
}

std::string toFileBytes(const std::string& text, const std::vector<ShapeBlock>& blocks)
{
    return blocks.empty() ? text : toZipBytes(text, blocks);
}

DesignFile fromFileBytes(std::string_view bytes)
{
    if (!bytes.starts_with(kZipStart)) {
        return {std::string(bytes), {}};
    }
    ZipReader zip(bytes);
    DesignFile file{zip.read(kTextEntry), {}};
    for (std::size_t i = 0; i + 1 < zip.count(); ++i) {
        try {
            file.blocks.push_back(zip.read(blockEntry(i)));
        } catch (const std::runtime_error&) {
            K137_WARN(Io, "{} can't be read from the design file", blockEntry(i));
            file.blocks.emplace_back();
        }
    }
    return file;
}

std::string textInFile(std::string_view bytes)
{
    return bytes.starts_with(kZipStart) ? ZipReader(bytes).read(kTextEntry) : std::string(bytes);
}

} // namespace kalve137::core
