// Shared table-import engine — see table_import.h.
#include "table_import.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#ifndef _WIN32
#include <iconv.h>
#else
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <zlib.h>

#include <drogon/MultiPart.h>

#include "controllers/audit_api.h"
#include "controllers/controller_common.h"
#include "controllers/stage4_common.h"
#include "controllers/validate.h"
#include "sql_util.h"

namespace aims::tbl {
namespace {

void zip_put16(std::string &out, uint16_t v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
}
void zip_put32(std::string &out, uint32_t v) {
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
    out += static_cast<char>((v >> 16) & 0xFF);
    out += static_cast<char>((v >> 24) & 0xFF);
}
uint16_t zip_get16(const std::string &s, size_t off) {
    return static_cast<uint16_t>(static_cast<unsigned char>(s[off])) |
           (static_cast<uint16_t>(static_cast<unsigned char>(s[off + 1])) << 8);
}
uint32_t zip_get32(const std::string &s, size_t off) {
    return static_cast<uint32_t>(static_cast<unsigned char>(s[off])) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[off + 1])) << 8) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[off + 2])) << 16) |
           (static_cast<uint32_t>(static_cast<unsigned char>(s[off + 3])) << 24);
}

constexpr size_t kMaxZipEntryInflateBytes = 64u * 1024 * 1024;

bool inflate_bytes(const std::string &in, std::string &out, size_t expected) {
    out.clear();
    if (expected > kMaxZipEntryInflateBytes) return false;
    z_stream zs{};
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.data()));
    zs.avail_in = static_cast<uInt>(std::min<size_t>(in.size(), UINT32_MAX));
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    std::string buf;
    buf.reserve(std::min<size_t>(expected, 256u * 1024));
    unsigned char chunk[32768];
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
        if (buf.size() + produced > kMaxZipEntryInflateBytes) {
            inflateEnd(&zs);
            return false;
        }
        buf.append(reinterpret_cast<char *>(chunk), produced);
        if (rc == Z_BUF_ERROR && zs.total_out == before_out) {
            inflateEnd(&zs);
            return false;
        }
    } while (rc != Z_STREAM_END);
    inflateEnd(&zs);
    out = std::move(buf);
    return true;
}

// Minimal XML helpers for the xlsx sheet/sharedStrings parse.
std::string xml_attr(const std::string &tag, const std::string &name) {
    std::string needle = name + "=\"";
    size_t p = tag.find(needle);
    if (p == std::string::npos) return "";
    p += needle.size();
    size_t e = tag.find('"', p);
    return e == std::string::npos ? "" : tag.substr(p, e - p);
}
std::string xml_unescape(std::string s) {
    auto rep = [&](const std::string &from, const std::string &to) {
        size_t p = 0;
        while ((p = s.find(from, p)) != std::string::npos) {
            s.replace(p, from.size(), to);
            p += to.size();
        }
    };
    rep("&lt;", "<");
    rep("&gt;", ">");
    rep("&quot;", "\"");
    rep("&apos;", "'");
    rep("&amp;", "&");
    return s;
}
std::string xml_text_between(const std::string &s, const std::string &open,
                             const std::string &close, size_t from = 0) {
    size_t a = s.find(open, from);
    if (a == std::string::npos) return "";
    a += open.size();
    size_t b = s.find(close, a);
    if (b == std::string::npos) return "";
    return s.substr(a, b - a);
}

