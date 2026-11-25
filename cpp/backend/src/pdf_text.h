// PDF text extraction — mirrors app/services/fault_pdf.py (extract_pdf_text:
// pypdf pages -> text, empty page text counts as a page; no text layer at
// all -> 422). Supports plain (uncompressed) and FlateDecode streams; other
// filters yield an empty page (same net effect as pypdf returning "" for an
// unsupported page) and the caller reports "no text layer" when nothing is
// found anywhere.
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace aims::pdf {

struct PdfText {
    int pages = 0;
    int chars = 0;
    std::string text;
    std::string excerpt;  // first 500 chars
};

// Extract text from a PDF byte string. Returns nullopt when the file is not
// a parseable PDF at all (caller: HTTP 400).
std::optional<PdfText> extract_pdf_text(const std::string &raw);

}  // namespace aims::pdf
