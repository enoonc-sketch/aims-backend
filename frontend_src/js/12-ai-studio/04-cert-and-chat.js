function studioRenderLab() {
  var st = STUDIO.lab, out = aiEl('corrResult'); if (!st || !out) return;
  var r = st.cmp, s = r.stats || {}, tk = function(id) { return escHtml(tt(id)); };
  var card = function(lbl, v, nd) { return '<div class="st-card"><div class="k">' + tk(lbl) + '</div><div class="v">' + escHtml(studioNum(v, nd == null ? 4 : nd)) + '</div></div>'; };
  var cards = s.pairs >= 2 ? card('stPairs', s.pairs, 0) + card('thR2', s.r_squared, 4) + card('stSlope', s.slope, 4) + card('stIntercept', s.intercept, 4) + card('stBias', s.bias, 4) + card('stBiasPct', s.bias_pct, 2)
    + card('stMape', s.mape_pct, 2) + card('stRmse', s.rmse, 4) + '<div class="st-card"><div class="k">' + tk('stLoa') + '</div><div class="v" style="font-size:14px">' + escHtml(studioNum(s.loa_low, 3) + ' … ' + studioNum(s.loa_high, 3)) + '</div></div>' : '';
  var rows = r.pairs.map(function(p) {
    return '<tr><td>' + escHtml(p.sample_no || p.sample_id) + '</td><td>' + escHtml(String(p.sampled_at || '').replace('T', ' ').slice(0, 16)) + '</td><td>' + studioNum(p.lab, 4) + '</td><td>' + studioNum(p.online, 4)
      + '</td><td>' + p.n_points + '</td><td>' + p.nearest_delta_min + '</td><td>' + studioNum(p.diff, 4) + '</td><td>' + (p.diff_pct == null ? '-' : studioNum(p.diff_pct, 2)) + '</td></tr>';
  }).join('');
  var un = r.unmatched.map(function(u) { return escHtml((u.sample_no || u.sample_id || '?') + ' — ' + tt(u.reason)); }).join('<br>');
  out.innerHTML = '<div class="ai-meta"><b>' + escHtml(r.device_code) + '</b> · ' + escHtml(r.component_name) + ' · ±' + escHtml(r.window_minutes) + ' min · ' + escHtml(r.aggregate)
    + ' · ' + tk('labPairs') + ' ' + escHtml(r.pairs.length) + '/' + escHtml(r.sample_count) + '</div>'
    + (st.cert ? studioCertHtml(st.cert) : '') + '<div class="st-cards">' + cards + '</div>'
    + '<div class="ai-row" style="align-items:flex-start">' + labScatter(r.pairs, s) + '</div>'
    + (rows ? '<div class="table-wrap"><table><thead><tr><th>' + tk('thSample') + '</th><th>' + tk('thWhen') + '</th><th>' + tk('thLab') + '</th><th>' + tk('thOnline') + '</th><th>' + tk('thPts') + '</th><th>' + tk('thDelta')
      + '</th><th>' + tk('thDiff') + '</th><th>' + tk('thDiffPct') + '</th></tr></thead><tbody>' + rows + '</tbody></table></div>' : '')
    + (un ? '<div class="ai-muted" style="margin-top:8px"><b>' + tk('labUnmatched') + ' (' + r.unmatched.length + ')</b><br>' + un + '</div>' : '');
  if (st.cert && st.cert.certification_id) loadCertOverview();
}
function loadCertOverview() {
  var body = aiEl('certBody'); if (!body) return;
  aimsFetch('/lab/certifications?latest=true&limit=200').then(function(rows) {
    STUDIO.certs = {}; rows.forEach(function(r) { STUDIO.certs[r.id] = r; });
    body.innerHTML = rows.map(function(r) {
      return '<tr><td>' + escHtml(r.device_code || r.device_id) + '</td><td>' + escHtml(r.component_name) + '</td><td><span class="st-status st-' + escHtml(r.status) + '">' + escHtml(tt(r.status)) + '</span></td><td>' + escHtml(r.pair_count) + '/' + escHtml(r.sample_count)
        + '</td><td>' + escHtml((r.r_squared != null ? Number(r.r_squared).toFixed(4) : '-')) + '</td><td>' + escHtml((r.bias_pct != null ? Number(r.bias_pct).toFixed(2) : '-')) + '</td><td>' + escHtml((r.mape_pct != null ? Number(r.mape_pct).toFixed(2) : '-'))
        + '</td><td>' + (r.valid_until ? escHtml(String(r.valid_until).slice(0, 10)) + (r.expired ? ' <span class="ai-muted">(' + escHtml(tt('expired')) + ')</span>' : '') : '-')
        + '</td><td><button class="ai-chip" onclick="labCertDetail(' + Number(r.id) + ')">' + escHtml(tt('detail')) + '</button> <button class="ai-chip" onclick="labRecert(' + Number(r.id) + ')">' + escHtml(tt('recert')) + '</button></td></tr>';
    }).join('') || '<tr><td colspan="9" style="text-align:center;color:#999">' + escHtml(tt('noCert')) + '</td></tr>';
  }).catch(function(e) { body.innerHTML = '<tr><td colspan="9">' + studioBad(e) + '</td></tr>'; });
}
function labCertDetail(id) {
  var r = STUDIO.certs[id], el = aiEl('certDetail'); if (!r || !el) return;
  el.innerHTML = '<div class="ai-card"><div class="ai-meta"><b>' + escHtml(r.device_code) + '</b> · ' + escHtml(r.component_name) + ' · ' + escHtml(String(r.certified_at || '').slice(0, 16).replace('T', ' ')) + '</div>' + studioCertHtml(r) + '</div>';
}
function labRecert(id) {
  var r = STUDIO.certs[id]; if (!r) return;
  var btn = null; document.querySelectorAll('#page-lab .tab-btn').forEach(function(b) { if ((b.getAttribute('onclick') || '').indexOf("switchLabTab('corr'") === 0) btn = b; });
  if (btn) switchLabTab('corr', btn);
  var dsel = aiEl('corrDev'); dsel.value = r.device_code; labDevChanged(); aiEl('corrComp').value = r.component_name; runCertify();
}
function studioApplyLang() {
  studioRenderSop(); studioRenderRoi(); studioRenderRead(); studioRenderLab();
  studioFillComps('sopDev', 'sopComp', true); labDevChanged();
  if (aiEl('certBody') && Object.keys(STUDIO.certs).length) loadCertOverview();
}
// Hook into existing functions without editing their bodies (guarded so this module also loads on its own).
(function() {
  if (typeof aiBindDeviceSelects === 'function') { var _bind = aiBindDeviceSelects; aiBindDeviceSelects = function() { _bind(); studioAfterSync(); }; }
  if (typeof aiApplyLang === 'function') { var _lang = aiApplyLang; aiApplyLang = function() { _lang(); studioApplyLang(); }; }
  if (typeof switchLabTab === 'function') { var _tab = switchLabTab; switchLabTab = function(t, b) { _tab(t, b); if (t === 'compare') loadCertOverview(); }; }
})();
// (AI-STUDIO END)

