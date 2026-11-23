function installPyPackage(id, btn) {
  var card = btn.closest('.py-pkg-card');
  var logEl = card ? card.querySelector('.py-pkg-log') : null;
  btn.disabled = true;
  var origText = btn.textContent;
  btn.textContent = L('Installing... (may take a few minutes)', '安装中...(可能需要几分钟)');
  if (logEl) logEl.textContent = '';
  // 必须走 aimsFetch：接口要求超级管理员令牌。以前这里是裸 fetch（不带 Authorization），
  // 所以“安装”按钮即使登录了管理员也一定返回 401。
  aimsFetch('/ai/packages/' + encodeURIComponent(id) + '/install', {method: 'POST', timeout: 20 * 60 * 1000})
    .then(function(body) {
      btn.disabled = false; btn.textContent = origText;
      if (logEl && body && body.log_tail) logEl.textContent = String(body.log_tail).slice(-1000);
      alert(L('Installed! A backend restart is recommended to make sure it takes effect.', '安装完成！建议重启后端服务以确保生效。'));
      loadPyPackages();
    })
    .catch(function(err) {
      btn.disabled = false; btn.textContent = origText;
      var msg = (err && err.message) || L('unknown error', '未知错误');
      if (logEl) logEl.textContent = msg;
      alert(L('Install failed: ', '安装失败：') + msg);
    });
}

function fmtEngineSize(n) {
  if (!n) return '';
  if (n >= 1e9) return (n / 1e9).toFixed(1) + ' GB';
  if (n >= 1e6) return Math.round(n / 1e6) + ' MB';
  return Math.round(n / 1e3) + ' KB';
}

// ===== Standalone native engine installer (Model Download page) =====
// Downloads official prebuilt llama.cpp Windows binaries — the one engine
// install that also works inside the packaged EXE (the pip installer above
// is refused there). Install is superuser-only server-side.
function loadNativeEngines() {
  var list = document.getElementById('aiNativeEnginesList');
  var status = document.getElementById('aiNativeEnginesStatus');
  if (!list) return;
  if (status) status.textContent = L('Loading engine status...', '正在加载引擎状态...');
  aimsFetch('/ai/engines', {timeout: 15000}).then(function(engines) {
    var zh = currentLang === 'zh';
    list.innerHTML = engines.map(function(e) {
      var name = escHtml(zh ? e.name : e.name_en);
      var desc = escHtml(zh ? e.description : e.description_en);
      var badge = e.installed
        ? '<span class="tag tg" style="font-size:11px">' + (zh ? '已安装' : 'Installed') + (e.tag ? (' ' + escHtml(e.tag)) : '') + (e.verify_ok === false ? ' · ' + (zh ? '未验证运行' : 'not verified to run') : '') + '</span>'
        : '<span class="tag to" style="font-size:11px">' + (zh ? '未安装' : 'Not installed') + '</span>';
      var meta = (e.requires ? escHtml(e.requires) : '') + (e.download_size_hint ? ' · ' + (zh ? '约下载 ' : 'about ') + fmtEngineSize(e.download_size_hint) : '');
      var btns = e.installed
        ? '<button class="btn btn-gray" style="width:100%" onclick="uninstallNativeEngine(\'' + jsSq(e.id) + '\', this)">' + (zh ? '卸载' : 'Uninstall') + '</button>'
        : '<button class="btn btn-primary" style="width:100%" onclick="installNativeEngine(\'' + jsSq(e.id) + '\', this)">' + (zh ? '安装' : 'Install') + '</button>';
      return '<div class="py-pkg-card" style="border:1px solid #e8e8e8;border-radius:8px;padding:14px;background:#fff">'
        + '<div style="display:flex;justify-content:space-between;align-items:start;margin-bottom:8px;gap:8px">'
        + '<strong style="font-size:14px">' + name + '</strong>' + badge + '</div>'
        + '<p style="font-size:12px;color:#666;margin:0 0 8px">' + desc + '</p>'
        + '<p style="font-size:12px;color:#999;margin:0 0 12px">' + meta + '</p>'
        + btns
        + '<div class="py-pkg-log" style="font-size:11px;color:#999;margin-top:8px;white-space:pre-wrap;max-height:120px;overflow:auto"></div>'
        + '</div>';
    }).join('');
    var n = engines.filter(function(e) { return e.installed; }).length;
    if (status) status.textContent = L(engines.length + ' standalone engines available, ' + n + ' installed.',
      '共 ' + engines.length + ' 个独立引擎可选，已安装 ' + n + ' 个。');
  }).catch(function(e) {
    if (status) status.textContent = (e && e.message) || L('Engine status unavailable.', '引擎状态不可用。');
  });
}