// Parse one worksheet XML into rows of cell strings (shared-string aware).
std::vector<std::vector<std::string>> parse_sheet_xml(
    const std::string &xml, const std::vector<std::string> &shared) {
    std::vector<std::vector<std::string>> rows;
    size_t pos = 0;
    while (true) {
        size_t rs = xml.find("<row", pos);
        if (rs == std::string::npos) break;
        size_t re = xml.find("</row>", rs);
        if (re == std::string::npos) break;
        std::string row_xml = xml.substr(rs, re - rs);
        std::vector<std::string> row;
        size_t cp = 0;
        while (true) {
            size_t cs = row_xml.find("<c ", cp);
            if (cs == std::string::npos) cs = row_xml.find("<c>", cp);
            if (cs == std::string::npos) break;
            size_t ce = row_xml.find("</c>", cs);
            if (ce == std::string::npos) break;
            std::string cell = row_xml.substr(cs, ce - cs);
            std::string t = xml_attr(cell.substr(0, cell.find('>')), "t");
            std::string v = xml_text_between(cell, "<v>", "</v>");
            std::string is = xml_text_between(cell, "<is>", "</is>");
            if (!is.empty()) {
                std::string txt;
                size_t tp = 0;
                while (true) {
                    size_t ts = is.find("<t", tp);
                    if (ts == std::string::npos) break;
                    size_t gt = is.find('>', ts);
                    if (gt == std::string::npos) break;
                    size_t te = is.find("</t>", gt);
                    if (te == std::string::npos) break;
                    txt += is.substr(gt + 1, te - gt - 1);
                    tp = te + 4;
                }
                row.push_back(xml_unescape(txt));
            } else if (t == "s") {
                try {
                    size_t idx = static_cast<size_t>(std::stoul(v));
                    row.push_back(idx < shared.size() ? shared[idx] : "");
                } catch (...) {
                    row.push_back("");
                }
            } else if (t == "inlineStr") {
                row.push_back(xml_unescape(xml_text_between(cell, "<t>", "</t>")));
            } else {
                row.push_back(xml_unescape(v));
            }
            cp = ce + 4;
        }
        rows.push_back(row);
        pos = re + 6;
    }
    return rows;
}

std::vector<std::string> parse_shared_strings(const std::string &xml) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (true) {
        size_t ss = xml.find("<si>", pos);
        if (ss == std::string::npos) break;
        size_t se = xml.find("</si>", ss);
        if (se == std::string::npos) break;
        std::string si = xml.substr(ss, se - ss);
        std::string txt;
        size_t tp = 0;
        while (true) {
            size_t ts = si.find("<t", tp);
            if (ts == std::string::npos) break;
            size_t gt = si.find('>', ts);
            if (gt == std::string::npos) break;
            size_t te = si.find("</t>", gt);
            if (te == std::string::npos) break;
            txt += si.substr(gt + 1, te - gt - 1);
            tp = te + 4;
        }
        out.push_back(xml_unescape(txt));
        pos = se + 5;
    }
    return out;
}

bool gbk_to_utf8(const std::string &in, std::string &out) {
#ifndef _WIN32
    iconv_t cd = iconv_open("UTF-8", "GBK");
    if (cd == reinterpret_cast<iconv_t>(-1)) return false;
    size_t in_left = in.size();
    char *in_ptr = const_cast<char *>(in.data());
    std::string buf(in.size() * 3 + 16, '\0');
    char *out_ptr = buf.data();
    size_t out_left = buf.size();
    size_t rc = iconv(cd, &in_ptr, &in_left, &out_ptr, &out_left);
    iconv_close(cd);
    if (rc == static_cast<size_t>(-1)) return false;
    buf.resize(buf.size() - out_left);
    out = buf;
    return true;
#else
    if (in.empty()) {
        out.clear();
        return true;
    }
    int wlen = MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, in.data(),
                                   static_cast<int>(in.size()), nullptr, 0);
    if (wlen <= 0) return false;
    std::wstring wide(static_cast<size_t>(wlen), L'\0');
    if (MultiByteToWideChar(936, MB_ERR_INVALID_CHARS, in.data(),
                            static_cast<int>(in.size()), wide.data(), wlen) <= 0) {
        return false;
    }
    int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return false;
    std::string utf8(static_cast<size_t>(ulen), '\0');
    if (WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, utf8.data(), ulen, nullptr, nullptr) <= 0) {
        return false;
    }
    out = std::move(utf8);
    return true;
#endif
}

}  // namespace

std::string lower_ascii(std::string s) { return sql::lower_ascii(s); }
std::string trim_str(const std::string &s) { return sql::trim_ascii(s); }
size_t codepoint_count(const std::string &s) { return sql::char_count(s); }
std::string first_n_codepoints(const std::string &s, size_t n) {
    return sql::truncate_chars(s, n);
}