var chatSessionId = null;

function sendChat() {
  var input = document.getElementById('chatInput');
  var msg = input.value.trim();
  if (!msg) return;
  var box = document.getElementById('chatBox');
  box.innerHTML += '<div class="chat-msg user">'+escHtml(msg)+'</div>';
  input.value = '';
  box.innerHTML += '<div class="chat-msg bot" id="chatPending">...</div>';
  box.scrollTop = box.scrollHeight;

  aimsFetch('/ai/chat', {
    method: 'POST',
    body: JSON.stringify({message: msg, session_id: chatSessionId, device_id: aiChatDeviceId()}),
    timeout: 180000
  }).then(function(res) {
    chatSessionId = res.session_id;
    var pending = document.getElementById('chatPending');
    if (pending) { pending.removeAttribute('id'); pending.textContent = res.answer || res.reply || '(no answer)'; }
    box.scrollTop = box.scrollHeight;
  }).catch(function(err) {
    var pending = document.getElementById('chatPending');
    var status = err && err.httpStatus;
    var msg = err && err.message ? err.message : String(err);
    var reply;
    if (status) {
      // The backend answered, but with an error — show the real reason instead of
      // pretending the server is down (which made a 401 / 5xx look like "model unavailable").
      if (status === 401) {
        reply = L('Not signed in, or your session has expired. Please sign in under System → Login before using AI chat. (HTTP 401)', '未登录或登录已过期，请先到 系统设置 → 登录 后再使用 AI 对话。(HTTP 401)');
      } else if (status === 429) {
        reply = L('Too many requests. Please try again later. (HTTP 429)', '请求过于频繁，请稍后再试。(HTTP 429)');
      } else {
        reply = L('AI chat request failed (HTTP ', 'AI 对话请求失败（HTTP ') + status + L('): ', '）：') + msg;
      }
    } else if (err && err.name === 'AbortError') {
      reply = L('The local model timed out (>180 s). The first load is slow on small models / CPU-only machines; retry shortly, or pick a smaller model on the Model Download tab.', '本地模型响应超时（>180 秒）。小模型/CPU 环境下首次加载较慢，请稍后重试，或在“模型下载”页换更小的模型。');
    } else {
      reply = L('Cannot reach the backend: ', '无法连接后端：') + msg;
    }
    if (pending) { pending.removeAttribute('id'); pending.textContent = reply; }
    box.scrollTop = box.scrollHeight;
  });
}

