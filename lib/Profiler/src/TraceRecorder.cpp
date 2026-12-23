#include "TraceRecorder.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <system_error>
#include <utility>
#include <vector>

#ifdef SNF_PROFILER_HAS_ZLIB
#include <zlib.h>
#endif

namespace snf::profiler::detail {

namespace fs = std::filesystem;

namespace {

using Clock = std::chrono::system_clock;

// Blocks per period: how much is lost at once when the oldest one is deleted.
constexpr int kBlocksPerLimit = 10;
constexpr std::chrono::seconds kPruneInterval{60};

#ifdef SNF_PROFILER_HAS_ZLIB
constexpr const char* kSuffix = ".gz";
#else
constexpr const char* kSuffix = "";
#endif

struct Block {
    fs::path path;
    Clock::time_point start;
    unsigned index = 0;
    uint64_t size = 0;
};

// "20261223T221500123Z", UTC.
std::string timeStamp(Clock::time_point time)
{
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(time.time_since_epoch()).count();
    const std::time_t seconds = static_cast<std::time_t>(ms / 1000);
    std::tm utc{};
    ::gmtime_r(&seconds, &utc);
    char text[32];
    const std::size_t length = std::strftime(text, sizeof(text), "%Y%m%dT%H%M%S", &utc);
    std::snprintf(text + length, sizeof(text) - length, "%03dZ", static_cast<int>(ms % 1000));
    return text;
}

std::string blockName(const fs::path& path, Clock::time_point start, unsigned index)
{
    return path.stem().string() + '-' + timeStamp(start) + '-' + std::to_string(index) + path.extension().string();
}

// Only names that blockName() would produce: nothing else is ever deleted.
bool parseBlockName(const fs::path& path, const std::string& name, Block& block)
{
    const std::string prefix = path.stem().string() + '-';
    if (name.compare(0, prefix.size(), prefix) != 0) return false;

    std::tm utc{};
    int ms = 0;
    unsigned index = 0;
    if (std::sscanf(name.c_str() + prefix.size(),
                    "%4d%2d%2dT%2d%2d%2d%3dZ-%u",
                    &utc.tm_year,
                    &utc.tm_mon,
                    &utc.tm_mday,
                    &utc.tm_hour,
                    &utc.tm_min,
                    &utc.tm_sec,
                    &ms,
                    &index) != 8)
        return false;
    utc.tm_year -= 1900;
    utc.tm_mon -= 1;
    block.start = Clock::from_time_t(::timegm(&utc)) + std::chrono::milliseconds(ms);
    block.index = index;
    const std::string plain = blockName(path, block.start, index);
    return name == plain || name == plain + ".gz";  // earlier runs may have been built with or without zlib
}

std::vector<Block> findBlocks(const fs::path& path)
{
    std::vector<Block> blocks;
    const fs::path directory = path.has_parent_path() ? path.parent_path() : fs::path(".");
    std::error_code error;
    for (fs::directory_iterator it(directory, error), end; ! error && it != end; it.increment(error)) {
        Block block;
        block.path = it->path();
        std::error_code fileError;
        if (! parseBlockName(path, block.path.filename().string(), block) ||
            ! fs::is_regular_file(fs::symlink_status(block.path, fileError)))
            continue;
        block.size = fs::file_size(block.path, fileError);
        if (! fileError) blocks.push_back(std::move(block));
    }
    std::sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) {
        return a.start != b.start ? a.start < b.start : a.index < b.index;
    });
    return blocks;
}

}  // namespace

#ifdef SNF_PROFILER_HAS_ZLIB

struct TraceRecorder::Gzip {
    z_stream stream{};
    bool ready = false;

    Gzip()
    {
        // 15 + 16: largest window, gzip header and trailer.
        ready = ::deflateInit2(&stream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) == Z_OK;
    }
    ~Gzip()
    {
        if (ready) ::deflateEnd(&stream);
    }
    Gzip(const Gzip&) = delete;
    Gzip& operator=(const Gzip&) = delete;

