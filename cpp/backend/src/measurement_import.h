// Dataframe -> measurement readings — mirrors
// app/api/v1/measurements.py::_dataframe_to_measurements (wide + long
// layouts). Shared by POST /measurements/import and POST /analysis/import.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "data_chain.h"
#include "table_import.h"

namespace aims::mimp {

struct Converted {
    std::vector<chain::Reading> rows;
    std::vector<std::string> columns_detected;
    std::string time_column;
    std::string format;  // "wide" | "long"
    std::vector<std::string> warnings;
};

// Returns false + err (ValueError-style message) on failure.
bool dataframe_to_measurements(const tbl::TableData &table, int64_t device_id,
                               int64_t import_id,
                               const std::optional<std::string> &time_column,
                               Converted &out, std::string &err);

}  // namespace aims::mimp
