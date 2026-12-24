#include "Profiler/Serialization.h"

#include <cstdio>

#include "Marks.h"

namespace snf::profiler::detail {

namespace {

// Appends @p s as a JSON string literal (quotes included).
void appendJsonString(std::string& out, const char* s) {
    static const char* const kHex = "0123456789abcdef";
    out += '"';
    for (const char* p = s ? s : ""; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out += kHex[c >> 4];
                    out += kHex[c & 0xF];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    out += '"';
}

void appendJsonString(std::string& out, const std::string& s) {
    appendJsonString(out, s.c_str());
}

// Text comes from the application and may not be valid UTF-8 (or was cut in the
// middle of a character). A browser closes the connection on an invalid text
// frame, so bad bytes become U+FFFD.
std::string toValidUtf8(const std::string& in)
{
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size();) {
        const auto byte = [&](size_t k) { return static_cast<unsigned char>(in[k]); };
        const unsigned char c = byte(i);
        size_t length = 0;
        if (c < 0x80)
            length = 1;
        else if (c >= 0xC2 && c <= 0xDF)
            length = 2;
        else if (c >= 0xE0 && c <= 0xEF)
            length = 3;
        else if (c >= 0xF0 && c <= 0xF4)
            length = 4;

        bool valid = length != 0 && i + length <= in.size();
        for (size_t k = 1; valid && k < length; ++k) valid = (byte(i + k) & 0xC0) == 0x80;
        // Overlong forms, surrogates and values above U+10FFFF.
        if (valid && c == 0xE0) valid = byte(i + 1) >= 0xA0;
        if (valid && c == 0xED) valid = byte(i + 1) <= 0x9F;
        if (valid && c == 0xF0) valid = byte(i + 1) >= 0x90;
        if (valid && c == 0xF4) valid = byte(i + 1) <= 0x8F;

        if (valid) {
            out.append(in, i, length);
            i += length;
        } else {
            out += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return out;
}

// Span names are nearly always plain ASCII: only copy the ones that are not.
void appendName(std::string& out, const char* name)
{
    const char* p = name ? name : "";
    while (*p && static_cast<unsigned char>(*p) < 0x80) ++p;
    if (*p)
        appendJsonString(out, toValidUtf8(name));
    else
        appendJsonString(out, name);
}

char phaseChar(EventPhase phase) {
    switch (phase) {
        case EventPhase::BEGIN: return 'B';
        case EventPhase::END:   return 'E';
        case EventPhase::QUEUED:
            return 'Q';
        default:                return 'I';  // INSTANT, ALLOC, FREE
    }
}

void appendEvent(std::string& out, const TraceEvent& e) {
    out += R"({"ph":")";
    out += phaseChar(e.phase);
    out += R"(","cat":)";
    appendName(out, e.category);
    out += R"(,"name":)";
    appendName(out, e.name);
    // Nanoseconds, the same unit as "mem" and "sys".
    out += R"(,"ts":)";
    out += std::to_string(e.timestamp_ns);
    out += R"(,"tid":)";
    out += std::to_string(e.thread_id);
    if (e.phase == EventPhase::BEGIN || e.phase == EventPhase::END) {
        out += R"(,"d":)";
        out += std::to_string(e.depth);
        if (e.cpu_ns != 0) {
            out += R"(,"cpu":)";
            out += std::to_string(e.cpu_ns);
        }
    }
    if (e.phase == EventPhase::QUEUED) {
        out += R"(,"d":)";
        out += std::to_string(e.depth);
        out += R"(,"ns":)";
        out += std::to_string(e.queued_ns);
    }
    if (e.phase == EventPhase::ALLOC) {
        out += R"(,"bytes":)";
        out += std::to_string(e.payload_bytes);
    }
    out += '}';
}

} // namespace

std::string serializeEvent(const TraceEvent& e) {
    std::string out;
    out.reserve(128);
    appendEvent(out, e);
    return out;
}

std::string serializeEventBatch(const TraceEvent* events, size_t count, uint64_t dropped, uint64_t first)
{
    std::string out;
    out.reserve(80 + count * 96);
    out += R"({"type":"spans","dropped":)";
    out += std::to_string(dropped);
    out += R"(,"first":)";
    out += std::to_string(first);
    out += R"(,"events":[)";
    for (size_t i = 0; i < count; ++i) {
        if (i) out += ',';
        appendEvent(out, events[i]);
    }
    out += "]}";
    return out;
}

void appendJsonText(std::string& out, const std::string& text) { appendJsonString(out, toValidUtf8(text)); }

std::string serializeMarks(const std::vector<Mark>& marks, uint64_t dropped)
{
    std::string out = R"({"type":"marks","dropped":)";
    out += std::to_string(dropped);
    out += R"(,"events":[)";
    bool first = true;
    for (const Mark& mark : marks) {
        if (! first) out += ',';
        first = false;
        out += mark.isLog ? R"({"kind":"log","level":")" : R"({"kind":"mark")";
        if (mark.isLog) {
            out += logLevelToString(mark.level);
            out += '"';
        }
        out += R"(,"seq":)";
        out += std::to_string(mark.sequence);
        out += R"(,"ts":)";
        out += std::to_string(mark.timestamp_ns);
        out += R"(,"wall":)";
        out += std::to_string(mark.wall_ms);
        out += R"(,"tid":)";
        out += std::to_string(mark.thread_id);
        out += R"(,"cat":)";
        appendJsonText(out, mark.category);
        out += R"(,"text":)";
        appendJsonText(out, mark.text);
        out += '}';
    }
    out += "]}";
    return out;
}

std::string serializeMemSnapshot(const MemSnapshot& snap, uint64_t ts_ns) {
    std::string out = R"({"type":"mem","ts":)";
    out += std::to_string(ts_ns);
    out += R"(,"live":)";
    out += std::to_string(snap.live_count);
    out += R"(,"bytes":)";
    out += std::to_string(snap.live_bytes);
    out += R"(,"peak":)";
    out += std::to_string(snap.peak_bytes);
    out += R"(,"high":)";
    out += std::to_string(snap.high_bytes);
    out += '}';
    return out;
}

std::string serializeSysSample(const SysSample& s) {
    std::string out = R"({"type":"sys","ts":)";
    out += std::to_string(s.timestamp_ns);

    out += R"(,"cpu":[)";
    for (size_t i = 0; i < s.cpu_usage.size(); ++i) {
        if (i) out += ',';
        char tmp[32];
        std::snprintf(tmp, sizeof(tmp), "%.4f", static_cast<double>(s.cpu_usage[i]));
        out += tmp;
    }

    out += R"(],"ram_used":)";
    out += std::to_string(s.ram_used_bytes);
    out += R"(,"ram_free":)";
    out += std::to_string(s.ram_free_bytes);

    out += R"(,"net":{)";
    bool first = true;
    for (const auto& [iface, stat] : s.net) {
        if (!first) out += ',';
        first = false;
        appendJsonString(out, iface);
        out += R"(:{"rx_Bps":)";
        out += std::to_string(stat.rx_Bps);
        out += R"(,"tx_Bps":)";
        out += std::to_string(stat.tx_Bps);
        out += '}';
    }
    char process[80];
    std::snprintf(process,
                  sizeof(process),
                  R"(},"proc":{"cpu":%.4f,"ram":%llu)",
                  static_cast<double>(s.process_cpu),
                  static_cast<unsigned long long>(s.process_ram_bytes));
    out += process;
    out += R"(},"threads":{)";
    first = true;
    for (const auto& [id, usage] : s.thread_cpu) {
        if (! first) out += ',';
        first = false;
        char tmp[48];
        std::snprintf(tmp, sizeof(tmp), "\"%u\":%.4f", static_cast<unsigned>(id), static_cast<double>(usage));
        out += tmp;
    }
    out += "}}";
    return out;
}

} // namespace snf::profiler::detail
