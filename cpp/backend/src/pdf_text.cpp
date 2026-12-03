// PDF text extraction — hardened against zip-bomb OOM, infinite inflate loops,
// O(N^2) prefix copying, and mid-codepoint UTF-8 truncation.
#include "pdf_text.h"

#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string_view>

namespace aims::pdf {
namespace {

constexpr size_t kMaxStreamInflatedBytes = 16u * 1024 * 1024;  // 16 MB per stream
constexpr size_t kMaxTotalTextBytes = 8u * 1024 * 1024;        // 8 MB total extracted text
constexpr size_t kMaxStreams = 2000;                           // stream object cap
constexpr size_t kDictLookbackBytes = 1024;                    // bounded dict scan

bool inflate_stream(const std::string &in, std::string &out) {
    z_stream zs{};
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    zs.avail_in = static_cast<uInt>(std::min<size_t>(in.size(), UINT32_MAX));
    std::string buf;
    unsigned char chunk[32768];
    if (inflateInit(&zs) != Z_OK) return false;
    int rc = Z_OK;
    do {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        const uLong before_out = zs.total_out;
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
            inflateEnd(&zs);
            return false;
        }
        const size_t produced = sizeof(chunk) - zs.avail_out;
        if (buf.size() + produced > kMaxStreamInflatedBytes) {
            inflateEnd(&zs);
            return false;  // Reject decompression bomb
        }
        buf.append(reinterpret_cast<char *>(chunk), produced);
        // Guard against infinite loop on truncated/corrupt streams returning Z_BUF_ERROR
        // with no remaining input and zero output progress.
        if (rc == Z_BUF_ERROR && zs.total_out == before_out) {
            inflateEnd(&zs);
            return false;
        }
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    out = std::move(buf);
    return true;
}

// Truncate UTF-8 string to at most max_bytes without splitting a multi-byte character.
std::string utf8_safe_prefix(const std::string &s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t n = max_bytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
        --n;
    }
    return s.substr(0, n);
}

// Decode a PDF literal string "(...)" starting at pos (after the '('),
// honouring backslash escapes and nested parens. Returns the decoded text.
std::string parse_literal(const std::string &s, size_t &pos) {
    std::string out;
    int depth = 1;
    while (pos < s.size() && depth > 0) {
        char c = s[pos++];
        if (c == '\\' && pos < s.size()) {
            char e = s[pos++];
            switch (e) {
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case '(': out += '('; break;
                case ')': out += ')'; break;
                case '\\': out += '\\'; break;
                default:
                    if (e >= '0' && e <= '7') {
                        int v = e - '0';
                        for (int i = 0; i < 2 && pos < s.size() && s[pos] >= '0' &&
                                        s[pos] <= '7';
                             ++i) {
                            v = v * 8 + (s[pos++] - '0');
                        }
                        out += static_cast<char>(v);
                    } else if (e == '\n') {
                        // line continuation: skip
                    } else if (e == '\r') {
                        if (pos < s.size() && s[pos] == '\n') ++pos;
                    } else {
                        out += e;
                    }
            }
        } else if (c == '(') {
            ++depth;
            out += c;
        } else if (c == ')') {
            --depth;
            if (depth > 0) out += c;
        } else {
            out += c;
        }
    }
    return out;
}

// Extract text from one content stream: (literal) Tj, [(..) n (..)] TJ,
// ' and " operators (single-line string show).
std::string extract_from_stream(const std::string &stream) {
    std::string out;
    size_t i = 0;
    while (i < stream.size() && out.size() < kMaxTotalTextBytes) {
        char c = stream[i];
        if (c == '(') {
            ++i;
            std::string lit = parse_literal(stream, i);
            size_t j = i;
            while (j < stream.size() && std::isspace(static_cast<unsigned char>(stream[j])))
                ++j;
            std::string_view sv(stream);
            std::string_view op = j < sv.size() ? sv.substr(j, 2) : std::string_view{};
            if (op == "Tj" || op == "TJ" || op == "'\"" ||
                (!op.empty() && (op[0] == '"' || op[0] == '\''))) {
                out += lit;
                out += ' ';
            } else if (j < stream.size() && stream[j] == ']') {
                out += lit;
                out += ' ';
            }
            continue;
        }
        if (c == '<' && i + 1 < stream.size() && stream[i + 1] != '<') {
            size_t e = stream.find('>', i + 1);
            if (e == std::string::npos) break;
            std::string_view hex(stream.data() + i + 1, e - i - 1);
            std::string decoded;
            decoded.reserve(hex.size() / 2);
            for (size_t k = 0; k + 1 < hex.size(); k += 2) {
                auto hv = [](char h) {
                    if (h >= '0' && h <= '9') return h - '0';
                    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                    return -1;
                };
                int hi = hv(hex[k]), lo = hv(hex[k + 1]);
                if (hi < 0 || lo < 0) break;
                decoded += static_cast<char>(hi * 16 + lo);
            }
            if (decoded.size() >= 2 && static_cast<unsigned char>(decoded[0]) == 0xFE &&
                static_cast<unsigned char>(decoded[1]) == 0xFF) {
                std::string utf8;
                for (size_t k = 2; k + 1 < decoded.size(); k += 2) {
                    uint32_t cp = (static_cast<unsigned char>(decoded[k]) << 8) |
                                  static_cast<unsigned char>(decoded[k + 1]);
                    if (cp < 0x80) {
                        utf8 += static_cast<char>(cp);
                    } else if (cp < 0x800) {
                        utf8 += static_cast<char>(0xC0 | (cp >> 6));
                        utf8 += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        utf8 += static_cast<char>(0xE0 | (cp >> 12));
                        utf8 += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        utf8 += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                }
                decoded = std::move(utf8);
            }
            out += decoded;
            out += ' ';
            i = e + 1;
            continue;
        }
        ++i;
    }
    return out;
}

}  // namespace

std::optional<PdfText> extract_pdf_text(const std::string &raw) {
    if (raw.size() < 5 || raw.compare(0, 5, "%PDF-") != 0) return std::nullopt;
    if (raw.find("startxref") == std::string::npos) return std::nullopt;

    PdfText result;
    const std::string_view raw_sv(raw);
    size_t pos = 0;
    size_t stream_count = 0;
    while (stream_count < kMaxStreams && result.text.size() < kMaxTotalTextBytes) {
        size_t s = raw.find("stream", pos);
        if (s == std::string::npos) break;
        ++stream_count;
        size_t data_start = s + 6;
        if (data_start < raw.size() && raw[data_start] == '\r') ++data_start;
        if (data_start < raw.size() && raw[data_start] == '\n') ++data_start;
        size_t e = raw.find("endstream", data_start);
        if (e == std::string::npos) break;

        size_t data_end = e;
        while (data_end > data_start &&
               (raw[data_end - 1] == '\n' || raw[data_end - 1] == '\r')) {
            --data_end;
        }

        // Bounded O(1) lookback instead of O(N^2) raw.substr(0, s) copy.
        const size_t look_start = s > kDictLookbackBytes ? s - kDictLookbackBytes : 0;
        std::string_view window = raw_sv.substr(look_start, s - look_start);
        size_t obj_rel = window.rfind("obj");
        std::string_view dict_part =
            obj_rel == std::string_view::npos ? window : window.substr(obj_rel);

        bool flate = dict_part.find("/FlateDecode") != std::string_view::npos;
        bool is_image = dict_part.find("/Subtype /Image") != std::string_view::npos ||
                        dict_part.find("/Subtype/Image") != std::string_view::npos;
        if (!is_image) {
            std::string data = raw.substr(data_start, data_end - data_start);
            std::string content;
            if (flate) {
                if (!inflate_stream(data, content)) content.clear();
            } else {
                content = std::move(data);
            }
            if (!content.empty()) {
                std::string t = extract_from_stream(content);
                if (!t.empty()) {
                    if (result.text.size() + t.size() > kMaxTotalTextBytes) {
                        t = utf8_safe_prefix(t, kMaxTotalTextBytes - result.text.size());
                    }
                    result.text += t;
                    result.text += '\n';
                }
            }
        }
        pos = e + 9;
    }

    size_t p = 0;
    int pages = 0;
    while ((p = raw.find("/Type", p)) != std::string::npos) {
        size_t q = p + 5;
        while (q < raw.size() && std::isspace(static_cast<unsigned char>(raw[q]))) ++q;
        if (raw.compare(q, 5, "/Page") == 0 &&
            (q + 5 >= raw.size() || !std::isalnum(static_cast<unsigned char>(raw[q + 5]))))
            ++pages;
        p = q;
    }
    result.pages = pages > 0 ? pages : 1;

    std::string cleaned;
    cleaned.reserve(result.text.size());
    bool last_space = false;
    for (char c : result.text) {
        if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
            if (!last_space) cleaned += ' ';
            last_space = true;
        } else {
            cleaned += c;
            last_space = false;
        }
    }
    result.text = std::move(cleaned);
    result.chars = static_cast<int>(result.text.size());
    result.excerpt = utf8_safe_prefix(result.text, 500);
    return result;
}

}  // namespace aims::pdf
