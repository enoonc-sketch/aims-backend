// ===== AI Models / Core Pack Download =====
var AI_CORE_PACKS = [
  {
    id: 'ai-diagnosis-rules',
    name: 'Analyzer Diagnosis Rule Pack',
    kind: 'ai',
    filename: 'diagnosis_rules.json',
    license: 'MIT',
    purpose: 'Offline fault diagnosis rules for AI Center Diagnosis tab',
    size: '~3.6 KB',
    sample: {
      name: 'Analyzer Diagnosis Rule Pack v1',
      rules: [
        {id: 'drift-n2', symptoms: ['drift'], components: ['Nitrogen'], diagnosis: 'Sensor baseline drift detected', confidence: 0.82, recommendation: 'Perform zero/span calibration within 7 days'},
        {id: 'noise-ch4', symptoms: ['noise'], components: ['Methane'], diagnosis: 'High frequency noise on methane channel', confidence: 0.75, recommendation: 'Check gas supply pressure and filter'},
        {id: 'response-slow', symptoms: ['response'], components: ['*'], diagnosis: 'Slow response time', confidence: 0.7, recommendation: 'Inspect sample line and detector'}
      ],
      default: {diagnosis: 'No matching rule', confidence: 0.4, recommendation: 'Collect more data or escalate'}
    }
  },
  {
    id: 'ai-health-weights',
    name: 'Health Score Weight Pack',
    kind: 'ai',
    filename: 'health_weights.json',
    license: 'MIT',
    purpose: 'Configurable penalties for device health scoring',
    size: '~0.5 KB',
    sample: {
      name: 'Health Score Weight Pack v1',
      base_score: 100,
      penalties: {
        active_alarm_warning: 5,
        active_alarm_critical: 15,
        device_status_warning: 10,
        device_status_fault: 25,
        device_status_offline: 20
      }
    }
  },
  {
    id: 'ai-prediction-baseline',
    name: 'Linear Baseline Prediction Core',
    kind: 'ai',
    filename: 'prediction_baseline.json',
    license: 'MIT',
    purpose: 'Open baseline time-series extrapolation for RUL / trend prediction',
    size: '~0.3 KB',
    sample: {
      name: 'Linear Baseline Prediction Core v1',
      model: 'linear_extrapolation',
      default_horizon_hours: 24,
      min_points: 3
    }
  },
  {
    id: 'ai-rag-prompts',
    name: 'RAG / Chat Prompt Pack',
    kind: 'ai',
    filename: 'rag_prompts.json',
    license: 'MIT',
    purpose: 'System prompts for RAG and offline chat in LLM Chat tab',
    size: '~0.8 KB',
    sample: {
      name: 'RAG Prompt Pack v1',
      offline_preamble: 'Offline AI-core mode. Knowledge base answers only.',
      system_prompt: 'You are an industrial analyzer O&M assistant. Answer based on provided context.'
    }
  },
  {
    id: 'xlsx',
    name: 'SheetJS (xlsx) — Data Analysis',
    kind: 'data',
    filename: 'xlsx.full.min.js',
    license: 'Apache-2.0',
    purpose: 'Parse .xlsx / .xls / .csv for Data Analysis import',
    size: '~950 KB',
    homepage: 'https://cdn.sheetjs.com/xlsx-0.20.3/package/dist/xlsx.full.min.js',
    sample: null
  },
  {
    id: 'chartjs',
    name: 'Chart.js — Data Analysis',
    kind: 'data',
    filename: 'chart.umd.min.js',
    license: 'MIT',
    purpose: 'Trend / curve charts on Data Analysis page',
    size: '~205 KB',
    homepage: 'https://cdn.jsdelivr.net/npm/chart.js@4.4.1/dist/chart.umd.min.js',
    sample: null
  },
  {
    id: 'chartjs-adapter-date',
    name: 'chartjs-adapter-date-fns',
    kind: 'data',
    filename: 'chartjs-adapter-date-fns.bundle.min.js',
    license: 'MIT',
    purpose: 'Time axis adapter for Chart.js on Data Analysis',
    size: '~50 KB',
    homepage: 'https://cdn.jsdelivr.net/npm/chartjs-adapter-date-fns@3.0.0/dist/chartjs-adapter-date-fns.bundle.min.js',
    sample: null
  }
];