bool valid_utf8(const std::string &s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = 0;
        uint32_t cp = 0;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            len = 1;
            cp = c & 0x1F;
            if (cp < 2) return false;
        } else if ((c & 0xF0) == 0xE0) {
            len = 2;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 3;
            cp = c & 0x07;
            if (cp > 4) return false;
        } else {
            return false;
        }
        if (i + len >= s.size()) return false;
        for (size_t j = 1; j <= len; ++j) {
            unsigned char cc = static_cast<unsigned char>(s[i + j]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if ((len == 2 && cp < 0x800) || (len == 3 && cp < 0x10000) || cp > 0x10FFFF)
            return false;
        i += len + 1;
    }
    return true;
}

std::string xml_escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c;
        }
    }
    return out;
}

std::string percent_encode_utf8(const std::string &s) {
    static const char *hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }
    return out;
}

std::string sanitize_filename(const std::string &name) {
    std::string s = name;
    size_t slash = s.rfind('/');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    slash = s.rfind('\\');
    if (slash != std::string::npos) s = s.substr(slash + 1);
    std::string out;
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) continue;
        out += static_cast<char>(c);
    }
    while (out.find("..") != std::string::npos) {
        size_t p = out.find("..");
        out.replace(p, 2, ".");
    }
    while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(0, 1);
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) return "upload";
    if (out.size() > 100) {
        size_t dot = out.rfind('.');
        if (dot != std::string::npos && out.size() - dot <= 11) {
            out = out.substr(0, 100 - (out.size() - dot)) + out.substr(dot);
        } else {
            out = out.substr(0, 100);
        }
    }
    return out;
}

uint32_t crc32_of(const std::string &data) {
    return static_cast<uint32_t>(
        crc32(0L, reinterpret_cast<const Bytef *>(data.data()),
              static_cast<uInt>(data.size())));
}

std::string build_zip(const std::vector<std::pair<std::string, std::string>> &entries) {
    std::string out;
    std::vector<std::tuple<std::string, uint32_t, uint32_t, uint32_t>> central;
    // Python zipfile sets general-purpose flag bit 11 (UTF-8) whenever a
    // member name is non-ASCII; without it readers decode names as cp437.
    auto utf8_flag = [](const std::string &name) -> uint16_t {
        for (unsigned char c : name)
            if (c >= 0x80) return 0x800;
        return 0;
    };
    for (const auto &[name, data] : entries) {
        uint32_t offset = static_cast<uint32_t>(out.size());
        uint32_t crc = crc32_of(data);
        out += "PK\x03\x04";
        zip_put16(out, 20);
        zip_put16(out, utf8_flag(name));
        zip_put16(out, 0);  // stored
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put32(out, crc);
        zip_put32(out, static_cast<uint32_t>(data.size()));
        zip_put32(out, static_cast<uint32_t>(data.size()));
        zip_put16(out, static_cast<uint16_t>(name.size()));
        zip_put16(out, 0);
        out += name;
        out += data;
        central.emplace_back(name, crc, static_cast<uint32_t>(data.size()), offset);
    }
    uint32_t cd_offset = static_cast<uint32_t>(out.size());
    for (const auto &[name, crc, size, offset] : central) {
        out += "PK\x01\x02";
        zip_put16(out, 20);
        zip_put16(out, 20);
        zip_put16(out, utf8_flag(name));
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put32(out, crc);
        zip_put32(out, size);
        zip_put32(out, size);
        zip_put16(out, static_cast<uint16_t>(name.size()));
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put16(out, 0);
        zip_put32(out, 0);
        zip_put32(out, offset);
        out += name;
    }
    uint32_t cd_size = static_cast<uint32_t>(out.size()) - cd_offset;
    out += "PK\x05\x06";
    zip_put16(out, 0);
    zip_put16(out, 0);
    zip_put16(out, static_cast<uint16_t>(central.size()));
    zip_put16(out, static_cast<uint16_t>(central.size()));
    zip_put32(out, cd_size);
    zip_put32(out, cd_offset);
    zip_put16(out, 0);
    return out;
}