function installNativeEngine(id, btn) {
  var card = btn.closest('.py-pkg-card');
  var logEl = card ? card.querySelector('.py-pkg-log') : null;
  btn.disabled = true;
  var origText = btn.textContent;
  btn.textContent = L('Installing... (may take a while for large downloads)', '安装中...（大文件下载需要较久）');
  if (logEl) logEl.textContent = '';
  aimsFetch('/ai/engines/' + encodeURIComponent(id) + '/install', {method: 'POST', timeout: 30 * 60 * 1000})
    .then(function(body) {
      btn.disabled = false; btn.textContent = origText;
      var note = (body && body.verify_ok === false)
        ? L(' Installed, but the engine did not pass its startup check — see the card for details.', ' 已安装，但启动自检未通过，详情见卡片。')
        : L(' Installed! The engine is ready to use.', ' 安装完成，引擎已就绪。');
      alert(L('Engine', '引擎') + note);
      loadNativeEngines(); loadPyPackages();
    })
    .catch(function(err) {
      btn.disabled = false; btn.textContent = origText;
      var msg = (err && err.message) || L('unknown error', '未知错误');
      if (logEl) logEl.textContent = msg;
      alert(L('Install failed: ', '安装失败：') + msg);
    });
}

function uninstallNativeEngine(id, btn) {
  if (!confirm(L('Uninstall this standalone engine? Downloaded model files are not affected.', '确定卸载这个独立引擎吗？已下载的模型文件不受影响。'))) return;
  btn.disabled = true;
  aimsFetch('/ai/engines/' + encodeURIComponent(id) + '?confirm=true', {method: 'DELETE', timeout: 60000})
    .then(function() { loadNativeEngines(); })
    .catch(function(err) {
      btn.disabled = false;
      alert(L('Uninstall failed: ', '卸载失败：') + ((err && err.message) || L('unknown error', '未知错误')));
    });
}

function refreshAiModels() {
  var list = document.getElementById('aiModelsList');
  var status = document.getElementById('aiModelsStatus');
  if (!list) return;
  status.textContent = 'Loading model/core status from database...';
  loadModelRecommendations();

  aimsFetch('/ai/cores', {timeout: 15000}).then(function(cores) {
    renderAiModelCards(cores, true);
    var inDb = cores.filter(function(c){ return c.in_db; }).length;
    var llmActive = cores.find(function(c){ return c.kind === 'llm' && c.active; });
    var embActive = cores.find(function(c){ return c.kind === 'embedding' && c.active; });
    status.textContent = 'Loaded ' + cores.length + ' packs · ' + inDb + ' already downloaded. '
      + (llmActive ? ('Active chat LLM: ' + llmActive.name + (llmActive.in_db ? '' : ' (not downloaded yet)')) : '')
      + (embActive ? (' · Active embedding: ' + embActive.name + (embActive.in_db ? '' : ' (not downloaded yet)')) : '')
      + '. Real LLM/embedding downloads are large (100MB–5GB) and can take a while — keep this tab open.';
  }).catch(function() {
    // Backend unreachable — show the bundled manifest metadata (nothing marked as "in DB").
    var offline = AI_CORE_PACKS.map(function(p) {
      return { id: p.id, name: p.name, kind: p.kind, license: p.license, homepage: p.homepage, filename: p.filename, purpose: p.purpose, in_db: false, size_bytes: null, downloaded_at: null };
    });
    renderAiModelCards(offline, false);
    status.textContent = 'Backend unreachable — showing offline pack list. Downloads will save to your browser only, not the database.';
  });
}

