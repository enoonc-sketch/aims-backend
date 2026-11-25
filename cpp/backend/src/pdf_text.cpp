// PDF text extraction — see pdf_text.h.
#include "pdf_text.h"

#include <zlib.h>

#include <algorithm>
#include <cstdint>

namespace aims::pdf {
namespace {

bool inflate_stream(const std::string &in, std::string &out) {
    z_stream zs{};
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    zs.avail_in = static_cast<uInt>(in.size());
    std::string buf;
    unsigned char chunk[32768];
    if (inflateInit(&zs) != Z_OK) return false;
    int rc;
    do {
        zs.next_out = chunk;
        zs.avail_out = sizeof(chunk);
        rc = inflate(&zs, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END && rc != Z_BUF_ERROR) {
            inflateEnd(&zs);
            return false;
        }
        buf.append(reinterpret_cast<char *>(chunk), sizeof(chunk) - zs.avail_out);
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    out = buf;
    return true;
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
    while (i < stream.size()) {
        char c = stream[i];
        if (c == '(') {
            ++i;
            std::string lit = parse_literal(stream, i);
            // Look ahead: Tj / TJ / ' / " follows (after whitespace).
            size_t j = i;
            while (j < stream.size() && std::isspace(static_cast<unsigned char>(stream[j])))
                ++j;
            std::string op = stream.substr(j, 2);
            if (op == "Tj" || op == "TJ" || op == "'\"" || op == "\"" || op == "'") {
                out += lit;
                out += ' ';
            } else if (j < stream.size() && stream[j] == ']') {
                // inside a TJ array: the next token may be another string
                out += lit;
                out += ' ';
            }
            continue;
        }
        if (c == '<' && i + 1 < stream.size() && stream[i + 1] != '<') {
            // Hex string <...>
            size_t e = stream.find('>', i + 1);
            if (e == std::string::npos) break;
            std::string hex = stream.substr(i + 1, e - i - 1);
            std::string decoded;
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
            // UTF-16BE with BOM -> UTF-8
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
                decoded = utf8;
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
    // pypdf needs the xref table to locate objects: a file without a
    // startxref pointer fails PdfReader init ("Stream has ended
    // unexpectedly"). The old code accepted such files and extracted text
    // from their streams, so fault-pdf returned 200 where Python returns
    // 422. XRef-stream PDFs still carry startxref, so this is safe.
    if (raw.find("startxref") == std::string::npos) return std::nullopt;
    PdfText result;
    // Find all stream...endstream objects.
    size_t pos = 0;
    while (true) {
        size_t s = raw.find("stream", pos);
        if (s == std::string::npos) break;
        size_t data_start = s + 6;
        if (data_start < raw.size() && raw[data_start] == '\r') ++data_start;
        if (data_start < raw.size() && raw[data_start] == '\n') ++data_start;
        size_t e = raw.find("endstream", data_start);
        if (e == std::string::npos) break;
        std::string data = raw.substr(data_start, e - data_start);
        // Trim trailing newline(s) before endstream.
        while (!data.empty() && (data.back() == '\n' || data.back() == '\r'))
            data.pop_back();
        // Decide whether this stream is a content stream: look at the
        // object dictionary just before "stream" for /FlateDecode or the
        // absence of /Image /Font markers. Heuristic used by pypdf-like
        // extractors: try FlateDecode first, then raw text.
        std::string dict = raw.substr(0, s);
        size_t obj_start = dict.rfind("obj", s > 0 ? s - 1 : 0);
        std::string dict_part =
            obj_start == std::string::npos ? dict : dict.substr(obj_start);
        bool flate = dict_part.find("/FlateDecode") != std::string::npos;
        bool is_image = dict_part.find("/Subtype /Image") != std::string::npos ||
                        dict_part.find("/Subtype/Image") != std::string::npos;
        if (!is_image) {
            std::string content = data;
            if (flate) {
                std::string inflated;
                if (inflate_stream(data, inflated)) content = inflated;
                else content.clear();
            }
            if (!content.empty()) {
                std::string t = extract_from_stream(content);
                if (!t.empty()) {
                    result.text += t;
                    result.text += '\n';
                }
            }
        }
        pos = e + 9;
    }
    // Page count: count "/Type /Page" (not /Pages) occurrences.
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
    // Collapse whitespace runs like pypdf's extract_text joins.
    std::string cleaned;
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
    result.text = cleaned;
    result.chars = static_cast<int>(result.text.size());
    result.excerpt = result.text.substr(0, 500);
    return result;
}

}  // namespace aims::pdf