bool read_zip(const std::string &raw, std::map<std::string, std::string> &entries,
              std::string &err) {
    entries.clear();
    // Find the end-of-central-directory record.
    if (raw.size() < 22) {
        err = "文件不是有效的 ZIP 容器。";
        return false;
    }
    size_t eocd = std::string::npos;
    size_t scan_from = raw.size() > 65557 ? raw.size() - 65557 : 0;
    for (size_t i = raw.size() - 22;; --i) {
        if (raw.compare(i, 4, "PK\x05\x06") == 0) {
            eocd = i;
            break;
        }
        if (i == scan_from) break;
    }
    if (eocd == std::string::npos) {
        err = "文件不是有效的 ZIP 容器。";
        return false;
    }
    uint16_t total = zip_get16(raw, eocd + 10);
    uint32_t cd_offset = zip_get32(raw, eocd + 16);
    if (total > 2000) {
        err = "模板包成员数超过上限（2000）。";
        return false;
    }
    uint64_t uncompressed_total = 0;
    size_t p = cd_offset;
    for (uint16_t i = 0; i < total; ++i) {
        if (p + 46 > raw.size() || raw.compare(p, 4, "PK\x01\x02") != 0) {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        uint16_t method = zip_get16(raw, p + 10);
        uint32_t crc = zip_get32(raw, p + 16);
        uint32_t comp_size = zip_get32(raw, p + 20);
        uint32_t size = zip_get32(raw, p + 24);
        uint16_t name_len = zip_get16(raw, p + 28);
        uint16_t extra_len = zip_get16(raw, p + 30);
        uint16_t comment_len = zip_get16(raw, p + 32);
        uint32_t lh_offset = zip_get32(raw, p + 42);
        if (p + 46 + name_len > raw.size()) {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        std::string name = raw.substr(p + 46, name_len);
        p += 46 + name_len + extra_len + comment_len;
        if (size > 128u * 1024 * 1024) {
            err = "模板包内单文件过大：" + name + "。";
            return false;
        }
        uncompressed_total += size;
        if (uncompressed_total > 256ull * 1024 * 1024) {
            err = "模板包解压后体积异常庞大，疑似 zip 炸弹，已拒绝。";
            return false;
        }
        if (name.empty() || name.back() == '/') continue;
        if (name.find("..") != std::string::npos || name[0] == '/' || name[0] == '\\') {
            err = "模板包包含非法路径条目，已拒绝。";
            return false;
        }
        if (lh_offset + 30 > raw.size() || raw.compare(lh_offset, 4, "PK\x03\x04") != 0) {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        uint16_t lh_name = zip_get16(raw, lh_offset + 26);
        uint16_t lh_extra = zip_get16(raw, lh_offset + 28);
        size_t data_off = lh_offset + 30 + lh_name + lh_extra;
        if (data_off + comp_size > raw.size()) {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        std::string data = raw.substr(data_off, comp_size);
        if (method == 0) {
            // stored
        } else if (method == 8) {
            std::string inflated;
            if (!inflate_bytes(data, inflated, size)) {
                err = "文件不是有效的 ZIP 容器。";
                return false;
            }
            data = inflated;
        } else {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        if (crc32_of(data) != crc) {
            err = "文件不是有效的 ZIP 容器。";
            return false;
        }
        entries[name] = data;
    }
    return true;
}

bool decode_csv_bytes(const std::string &raw, std::string &text) {
    std::string s = raw;
    if (s.rfind("\xEF\xBB\xBF", 0) == 0) s = s.substr(3);
    if (valid_utf8(s)) {
        text = s;
        return true;
    }
    if (gbk_to_utf8(s, text)) return true;
    return false;
}

std::vector<std::vector<std::string>> parse_csv(const std::string &text) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> cur;
    std::string field;
    bool in_quotes = false;
    bool field_started = false;
    size_t i = 0;
    auto end_field = [&] {
        cur.push_back(field);
        field.clear();
        field_started = false;
    };
    auto end_row = [&] {
        end_field();
        rows.push_back(cur);
        cur.clear();
    };
    while (i < text.size()) {
        char c = text[i];
        if (in_quotes) {
            if (c == '"') {
                if (i + 1 < text.size() && text[i + 1] == '"') {
                    field += '"';
                    i += 2;
                } else {
                    in_quotes = false;
                    ++i;
                }
            } else {
                field += c;
                ++i;
            }
        } else if (c == '"' && !field_started && field.empty()) {
            in_quotes = true;
            field_started = true;
            ++i;
        } else if (c == ',') {
            end_field();
            ++i;
        } else if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') i += 2;
            else ++i;
            end_row();
        } else if (c == '\n') {
            ++i;
            end_row();
        } else {
            field += c;
            field_started = true;
            ++i;
        }
    }
    if (in_quotes) throw std::runtime_error("Could not parse CSV file: unterminated quote");
    if (!cur.empty() || !field.empty() || field_started) end_row();
    std::vector<std::vector<std::string>> out;
    for (auto &r : rows) {
        bool all_empty = true;
        for (const auto &f : r)
            if (!trim_str(f).empty()) all_empty = false;
        if (!all_empty) out.push_back(std::move(r));
    }
    return out;
}

bool read_table(const std::string &raw, const std::string &filename, TableData &out,
                std::string &err) {
    std::string ext;
    {
        auto dot = filename.rfind('.');
        if (dot != std::string::npos) ext = lower_ascii(filename.substr(dot + 1));
    }
    if (ext != "csv" && ext != "xlsx" && ext != "xls") {
        err = "Only .csv/.xlsx/.xls files are supported";
        return false;
    }
    if (static_cast<int64_t>(raw.size()) > kMaxUploadBytes) {
        err = "File too large (max 20 MB)";
        return false;
    }
    if (ext == "csv") {
        std::string text;
        if (!decode_csv_bytes(raw, text)) {
            err = "Could not decode CSV file (tried utf-8-sig/gbk/utf-8)";
            return false;
        }
        std::vector<std::vector<std::string>> rows;
        try {
            rows = parse_csv(text);
        } catch (const std::exception &e) {
            err = e.what();
            return false;
        }
        if (rows.empty()) {
            err = "Could not parse CSV file: no header row";
            return false;
        }
        out.headers = rows[0];
        size_t ncols = out.headers.size();
        for (size_t i = 1; i < rows.size(); ++i) {
            if (rows[i].size() > ncols) {
                err = "Could not parse CSV file: row " + std::to_string(i + 1) +
                      " has more fields than the header";
                return false;
            }
            auto r = rows[i];
            while (r.size() < ncols) r.push_back("");
            out.rows.push_back(r);
        }
    } else if (ext == "xlsx") {
        std::map<std::string, std::string> entries;
        std::string zerr;
        if (!read_zip(raw, entries, zerr)) {
            err = "Could not parse " + filename + ": this may not be a valid .xlsx file (" +
                  zerr + ")";
            return false;
        }
        auto sheet_it = entries.find("xl/worksheets/sheet1.xml");
        if (sheet_it == entries.end()) {
            err = "Could not parse " + filename +
                  ": this may not be a valid .xlsx file (no sheet1)";
            return false;
        }
        std::vector<std::string> shared;
        auto ss_it = entries.find("xl/sharedStrings.xml");
        if (ss_it != entries.end()) shared = parse_shared_strings(ss_it->second);
        auto rows = parse_sheet_xml(sheet_it->second, shared);
        if (rows.empty()) {
            err = "Could not parse " + filename + ": no header row";
            return false;
        }
        out.headers = rows[0];
        size_t ncols = out.headers.size();
        for (size_t i = 1; i < rows.size(); ++i) {
            auto r = rows[i];
            if (r.size() > ncols) {
                err = "Could not parse " + filename + ": row " + std::to_string(i + 1) +
                      " has more fields than the header";
                return false;
            }
            while (r.size() < ncols) r.push_back("");
            out.rows.push_back(r);
        }
    } else {
        err = "Server is missing the Excel engine needed to read .xls files "
              "(xlrd is not installed). Try saving as .csv instead, or ask an "
              "admin to install it.";
        return false;
    }
    if (static_cast<int>(out.rows.size()) > kMaxImportRows) {
        err = "Too many rows (max 500000)";
        return false;
    }
    if (static_cast<int>(out.headers.size()) > kMaxImportCols) {
        err = "Too many columns (max 500)";
        return false;
    }
    return true;
}

std::optional<std::string> pick_column(const std::vector<std::string> &headers,
                                       const std::vector<std::string> &candidates) {
    std::map<std::string, std::string> lower_map;
    for (const auto &c : headers) lower_map[lower_ascii(trim_str(c))] = c;
    for (const auto &cand : candidates) {
        auto it = lower_map.find(lower_ascii(cand));
        if (it != lower_map.end()) return it->second;
    }
    for (const auto &cand : candidates) {
        std::string lc = lower_ascii(cand);
        for (const auto &[key, orig] : lower_map) {
            if (key.find(lc) != std::string::npos) return orig;
        }
    }
    return std::nullopt;
}

std::map<std::string, std::string> detect_columns(
    const std::vector<std::string> &headers, const ImportSpec &spec) {
    std::map<std::string, std::string> out;
    for (const auto &[field, candidates] : spec) {
        auto col = pick_column(headers, candidates);
        if (col) out[field] = *col;
    }
    return out;
}

std::optional<std::string> clean_str(const std::optional<std::string> &v) {
    if (!v) return std::nullopt;
    std::string s = trim_str(*v);
    if (s.empty() || lower_ascii(s) == "nan") return std::nullopt;
    return s;
}

std::optional<double> clean_number(const std::optional<std::string> &v) {
    auto s = clean_str(v);
    if (!s) return std::nullopt;
    try {
        size_t used = 0;
        double d = std::stod(*s, &used);
        if (used != s->size()) return std::nullopt;
        return d;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<int64_t> clean_int(const std::optional<std::string> &v) {
    auto n = clean_number(v);
    if (!n) return std::nullopt;
    return static_cast<int64_t>(*n);
}

std::optional<std::string> clean_date(const std::optional<std::string> &v) {
    auto s = clean_str(v);
    if (!s) return std::nullopt;
    std::string t = *s;
    std::replace(t.begin(), t.end(), '/', '-');
    auto tp = sql::parse_iso_wall(t);
    if (!tp) return std::nullopt;
    std::string db = util::format_db(*tp);
    return db.substr(0, 10);
}

std::optional<std::string> clean_datetime(const std::optional<std::string> &v) {
    auto s = clean_str(v);
    if (!s) return std::nullopt;
    std::string t = *s;
    std::replace(t.begin(), t.end(), '/', '-');
    auto tp = sql::parse_iso_wall(t);
    if (!tp) return std::nullopt;
    return util::format_db(*tp);
}

std::optional<std::string> row_value(const std::vector<std::string> &row,
                                     const std::map<std::string, size_t> &col_idx,
                                     const std::map<std::string, std::string> &detected,
                                     const std::string &field) {
    auto dit = detected.find(field);
    if (dit == detected.end()) return std::nullopt;
    auto iit = col_idx.find(dit->second);
    if (iit == col_idx.end() || iit->second >= row.size()) return std::nullopt;
    return row[iit->second];
}

std::string build_xlsx_template(const std::vector<std::string> &headers,
                                const std::vector<std::vector<std::string>> &example_rows) {
    size_t ncols = headers.size();
    // Pad example rows to the header width so shared-string indices line up.
    std::vector<std::vector<std::string>> rows = example_rows;
    for (auto &r : rows) r.resize(ncols, "");
    std::vector<std::string> strings = headers;
    for (const auto &r : rows)
        for (const auto &c : r) strings.push_back(c);
    std::string shared =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<sst xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" count=\"" +
        std::to_string(strings.size()) + "\" uniqueCount=\"" +
        std::to_string(strings.size()) + "\">";
    for (const auto &s : strings) shared += "<si><t>" + xml_escape(s) + "</t></si>";
    shared += "</sst>";
    std::string cols;
    for (size_t c = 0; c < ncols; ++c) {
        size_t longest = codepoint_count(headers[c]);
        for (const auto &r : rows)
            if (c < r.size()) longest = (std::max)(longest, codepoint_count(r[c]));
        cols += "<col min=\"" + std::to_string(c + 1) + "\" max=\"" + std::to_string(c + 1) +
                "\" width=\"" + std::to_string(std::max<size_t>(10, longest + 4)) +
                "\" customWidth=\"1\"/>";
    }
    auto col_letter = [](size_t c) {
        std::string out;
        size_t n = c;
        do {
            out = static_cast<char>('A' + (n % 26)) + out;
            n = n / 26;
            if (n == 0) break;
            n -= 1;
        } while (true);
        return out;
    };
    std::string sheet =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
        "<dimension ref=\"A1:" +
        col_letter(ncols - 1) + std::to_string(1 + rows.size()) + "\"/><cols>" +
        cols + "</cols><sheetData>";
    auto cell_ref = [&](size_t r, size_t c) {
        return col_letter(c) + std::to_string(r + 1);
    };
    for (size_t r = 0; r < 1 + rows.size(); ++r) {
        sheet += "<row r=\"" + std::to_string(r + 1) + "\">";
        for (size_t c = 0; c < ncols; ++c) {
            size_t idx = r == 0 ? c : headers.size() + (r - 1) * ncols + c;
            sheet += "<c r=\"" + cell_ref(r, c) + "\" t=\"s\"><v>" + std::to_string(idx) +
                     "</v></c>";
        }
        sheet += "</row>";
    }
    sheet += "</sheetData></worksheet>";
    return build_zip({
        {"[Content_Types].xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
         "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package."
         "relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
         "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.sheet.main+xml\"/>"
         "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.worksheet+xml\"/>"
         "<Override PartName=\"/xl/sharedStrings.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.sharedStrings+xml\"/>"
         "<Override PartName=\"/xl/styles.xml\" ContentType=\"application/vnd."
         "openxmlformats-officedocument.spreadsheetml.styles+xml\"/></Types>"},
        {"_rels/.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
         "relationships\"><Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/"
         "officeDocument/2006/relationships/officeDocument\" Target=\"xl/workbook.xml\"/>"
         "</Relationships>"},
        {"xl/workbook.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
         "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
         "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>"},
        {"xl/_rels/workbook.xml.rels",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/"
         "relationships\">"
         "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/>"
         "<Relationship Id=\"rId2\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/relationships/sharedStrings\" Target=\"sharedStrings.xml\"/>"
         "<Relationship Id=\"rId3\" Type=\"http://schemas.openxmlformats.org/officeDocument/"
         "2006/relationships/styles\" Target=\"styles.xml\"/></Relationships>"},
        {"xl/worksheets/sheet1.xml", sheet},
        {"xl/sharedStrings.xml", shared},
        {"xl/styles.xml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
         "<styleSheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\">"
         "<fonts count=\"1\"><font><sz val=\"11\"/><name val=\"Calibri\"/></font></fonts>"
         "<fills count=\"2\"><fill><patternFill patternType=\"none\"/></fill>"
         "<fill><patternFill patternType=\"gray125\"/></fill></fills>"
         "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>"
         "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>"
         "<cellXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellXfs>"
         "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles>"
         "</styleSheet>"},
    });
}

bool get_upload_file(const drogon::HttpRequestPtr &req, const std::string &field,
                     UploadedFile &out, drogon::HttpResponsePtr &err_out,
                     const std::vector<std::string> &allowed_exts) {
    using namespace aims::http;
    drogon::MultiPartParser parser;
    if (parser.parse(req) != 0) {
        err_out = error_response(400, "Could not parse multipart upload");
        return false;
    }
    auto files = parser.getFilesMap();
    auto it = files.find(field);
    if (it == files.end()) {
        nlohmann::json problems = nlohmann::json::array();
        val::missing(problems, "body", field, nlohmann::json(nullptr));
        err_out = json_response(422, nlohmann::json{{"detail", problems}});
        return false;
    }
    std::string filename = sanitize_filename(it->second.getFileName());
    std::string ext;
    {
        auto dot = filename.rfind('.');
        if (dot != std::string::npos) ext = lower_ascii(filename.substr(dot + 1));
    }
    std::string allowed;
    for (size_t i = 0; i < allowed_exts.size(); ++i) {
        if (i) allowed += "/";
        allowed += "." + allowed_exts[i];
    }
    bool ok_ext = false;
    for (const auto &e : allowed_exts)
        if (ext == e) ok_ext = true;
    if (!ok_ext) {
        err_out = error_response(400, "Only " + allowed + " files are supported");
        return false;
    }
    std::string raw(it->second.fileContent());
    if (static_cast<int64_t>(raw.size()) > kMaxUploadBytes) {
        err_out = error_response(413, "File too large (max 20 MB)");
        return false;
    }
    if (raw.empty()) {
        err_out = error_response(400, "File is empty");
        return false;
    }
    // Content sniffing (upload_security.inspect_table_bytes).
    if (ext == "xlsx") {
        if (raw.rfind("PK\x03\x04", 0) != 0) {
            err_out = error_response(
                400, "File content is not a valid .xlsx workbook (bad signature)");
            return false;
        }
    } else if (ext == "xls") {
        static const unsigned char ole[] = {0xD0, 0xCF, 0x11, 0xE0,
                                            0xA1, 0xB1, 0x1A, 0xE1};
        if (raw.size() < 8 ||
            std::memcmp(raw.data(), ole, 8) != 0) {
            err_out = error_response(
                400, "File content is not a valid legacy .xls workbook (bad signature)");
            return false;
        }
    } else if (ext == "csv") {
        std::string head = raw.substr(0, 65536);
        if (head.find('\0') != std::string::npos) {
            err_out = error_response(
                400, "File content is not a text CSV file (binary data detected)");
            return false;
        }
        static const char *sigs[] = {"%PDF-", "PK\x03\x04", "\xD0\xCF\x11\xE0",
                                     "\x89PNG", "\xFF\xD8\xFF"};
        for (const char *sig : sigs) {
            if (head.rfind(sig, 0) == 0) {
                err_out = error_response(
                    400, "File content is not a text CSV file (binary format detected)");
                return false;
            }
        }
        size_t ctrl = 0;
        for (unsigned char c : head) {
            if ((c < 0x20 && c != 0x09 && c != 0x0A && c != 0x0D && c != 0x0C) || c == 0x7F)
                ++ctrl;
        }
        if (!head.empty() && static_cast<double>(ctrl) / head.size() > 0.005) {
            err_out = error_response(
                400, "File content is not a text CSV file (control characters detected)");
            return false;
        }
    }
    // Python read_upload() notes {filename, size, sha256} for the
    // AuditMiddleware row; mirror it at the same point (file accepted).
    aims::http::audit_note_upload(filename, static_cast<int64_t>(raw.size()),
                                  aims::http::sha256_hex(raw));
    out = UploadedFile{filename, ext, raw};
    return true;
}

std::map<std::string, std::string> multipart_params(const drogon::HttpRequestPtr &req) {
    drogon::MultiPartParser parser;
    std::map<std::string, std::string> out;
    if (parser.parse(req) != 0) return out;
    for (const auto &[k, v] : parser.getParameters()) out[k] = v;
    return out;
}

nlohmann::json import_result(const std::string &file_name, int row_count,
                             const std::map<std::string, std::string> &detected,
                             int inserted, int updated, int skipped,
                             const std::vector<std::string> &warnings) {
    nlohmann::json det = nlohmann::json::object();
    for (const auto &[k, v] : detected) det[k] = v;
    nlohmann::json out;
    out["file_name"] = file_name;
    out["row_count"] = row_count;
    out["columns_detected"] = det;
    out["inserted"] = inserted;
    out["updated"] = updated;
    out["skipped"] = skipped;
    out["status"] = "done";
    out["warnings"] = warnings;
    return out;
}

}  // namespace aims::tbl