// ===== Real-time hardware-based model recommendation (/ai/models/recommend) =====
var RECO_FIT_LABEL = {
  en: {comfortable: 'Fits comfortably', tight: 'Tight fit', insufficient: 'Not enough RAM', unknown: 'Unknown'},
  zh: {comfortable: '内存充足', tight: '内存紧张但可用', insufficient: '内存不足', unknown: '未知'}
};
var RECO_SPEED_LABEL = {
  en: {fast: 'Fast', medium: 'Medium speed', slow: 'Slow on this CPU'},
  zh: {fast: '速度快', medium: '速度中等', slow: '在此CPU上会较慢'}
};

// 补丁 1.0.14-p1：默认推荐最小模型（下载快、内存占用最低）；可切回“小模型优先（兼顾效果）”
function getRecoMode() {
  try { return localStorage.getItem('aims_reco_mode') === 'small' ? 'small' : 'minimal'; } catch (e) { return 'minimal'; }
}
function setRecoMode(mode) {
  try { localStorage.setItem('aims_reco_mode', mode === 'small' ? 'small' : 'minimal'); } catch (e) {}
  loadModelRecommendations();
}
function getRecoOverseas() {
  try { return localStorage.getItem('aims_reco_overseas') === '1'; } catch (e) { return false; }
}
function setRecoOverseas(on) {
  try { localStorage.setItem('aims_reco_overseas', on ? '1' : '0'); } catch (e) {}
  loadModelRecommendations();
}

function loadModelRecommendations() {
  var box = document.getElementById('aiModelRecoBox');
  if (!box) return;
  aimsFetch('/ai/models/recommend?prefer=' + getRecoMode() + '&overseas_first=' + (getRecoOverseas() ? 'true' : 'false') + '&lang=' + (currentLang === 'zh' ? 'zh' : 'en'), {timeout: 15000}).then(function(reco) {
    renderModelRecommendations(reco);
  }).catch(function() {
    box.style.display = 'none';
  });
}

