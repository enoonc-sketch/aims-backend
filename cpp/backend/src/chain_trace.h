// Full-chain view for one alarm — mirrors app/services/chain_trace.py.
//
//   设备 -> TAG -> 通讯 -> 实时数据 -> 数据质量 -> 报警 -> AI诊断 -> 知识库
//   -> 工单 -> 维修结果 -> AI反馈
//
// Each stage reports its current state; break_points names the broken links.
#pragma once

#include <nlohmann/json.hpp>

#include "db.h"
#include "diagnosis.h"

namespace aims::trace {

nlohmann::json build_chain(db::Db &db, const diag::AlarmInfo &alarm);

}  // namespace aims::trace