    // Returns the bytes written to `file`.
    uint64_t write(std::ofstream& file, const std::string& data, int mode)
    {
        stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
        stream.avail_in = static_cast<uInt>(data.size());
        uint64_t written = 0;
        char buffer[16384];
        do {
            stream.next_out = reinterpret_cast<Bytef*>(buffer);
            stream.avail_out = sizeof(buffer);
            ::deflate(&stream, mode);
            const std::size_t count = sizeof(buffer) - stream.avail_out;
            file.write(buffer, static_cast<std::streamsize>(count));
            written += count;
        } while (stream.avail_out == 0);
        return written;
    }
};

void TraceRecorder::put(const std::string& data)
{
    m_bytes += m_gzip->write(m_file, data, Z_NO_FLUSH);
    m_pending += data.size();
}

void TraceRecorder::sync()
{
    if (m_pending == 0) return;
    m_bytes += m_gzip->write(m_file, {}, Z_SYNC_FLUSH);
    m_pending = 0;
}

uint64_t TraceRecorder::maxSizeWith(uint64_t moreBytes) const
{
    // Data that does not compress grows a little; the rest is for the end of the file.
    const uint64_t pending = m_pending + moreBytes;
    return m_bytes + pending + pending / 1000 + 64;
}

#else

struct TraceRecorder::Gzip {
};

void TraceRecorder::put(const std::string& data)
{
    m_file << data;
    m_bytes += data.size();
}

void TraceRecorder::sync() {}

uint64_t TraceRecorder::maxSizeWith(uint64_t moreBytes) const { return m_bytes + moreBytes; }

#endif

TraceRecorder::TraceRecorder(RecordOptions options, std::function<std::string()> prologue)
    : m_options(std::move(options)), m_prologue(std::move(prologue))
{
    if (m_options.path.empty()) return;
    if (m_options.maxTotalBytes != 0) {
        if (m_options.maxFileBytes == 0)
            m_options.maxFileBytes = std::max<uint64_t>(1, m_options.maxTotalBytes / kBlocksPerLimit);
        m_options.maxFileBytes = std::min(m_options.maxFileBytes, m_options.maxTotalBytes);
    }

    if (m_options.path.has_parent_path()) {
        std::error_code error;
        fs::create_directories(m_options.path.parent_path(), error);  // a failure shows up when opening
    }
    openFile();
    if (isOpen()) std::fprintf(stderr, "[SNFProfiler] recording to %s\n", m_currentPath.c_str());
}

TraceRecorder::~TraceRecorder() { closeFile(); }

void TraceRecorder::closeFile()
{
    if (! m_file.is_open()) return;
#ifdef SNF_PROFILER_HAS_ZLIB
    if (m_gzip) m_gzip->write(m_file, {}, Z_FINISH);
#endif
    m_file.close();
}

void TraceRecorder::write(const std::string& line)
{
    if (! isOpen()) return;
    const uint64_t size = line.size() + 1;
    const uint64_t limit = m_options.maxFileBytes;
    if (limit != 0 && m_hasEvents && maxSizeWith(size) > limit) {
        // The exact size is only known after a sync(): there may be room left.
        sync();
        // A line is never split: one longer than the limit gets a block for itself.
        if (maxSizeWith(size) > limit) openFile();
        if (! isOpen()) return;
    }
    put(line + '\n');
    m_hasEvents = true;
}

void TraceRecorder::flush()
{
    if (! isOpen()) return;
    sync();
    m_file.flush();
    checkErrors();
    if (! isOpen() || m_options.maxAge.count() <= 0) return;

    // A block is deleted whole, so a single one could never get old.
    const auto now = Clock::now();
    if (m_hasEvents && now - m_blockStart >= Clock::duration(m_options.maxAge) / kBlocksPerLimit)
        openFile();
    else if (now >= m_nextPrune)
        prune();
}