// Populates the "Model" dropdown on the LLM Chat tab from the same /ai/cores
// list the Models tab uses, filtered to downloaded chat LLMs, and preselects
// whichever one is currently active.
function loadChatModelOptions() {
  var sel = document.getElementById('chatModelSelect');
  var hint = document.getElementById('chatModelHint');
  if (!sel) return;
  sel.innerHTML = '<option value="">Loading models...</option>';
  aiLoadModelStatus();
  aimsFetch('/ai/cores', {timeout: 15000}).then(function(cores) {
    var llms = cores.filter(function(c){ return c.kind === 'llm'; });
    var downloaded = llms.filter(function(c){ return c.in_db; });
    if (downloaded.length === 0) {
      sel.innerHTML = '<option value="">No local model downloaded yet</option>';
      sel.disabled = true;
      hint.textContent = L('No local LLM has been downloaded yet — go to the Model Download tab to download one, or without one this chat falls back to rule-based/offline replies.', '尚未下载本地大模型——请到“模型下载”页下载一个；没有模型时，对话会回退为规则/离线回复。');
      return;
    }
    sel.disabled = false;
    var active = downloaded.find(function(c){ return c.active; });
    sel.innerHTML = downloaded.map(function(c) {
      return '<option value="'+escHtml(c.id)+'"'+escHtml((c.active?' selected':''))+'>'+escHtml(c.name)+escHtml((c.active?' (active)':''))+'</option>';
    }).join('');
    hint.textContent = active
      ? ('Currently using: ' + active.name)
      : 'Pick a model to activate it for this chat.';
  }).catch(function() {
    sel.innerHTML = '<option value="">Backend unreachable</option>';
    sel.disabled = true;
    hint.textContent = 'Backend unreachable — chat will use canned offline demo replies.';
  });
}

// 「模型状态」面板：推理引擎装没装、当前用的对话/向量模型、已下载几个。数据全部来自后端（/ai/cores、/ai/packages），取不到就如实写“不可用”。
function aiLoadModelStatus() {
  var box = document.getElementById('aiModelStatusRows');
  if (!box) return;
  box.textContent = L('Loading…', '加载中…');
  Promise.all([
    aimsFetch('/ai/cores', {timeout: 15000}).catch(function() { return null; }),
    aimsFetch('/ai/packages', {timeout: 15000}).catch(function() { return null; }),
    aimsFetch('/ai/engines', {timeout: 15000}).catch(function() { return null; })
  ]).then(function(r) { aiRenderModelStatus(r[0], r[1], r[2]); });
}
function aiRenderModelStatus(cores, pkgs, nativeEngines) {
  var box = document.getElementById('aiModelStatusRows');
  if (!box) return;
  if (!cores && !pkgs && !nativeEngines) { box.textContent = L('Status unavailable: backend unreachable or not signed in.', '状态不可用：后端连不上，或尚未登录。'); return; }
  var rows = [];
  if (pkgs || nativeEngines) {
    var eng = pkgs ? pkgs.filter(function(p) { return aiIsEnginePkg(p) && p.installed; })[0] : null;
    var nat = nativeEngines ? nativeEngines.filter(function(e) { return e.installed; })[0] : null;
    rows.push('<div>' + L('Inference engine: ', '推理引擎：') + (eng
      ? '<span class="tag tg">✔ ' + L('Installed', '已安装') + ' (llama.cpp' + (eng.version ? ' v' + escHtml(eng.version) : '') + ')</span>'
      : nat
      ? '<span class="tag tg">✔ ' + L('Installed', '已安装') + ' (llama.cpp' + (nat.tag ? ' ' + escHtml(nat.tag) : '') + ' · ' + L('standalone', '独立安装') + (nat.verify_ok === false ? ' · ' + L('not verified to run', '未验证运行') : '') + ')</span>'
      : '<span class="tag to">✘ ' + L('Not installed', '未安装') + '</span> <a href="#" class="ai-link" onclick="aiGoModelsTab();return false">'
        + L('Download engine ↗', '去下载推理引擎 ↗') + '</a>') + '</div>');
  }
  if (cores) {
    var act = function(kind) { return cores.filter(function(c) { return c.kind === kind && c.active; })[0]; };
    var llm = act('llm'), emb = act('embedding');
    var name = function(c) { return c ? escHtml(c.name) + (c.in_db ? '' : ' (' + L('not downloaded', '未下载') + ')') : L('none', '未设置'); };
    var got = cores.filter(function(c) { return c.in_db; }).length;
    rows.push('<div>' + L('Chat model: ', '对话模型：') + name(llm) + '</div>');
    rows.push('<div>' + L('Embedding model: ', '向量模型：') + name(emb) + '</div>');
    rows.push('<div>' + L('Downloaded: ', '已下载：') + got + ' / ' + cores.length + '</div>');
  }
  box.innerHTML = rows.join('');
}

function setChatModel(coreId) {
  var hint = document.getElementById('chatModelHint');
  if (!coreId) return;
  if (hint) hint.textContent = 'Switching model...';
  aimsFetch('/ai/models/active', {method: 'POST', body: JSON.stringify({kind: 'llm', core_id: coreId}), timeout: 15000})
    .then(function() { loadChatModelOptions(); })
    .catch(function(err) { if (hint) hint.textContent = 'Switch failed: ' + (err && err.message ? err.message : err); });
}

