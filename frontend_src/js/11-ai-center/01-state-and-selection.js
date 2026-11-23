// ===== AI Center <-> other menus: device search / 选型 / deep binding =====
// (AI-DEVICE-BINDING BEGIN)
// One searchable device picker drives Diagnosis / Prediction / Health / Chat; the
// Selection tab ranks devices + models for a requirement; every other menu can jump
// into AI Center with a device pre-selected, and AI Center jumps back out.
var AI_T = {
  en: {
    tabDiag: "Diagnosis", tabPred: "Prediction", tabHealth: "Health", tabApply: "Model Status", tabModels: "Model Download", tabEngine: "Model Engine", msTitle: "Model status", msRefresh: "Refresh", modelsEngineDesc: "Local inference engine for the GGUF models above. Install one that matches your hardware, then restart the backend service.", natEngTitle: "Standalone engine (works in the packaged EXE)", natEngDesc: "Official prebuilt llama.cpp Windows binaries, downloaded from GitHub releases into the data directory. Works in the packaged EXE — no pip, no rebuild. CUDA needs its ~390 MB runtime companion too (about 710 MB total).", pipEngTitle: "Python package install (source / dev mode only)", pipEngDesc: "Installs llama-cpp-python with pip. Refused inside the packaged EXE — use the standalone engine above instead.", engBannerTitle: "Inference engine:", linkModels: "Model Download", linkEngine: "Model Engine", goModels: "Download models / install engine ↗", secModelsTitle: "Model Download", secModelsDesc: "Open-source offline cores used by Diagnosis / Prediction / Health / Model Status. Download packs for local use or offline EXE bundling. Data Analysis chart libraries (Chart.js / xlsx) are also listed.", secEngineTitle: "Inference Engine", secEngineDesc: "To run the GGUF models downloaded above you first need to install a matching inference engine. Pick one for your hardware and restart the backend service afterwards. Installing needs an administrator account and is only available when running from source / dev mode — for a packaged EXE, edit requirements-exe-ai.txt and rerun build_exe.bat.", depsTitle: "Other analysis dependencies", depsDesc: "Used by anomaly detection and trend forecasting.",
    tabSel: 'Selection', pickPh: 'Search devices: code, name, model, location, TAG… or e.g. "online GC H2S"',
    noSel: 'No device selected — search above to pick one', clear: 'Clear',
    pickDevFirst: 'Select a device first (search box above).', noTag: 'No TAG — import tags in Devices/Comm first',
    understood: 'Understood as', matches: '{n} match(es)', showing: 'showing {n}', noMatch: 'No devices match',
    localData: 'offline demo list (backend unreachable)',
    diagSymAuto: 'Auto-detect symptom', diagBtn: 'Diagnose', predBtn: 'Forecast', healthBtn: 'Score', hoursLbl: 'Horizon (h)',
    demoNote: 'Demo output — local demo device or backend unreachable, not a real analysis.',
    loading: 'Working…', failed: 'Request failed', confidence: 'Confidence', symptom: 'Symptom', autoDet: 'auto-detected',
    recommendation: 'Recommendation', mkWo: 'Create work order', woDone: 'Work order created', woOpen: 'Open Maintenance',
    toSop: 'Maintenance SOP', toData: 'Data Analysis', model: 'Model', trend: 'Trend',
    rising: 'Rising', falling: 'Falling', stable: 'Stable', forecast: 'Forecast', ci: '95% band',
    healthy: 'Healthy', attention: 'Attention', critical: 'Critical',
    selHint: 'Describe what you need, or fill in the fields below. Devices are ranked by whether they can measure what you need, then by health, availability, data readiness and open alarms/work orders.',
    selQueryPh: 'e.g. an online GC that measures H2S and CO2 (Chinese queries work too)',
    selCompsPh: 'Required components (comma separated), e.g. H2S, CO2', anyType: 'Any type', anyProto: 'Any protocol',
    selLocPh: 'Location contains…', onlineOnly: 'Online only', minHealth: 'Min health', recommend: 'Recommend',
    reqLbl: 'Requirement', considered: '{n} of {m} devices considered', noCand: 'No device meets the hard constraints.',
    devSec: 'Recommended devices', modSec: 'Recommended models (by fleet evidence)', analyze: 'Analyze with AI',
    health: 'Health', openDev: 'Devices ↗', units: 'units', avgHealth: 'avg health', onlineRate: 'online',
    fitFull: 'Full match', fitPartial: 'Partial', fitNone: 'No match', unitsOf: 'Units on this platform',
    selNeedsBackend: 'Selection needs the backend, which is unreachable.',
    chatScope: 'Chat about selected device:', chatNoDev: '(none)', q1: 'Recommend an online device that can measure H2S',
    q2: 'What is wrong with this device?', q3: 'Which devices are offline?',
    menuDev: 'Devices', menuComm: 'Comm', menuData: 'Data Analysis', menuMaint: 'Maintenance', menuAsset: 'Assets', menuLab: 'Lab', menuDash: 'Dashboard'
  },
  zh: {
    tabDiag: "诊断", tabPred: "预测", tabHealth: "健康评分", tabApply: "模型状态", tabModels: "模型下载", tabEngine: "模型引擎", msTitle: "模型状态", msRefresh: "刷新", modelsEngineDesc: "上面这些 GGUF 模型需要本地推理引擎才能运行。按你的硬件选一个安装，装完重启后端服务。", natEngTitle: "独立推理引擎（EXE 安装版可用）", natEngDesc: "官方 llama.cpp 预编译 Windows 二进制，从 GitHub 发布页下载到数据目录。打包后的 EXE 也能装，不用 pip、不用重新打包。CUDA 版还要再下约 390 MB 的运行时伴生包，合计约 710 MB。", pipEngTitle: "Python 包安装（仅源码 / 开发模式）", pipEngDesc: "用 pip 安装 llama-cpp-python。打包后的 EXE 里会被拒绝，请用上面那个独立引擎。", engBannerTitle: "推理引擎：", linkModels: "模型下载", linkEngine: "模型引擎", goModels: "去下载模型 / 安装引擎 ↗", secModelsTitle: "模型下载", secModelsDesc: "诊断 / 预测 / 健康 / 模型状态使用的开源离线核心包。可下载后本地使用或用于离线 EXE 打包。数据分析图表库（Chart.js / xlsx）一并列出。", secEngineTitle: "推理引擎", secEngineDesc: "运行上面下载的 GGUF 模型，需要先安装对应的推理引擎。根据你的硬件选一个安装，装完建议重启后端服务。安装需要管理员账号，且仅在源码/开发模式运行时可用——如果是打包后的 EXE，需要修改 requirements-exe-ai.txt 并重新运行 build_exe.bat 打包。", depsTitle: "其他分析依赖", depsDesc: "异常检测与趋势预测会用到。",
    tabSel: '选型', pickPh: '搜索设备：编号、名称、型号、位置、TAG… 或输入 "在线 色谱 硫化氢"',
    noSel: '尚未选择设备 —— 请在上方搜索并选择', clear: '清除',
    pickDevFirst: '请先在上方搜索框选择一台设备。', noTag: '该设备暂无 TAG —— 请先在 Devices/Comm 导入 TAG',
    understood: '识别为', matches: '匹配 {n} 台', showing: '显示 {n} 台', noMatch: '没有匹配的设备',
    localData: '离线演示列表（后端不可达）',
    diagSymAuto: '自动识别症状', diagBtn: '诊断', predBtn: '预测', healthBtn: '评分', hoursLbl: '预测时长(小时)',
    demoNote: '演示输出 —— 本地演示设备或后端不可达，并非真实分析。',
    loading: '处理中…', failed: '请求失败', confidence: '置信度', symptom: '症状', autoDet: '自动识别',
    recommendation: '建议', mkWo: '创建工单', woDone: '工单已创建', woOpen: '打开维护页',
    toSop: '维护 SOP', toData: '数据分析', model: '模型', trend: '趋势',
    rising: '上升', falling: '下降', stable: '平稳', forecast: '预测值', ci: '95% 区间',
    healthy: '健康', attention: '需关注', critical: '严重',
    selHint: '描述你的需求，或填写下面的字段。系统先看设备能否测量所需组分，再综合健康分、可用性、数据就绪度以及未处理的报警/工单来排序。',
    selQueryPh: '例：需要能测硫化氢和二氧化碳的在线色谱（也支持英文描述）',
    selCompsPh: '需测组分（逗号分隔），例如 H2S, CO2', anyType: '任意类型', anyProto: '任意协议',
    selLocPh: '位置包含…', onlineOnly: '仅在线', minHealth: '最低健康分', recommend: '推荐',
    reqLbl: '需求', considered: '共 {m} 台设备，{n} 台通过硬性条件', noCand: '没有设备满足硬性条件。',
    devSec: '推荐设备', modSec: '推荐型号（基于本平台运行数据）', analyze: '用 AI 分析',
    health: '健康评分', openDev: '设备页 ↗', units: '台', avgHealth: '平均健康分', onlineRate: '在线率',
    fitFull: '完全满足', fitPartial: '部分满足', fitNone: '不满足', unitsOf: '本平台该型号设备',
    selNeedsBackend: '选型需要后端，但后端不可达。',
    chatScope: '围绕所选设备对话：', chatNoDev: '（未选择）', q1: '推荐一台能测 H2S 的在线设备',
    q2: '这台设备有什么问题？', q3: '有哪些设备离线？',
    menuDev: '设备', menuComm: '通讯', menuData: '数据分析', menuMaint: '维护', menuAsset: '资产', menuLab: '实验室', menuDash: '概览'
  }
};