void TraceRecorder::openFile()
{
    closeFile();
    m_file.clear();
    m_blockStart = Clock::now();
    m_currentPath = m_options.path;
    if (m_options.limited()) m_currentPath.replace_filename(blockName(m_options.path, m_blockStart, ++m_index));
    m_currentPath += kSuffix;

    if (m_options.limited()) prune();
    m_file.open(m_currentPath, std::ios::trunc | std::ios::binary);
    if (! m_file.is_open()) {
        std::fprintf(stderr, "[SNFProfiler] cannot record to %s\n", m_currentPath.c_str());
        return;
    }
#ifdef SNF_PROFILER_HAS_ZLIB
    m_gzip = std::make_unique<Gzip>();
    if (! m_gzip->ready) {
        std::fprintf(stderr, "[SNFProfiler] cannot record: not enough memory\n");
        m_file.close();
        return;
    }
#endif
    m_bytes = 0;
    m_pending = 0;
    put(m_prologue());
    m_hasEvents = false;
}

void TraceRecorder::prune()
{
    const auto now = Clock::now();
    m_nextPrune = now + kPruneInterval;
    if (m_options.maxAge.count() > 0)
        m_nextPrune = std::min(m_nextPrune, now + Clock::duration(m_options.maxAge) / kBlocksPerLimit);

    std::vector<Block> blocks = findBlocks(m_options.path);
    blocks.erase(
        std::remove_if(blocks.begin(),
                       blocks.end(),
                       [this](const Block& block) { return block.path.filename() == m_currentPath.filename(); }),
        blocks.end());

    // The current block may still grow up to its limit.
    uint64_t total = m_options.maxFileBytes;
    for (const Block& block : blocks) total += block.size;

    for (const Block& block : blocks) {  // oldest first
        const bool tooOld = m_options.maxAge.count() > 0 && now - block.start > m_options.maxAge;
        const bool tooMuch = m_options.maxTotalBytes != 0 && total > m_options.maxTotalBytes;
        if (! tooOld && ! tooMuch) break;
        std::error_code error;
        fs::remove(block.path, error);
        if (error)
            std::fprintf(stderr, "[SNFProfiler] cannot delete %s: %s\n", block.path.c_str(), error.message().c_str());
        else
            total -= block.size;
    }
}

void TraceRecorder::checkErrors()
{
    if (m_file.good()) return;
    std::fprintf(stderr, "[SNFProfiler] cannot write to %s (disk full?), recording stopped\n", m_currentPath.c_str());
    m_file.close();
}

std::vector<RecordingFile> listRecording(const RecordOptions& options)
{
    std::vector<RecordingFile> files;
    if (options.path.empty()) return files;
    // A recording without limits, of this run or of an earlier one.
    for (const char* suffix : {"", ".gz"}) {
        fs::path path = options.path;
        path += suffix;
        std::error_code error;
        if (! fs::is_regular_file(fs::symlink_status(path, error))) continue;
        const auto size = fs::file_size(path, error);
        if (! error) files.push_back({path.filename().string(), size});
    }
    for (const Block& block : findBlocks(options.path)) files.push_back({block.path.filename().string(), block.size});
    return files;
}

bool readRecording(
    const RecordOptions& options, const std::string& name, uint64_t offset, std::size_t length, std::string& out)
{
    // Only what listRecording() names: the request cannot reach any other file.
    const std::vector<RecordingFile> files = listRecording(options);
    if (std::none_of(files.begin(), files.end(), [&](const RecordingFile& file) { return file.name == name; }))
        return false;

    fs::path path = options.path;
    path.replace_filename(name);
    std::ifstream in(path, std::ios::binary);
    if (! in.seekg(static_cast<std::streamoff>(offset))) return false;
    out.resize(length);
    in.read(&out[0], static_cast<std::streamsize>(length));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return true;
}

}  // namespace snf::profiler::detail