function renderModelRecommendations(reco) {
  var box = document.getElementById('aiModelRecoBox');
  var sysLine = document.getElementById('aiRecoSysLine');
  var summary = document.getElementById('aiRecoSummary');
  var rows = document.getElementById('aiRecoRows');
  var title = document.getElementById('aiRecoTitle');
  if (!box) return;
  var zh = currentLang === 'zh';
  var sys = reco.system;

  var ovCb = document.getElementById('aiRecoOverseas');
  if (ovCb) ovCb.checked = getRecoOverseas();
  var ovLbl = document.getElementById('aiRecoOverseasLbl');
  if (ovLbl) ovLbl.textContent = zh ? '优先推荐海外模型（Qwen 作为备选）' : 'Prefer overseas models (Qwen as alternative)';
  title.textContent = zh ? '⚡ 实时动态模型推荐' : '⚡ Real-time model recommendation';
  var modeSel = document.getElementById('aiRecoMode');
  if (!modeSel && title.parentNode) {
    modeSel = document.createElement('select');
    modeSel.id = 'aiRecoMode';
    modeSel.style.cssText = 'margin-left:10px;font-size:12px;padding:2px 6px';
    modeSel.onchange = function() { setRecoMode(this.value); };
    title.parentNode.insertBefore(modeSel, title.nextSibling);
  }
  if (modeSel) {
    modeSel.options.length = 0;
    [['minimal', zh ? '推荐最小模型' : 'Smallest model'], ['small', zh ? '小模型优先（兼顾效果）' : 'Small, balanced']].forEach(function(o) {
      var op = document.createElement('option'); op.value = o[0]; op.textContent = o[1]; modeSel.appendChild(op);
    });
    modeSel.value = getRecoMode();
  }
  sysLine.textContent = (zh
    ? ('本机: ' + sys.platform + ' · 内存 ' + sys.total_ram_gb + 'GB (可用 ' + sys.available_ram_gb + 'GB) · CPU ' + sys.cpu_cores + ' 核 · ' + (sys.gpu_detected ? '检测到GPU' : '无独立显卡/CPU推理'))
    : (sys.platform + ' · RAM ' + sys.total_ram_gb + 'GB total (' + sys.available_ram_gb + 'GB free) · ' + sys.cpu_cores + ' CPU cores · ' + (sys.gpu_detected ? 'GPU detected' : 'CPU-only, no GPU detected')));

  var top = reco.llm_recommendations.find(function(m){ return m.recommended; });
  if (top) {
    summary.innerHTML = (zh
      ? ('根据当前硬件（' + (reco.prefer === 'minimal' ? '最小模型' : '小模型优先') + '），推荐下载/使用 <strong>' + escHtml(top.name) + '</strong>（' + escHtml(top.params) + '，约需 ' + escHtml(top.required_ram_gb) + 'GB 内存）。')
      : ('Based on this machine (' + (reco.prefer === 'minimal' ? 'smallest model' : 'small models first') + '), we recommend <strong>' + escHtml(top.name) + '</strong> (' + escHtml(top.params) + ', needs ~' + escHtml(top.required_ram_gb) + 'GB RAM).'))
      + (top.in_db ? '' : ('<button class="btn btn-primary" style="margin-left:8px;padding:3px 10px;font-size:12px" onclick="downloadAiCore(\'' + jsSq(top.id) + '\', true, true)">' + (zh ? '下载推荐模型' : 'Download recommended model') + '</button>'));
  } else {
    summary.textContent = zh ? '未检测到足够信息生成推荐。' : 'Not enough information to generate a recommendation.';
  }

  rows.innerHTML = '';
  reco.llm_recommendations.forEach(function(m) {
    var fitColor = m.ram_fit === 'comfortable' ? '#1a8a3d' : (m.ram_fit === 'tight' ? '#d4622a' : '#cf1322');
    var row = document.createElement('div');
    row.style.cssText = 'display:flex;justify-content:space-between;align-items:center;font-size:12px;padding:4px 8px;border-radius:4px;background:' + (m.recommended ? '#e6f7ff' : 'transparent');
    row.innerHTML =
      '<span>' + escHtml((m.recommended ? '★ ' : '')) + escHtml(m.params) + ' (' + escHtml(m.id.replace('llm-','')) + ')' + (m.active ? ' <span style="color:#1890ff">· active</span>' : '') +
        (!m.recommended && (reco.small_llm_ids || []).indexOf(m.id) > 0 ? ' <span style="color:#1a8a3d">· ' + (zh ? '备选 #' : 'alt #') + escHtml(reco.small_llm_ids.indexOf(m.id) + 1) + '</span>' : '') +
        (m.engine_ok === false ? ' <span style="color:#cf1322">· ' + (zh ? '需 llama-cpp-python ≥ ' : 'needs llama-cpp-python ≥ ') + escHtml(m.min_llama_cpp) + (reco.llama_cpp_version ? (zh ? '（当前 ' : ' (have ') + escHtml(reco.llama_cpp_version) + (zh ? '）' : ')') : '') + '</span>' : '') + '</span>' +
      '<span style="color:' + fitColor + '">' + escHtml((zh ? RECO_FIT_LABEL.zh[m.ram_fit] : RECO_FIT_LABEL.en[m.ram_fit])) + ' · ' + escHtml((zh ? RECO_SPEED_LABEL.zh[m.speed_label] : RECO_SPEED_LABEL.en[m.speed_label])) + ' · ~' + escHtml(m.required_ram_gb) + 'GB RAM</span>';
    rows.appendChild(row);
  });

  box.style.display = 'block';
}