function switchAiTab(tab, btn) {
  document.querySelectorAll('#page-ai .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-ai .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('ai-'+tab).classList.add('active');
  if (tab === 'models') { refreshAiModels(); loadPyPackages(); loadNativeEngines(); }
  if (tab === 'engine') { loadPyPackages(); }
  if (tab === 'chat') loadChatModelOptions();
  var bar = document.getElementById('aiPickerBar');
  if (bar) bar.style.display = (tab === 'sel' || tab === 'models' || tab === 'engine') ? 'none' : '';
  if (tab === 'sel') aiLoadFacets();
}

// ===== Runtime local-AI package installer (llama-cpp-python etc.) =====
function aiIsEnginePkg(p) { return /^llama-/.test(p.id); }   // llama.cpp 的 CPU / CUDA 构建才是推理引擎；其余是分析依赖

// 1.0.14 修复：这里曾经还有第二个同名 aiJump(id) 定义（滚动到元素），
// 它会覆盖上面那个菜单版 aiJump(menu)，导致 AI 中心的"↗"跳转全部失效
// （aiJump('maint')/aiJump('danal') 去找 id="maint" 的元素，根本不存在）。
// 本树里滚动版没有任何调用点，直接删掉，菜单版 aiJump 是唯一的 aiJump。
function aiGoModelsTab() {
  var b = document.querySelector('#page-ai .tab-btn[onclick*="\'models\'"]');
  if (b) switchAiTab('models', b);
}
function aiGoEngineTab() {
  var b = document.querySelector('#page-ai .tab-btn[onclick*="\'engine\'"]');
  if (b) switchAiTab('engine', b);
}

// 页面顶部的推理引擎状态条：一眼看出“GGUF 模型能不能跑”
function aiRenderEngineBanner(pkgs, errMsg) {
  var wrap = document.getElementById('aiEngineBanner');
  var box = document.getElementById('aiEngineBannerState');
  if (!wrap || !box) return;
  if (!pkgs) {
    wrap.style.background = '#fafafa'; wrap.style.borderColor = '#d9d9d9';
    box.textContent = errMsg || L('Status unavailable', '状态不可用');
    return;
  }
  var ok = pkgs.filter(function(p) { return aiIsEnginePkg(p) && p.installed; })[0];
  if (ok) {
    wrap.style.background = '#f6ffed'; wrap.style.borderColor = '#b7eb8f';
    box.textContent = '✔ ' + L('Installed', '已安装') + ' (llama.cpp' + (ok.version ? ' v' + ok.version : '') + ') — '
      + L('downloaded GGUF models can be used under “Model Status”.', '已下载的 GGUF 模型可在「模型状态」中使用。');
  } else {
    wrap.style.background = '#fffbe6'; wrap.style.borderColor = '#ffe58f';
    box.textContent = '✘ ' + L('Not installed', '未安装') + ' — '
      + L('GGUF models need an inference engine; install one in the “Inference Engine” section below.', 'GGUF 模型需要推理引擎才能运行，请在下方「推理引擎」中安装。');
  }
}

// ===== Runtime local-AI package installer (llama-cpp-python etc.) =====
function loadPyPackages() {
  var list = document.getElementById('pyPackagesList');
  var status = document.getElementById('pyPackagesStatus');
  if (!list) return;
  status.textContent = L('Loading package status...', '正在加载安装包状态...');
  aimsFetch('/ai/packages', {timeout: 15000}).then(function(pkgs) {
    renderPyPackages(pkgs);
    aiRenderEngineBanner(pkgs);
    var engines = pkgs.filter(aiIsEnginePkg);
    var n = engines.filter(function(p) { return p.installed; }).length;
    status.textContent = L(engines.length + ' engine builds available, ' + n + ' installed.',
                           '共 ' + engines.length + ' 个推理引擎版本可选，已安装 ' + n + ' 个。');
  }).catch(function(e) {
    // 没有 httpStatus = 根本没连上后端（不是被拒绝）：直接说清要先启动后端，
    // 否则“无法连接后端”一句看不出下一步该做什么。
    var msg = (e && e.httpStatus) ? ((e && e.message) || '')
      : L('Backend unreachable. Start the backend service first — engines can only be listed and installed while it is running.',
          '无法连接后端。请先启动后端服务，推理引擎只有在后端运行时才能列出和安装。');
    status.textContent = msg;
    aiRenderEngineBanner(null, msg);
  });
}

function pyPkgCardHtml(p) {
  var zh = currentLang === 'zh';
  var name = zh ? p.name : p.name_en;
  var desc = zh ? p.description : p.description_en;
  var statusBadge = p.installed
    ? '<span class="tag tg" style="font-size:11px">' + (zh ? '已安装' : 'Installed') + (p.version ? (' v' + p.version) : '') + '</span>'
    : '<span class="tag to" style="font-size:11px">' + (zh ? '未安装' : 'Not installed') + '</span>';
  return '<div class="py-pkg-card" style="border:1px solid #e8e8e8;border-radius:8px;padding:14px;background:#fff">'
    + '<div style="display:flex;justify-content:space-between;align-items:start;margin-bottom:8px;gap:8px">'
    + '<strong style="font-size:14px">' + escHtml(name) + '</strong>' + statusBadge
    + '</div>'
    + '<p style="font-size:12px;color:#666;margin:0 0 12px">' + escHtml(desc) + '</p>'
    + '<button class="btn btn-primary" style="width:100%" onclick="installPyPackage(\'' + escHtml(p.id) + '\', this)">' + (zh ? '安装' : 'Install') + '</button>'
    + '<div class="py-pkg-log" style="font-size:11px;color:#999;margin-top:8px;white-space:pre-wrap;max-height:120px;overflow:auto"></div>'
    + '</div>';
}

function renderPyPackages(pkgs) {
  var eng = document.getElementById('pyPackagesList');
  var deps = document.getElementById('pyDepsList');
  if (eng) eng.innerHTML = pkgs.filter(aiIsEnginePkg).map(pyPkgCardHtml).join('');
  var eng2 = document.getElementById('aiModelsEngineList');     // “模型下载”页里的引擎下载区，同一批引擎构建
  if (eng2) eng2.innerHTML = pkgs.filter(aiIsEnginePkg).map(pyPkgCardHtml).join('');
  if (deps) deps.innerHTML = pkgs.filter(function(p) { return !aiIsEnginePkg(p); }).map(pyPkgCardHtml).join('');
}

