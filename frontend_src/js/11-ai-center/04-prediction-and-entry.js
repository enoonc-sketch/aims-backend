// ---------- Prediction ----------
function aiSparkline(pts) {
  var W = 560, H = 150, P = 30, n = pts.length;
  if (!n) return '';
  var lo = [], hi = [];
  pts.forEach(function(p) { lo.push(p.lower != null ? p.lower : p.value); hi.push(p.upper != null ? p.upper : p.value); });
  var min = Math.min.apply(null, lo), max = Math.max.apply(null, hi);
  if (max === min) { max += 1; min -= 1; }
  function x(i) { return P + (n > 1 ? i * (W - 2 * P) / (n - 1) : 0); }
  function y(v) { return H - P - (v - min) / (max - min) * (H - 2 * P); }
  var up = [], dn = [], ln = [];
  pts.forEach(function(p, i) {
    up.push(x(i).toFixed(1) + ',' + y(p.upper != null ? p.upper : p.value).toFixed(1));
    dn.unshift(x(i).toFixed(1) + ',' + y(p.lower != null ? p.lower : p.value).toFixed(1));
    ln.push(x(i).toFixed(1) + ',' + y(p.value).toFixed(1));
  });
  return '<svg class="ai-svg" viewBox="0 0 ' + W + ' ' + H + '" role="img">'
    + '<polygon points="' + up.concat(dn).join(' ') + '" fill="#1890ff" fill-opacity="0.12"/>'
    + '<polyline points="' + ln.join(' ') + '" fill="none" stroke="#1890ff" stroke-width="2"/>'
    + '<text x="4" y="' + (P + 4) + '" font-size="10" fill="#999">' + max.toFixed(2) + '</text>'
    + '<text x="4" y="' + (H - P + 4) + '" font-size="10" fill="#999">' + min.toFixed(2) + '</text></svg>';
}
function runPrediction() {
  var out = aiEl('predResult');
  if (!aiNeedDevice(out)) return;
  var d = AI_SEL, comp = aiEl('predComp').value;
  var hours = Math.max(1, Math.min(168, parseInt(aiEl('predHours').value, 10) || 24));
  if (!comp) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('noTag')) + '</div>'; return; }
  if (d.id == null) {
    out.innerHTML = '<div class="alert-item alert-warning"><strong>' + escHtml(d.device_code) + '</strong> - ' + escHtml(comp)
      + L(': Backend not connected (no device ID); cannot calculate remaining life.', '：未连接后端（无设备ID），无法计算剩余寿命。') + aiDemoNote() + '</div>';
    return;
  }
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/predict', {method: 'POST', body: JSON.stringify({device_id: d.id, component_name: comp, horizon_hours: hours}), timeout: 30000}).then(function(r) {
    if (AI_SEL !== d) return;
    var pts = r.predicted_values || [], first = pts[0], last = pts[pts.length - 1];
    var trend = r.trend ? '<span class="ai-pill q">' + escHtml(tt('trend')) + ': ' + escHtml(tt(r.trend)) + '</span>' : '';
    var f3 = function(v) { return Number(v).toFixed(3); };
    var rng = function(p) { return p ? f3(p.value) + (p.lower != null && p.upper != null ? ' (' + f3(p.lower) + ' – ' + f3(p.upper) + ')' : '') : '-'; };
    out.innerHTML = '<div class="alert-item alert-normal"><strong>' + escHtml(d.device_code) + '</strong> · ' + escHtml(comp) + ' · ' + hours + 'h<br>'
      + escHtml(tt('model')) + ': <b>' + escHtml(r.model_name) + '</b> ' + trend + '<br>'
      + escHtml(tt('forecast')) + ': ' + escHtml(rng(first)) + ' → ' + escHtml(rng(last)) + ' <span class="ai-muted">(' + escHtml(tt('ci')) + ')</span></div>'
      + aiSparkline(pts);
  }).catch(function(e) { if (AI_SEL === d) out.innerHTML = aiErr(e); });
}

// ---------- Health ----------
function runHealth() {
  var out = aiEl('healthResult');
  if (!aiNeedDevice(out)) return;
  var d = AI_SEL;
  function show(score, factors, demo) {
    var sc = score >= 80 ? 'tg' : score >= 50 ? 'tw' : 'tr';
    var sn = score >= 80 ? tt('healthy') : score >= 50 ? tt('attention') : tt('critical');
    var col = score >= 80 ? '#52c41a' : score >= 50 ? '#faad14' : '#f5222d';
    var rows = '';
    if (factors) {
      Object.keys(factors).forEach(function(k) {
        var v = factors[k]; if (v && typeof v === 'object') v = JSON.stringify(v);
        rows += '<div class="ai-factor"><span>' + escHtml(k.replace(/_/g, ' ')) + '</span><b>' + escHtml(v) + '</b></div>';
      });
    }
    out.innerHTML = '<div style="text-align:center;padding:20px"><div style="font-size:48px;font-weight:bold;color:' + col + '">' + Math.round(score) + '</div>'
      + '<div class="tag ' + sc + '" style="font-size:16px;padding:4px 16px">' + escHtml(sn) + '</div>'
      + '<div style="margin-top:12px;font-size:12px;color:#999">' + escHtml(d.device_code) + '</div></div>'
      + (rows ? '<div style="max-width:420px;margin:0 auto">' + rows + '</div>' : '') + (demo ? aiDemoNote() : '');
  }
  if (d.id == null) {
    out.innerHTML = '<div class="alert-item alert-warning">' + L('Backend not connected (no device ID); cannot calculate the health score.', '未连接后端（无设备ID），无法计算健康度。') + aiDemoNote() + '</div>';
    return;
  }
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/health/' + d.id).then(function(r) { if (AI_SEL === d) show(r.score, r.factors, false); })
    .catch(function(e) { if (AI_SEL === d) out.innerHTML = aiErr(e); });
}

// ---------- Selection (选型) ----------
function aiLoadFacets() {
  aimsFetch('/ai/devices/facets').then(function(f) {
    function fill(id, first, vals) {
      var sel = aiEl(id); if (!sel) return; var cur = sel.value;
      sel.innerHTML = '<option value="">' + escHtml(first) + '</option>' + vals.map(function(v) { return '<option>' + escHtml(v) + '</option>'; }).join('');
      sel.value = cur;
    }
    fill('selType', tt('anyType'), f.analyzer_types || []);
    fill('selProto', tt('anyProto'), f.protocols || []);
    var dl = aiEl('selCompList');
    if (dl) dl.innerHTML = (f.components || []).map(function(c) { return '<option value="' + escHtml(c) + '">'; }).join('');
  }).catch(function() {});
}
function aiFitBadge(fit) {
  if (fit === 'full') return '<span class="ai-fit ai-fit-full">' + escHtml(tt('fitFull')) + '</span>';
  if (fit === 'partial') return '<span class="ai-fit ai-fit-partial">' + escHtml(tt('fitPartial')) + '</span>';
  if (fit === 'none') return '<span class="ai-fit ai-fit-none">' + escHtml(tt('fitNone')) + '</span>';
  return '';
}
function aiReasons(list) {
  var k = currentLang === 'zh' ? 'zh' : 'en';
  return (list || []).map(function(r) { return '<span class="ai-r ' + (r.ok ? 'ok' : 'no') + '">' + (r.ok ? '✓ ' : '✗ ') + escHtml(r[k]) + '</span>'; }).join('');
}
function aiScoreBar(s) {
  var c = s >= 75 ? 'pfg' : s >= 50 ? 'pfy' : 'pfr';
  return '<div class="pb"><div class="' + c + '" style="width:' + Math.max(0, Math.min(100, s)) + '%"></div></div>';
}
function runSelection() {
  var out = aiEl('selResult');
  var comps = (aiEl('selComps').value || '').split(/[,，;；、]+/).map(function(x) { return x.trim(); }).filter(Boolean);
  var body = {
    query: aiEl('selQuery').value.trim() || null, components: comps,
    analyzer_type: aiEl('selType').value || null, protocol: aiEl('selProto').value || null,
    online_only: aiEl('selOnline').checked, min_health: Math.max(0, Math.min(100, parseFloat(aiEl('selMin').value) || 0)),
    location: aiEl('selLoc').value.trim() || null, limit: 5
  };
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/devices/select', {method: 'POST', body: JSON.stringify(body), timeout: 20000}).then(function(r) {
    AI_LAST_SELECT = r; aiRenderSelection();
  }).catch(function(e) {
    out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(e && e.message && e.message !== 'Failed to fetch' ? tt('failed') + ': ' + e.message : tt('selNeedsBackend')) + '</div>';
  });
}
function aiRenderSelection() {
  var r = AI_LAST_SELECT, out = aiEl('selResult'); if (!r || !out) return;
  var q = r.requirement, pills = [];
  (q.components || []).forEach(function(x) { pills.push('TAG=' + x); });
  (q.analyzer_types || []).forEach(function(x) { pills.push('type=' + x); });
  (q.protocols || []).forEach(function(x) { pills.push('protocol=' + x); });
  if (q.online_only) pills.push(tt('onlineOnly'));
  if (q.min_health) pills.push(tt('minHealth') + '≥' + q.min_health);
  if (q.location) pills.push(q.location);
  (q.keywords || []).forEach(function(x) { pills.push('"' + x + '"'); });
  var html = '<div class="ai-parsed">' + escHtml(tt('reqLbl')) + ': ' + (pills.map(function(p) { return '<span class="ai-pill q">' + escHtml(p) + '</span>'; }).join('') || '—')
    + ' · ' + escHtml(tt('considered', {n: r.considered, m: r.total_devices})) + '</div>';
  html += '<h4 style="margin:12px 0 8px">' + escHtml(tt('devSec')) + '</h4>';
  if (!r.devices.length) html += '<div class="alert-item alert-warning">' + escHtml(tt('noCand')) + '</div>';
  r.devices.forEach(function(d, i) {
    var k = aiReg(d);
    html += '<div class="ai-card"><div class="ai-card-h"><span class="ai-rank">#' + (i + 1) + '</span><b>' + escHtml(d.device_code) + '</b><span>' + escHtml(d.name) + '</span>'
      + aiStatusTag(d.status) + aiFitBadge(d.fit) + '<span class="ai-score">' + d.score + '</span></div>' + aiScoreBar(d.score)
      + '<div class="ai-meta">' + [d.model_name, d.analyzer_type, d.protocol, d.location].filter(Boolean).map(escHtml).join(' · ')
      + ' · ' + escHtml(tt('health')) + ' ' + Math.round(d.health_score) + '</div><div>' + aiReasons(d.reasons) + '</div>'
      + '<div class="ai-actions"><button class="btn btn-primary" onclick="aiUse(\'' + k + '\',\'diag\')">' + escHtml(tt('analyze')) + '</button>'
      + '<button class="btn btn-gray" onclick="aiUse(\'' + k + '\',\'health\')">' + escHtml(tt('health')) + '</button>'
      + '<button class="btn btn-gray" onclick="aiUseJump(\'' + k + '\',\'dev\')">' + escHtml(tt('openDev')) + '</button></div></div>';
  });
  if (r.models && r.models.length) {
    html += '<h4 style="margin:16px 0 8px">' + escHtml(tt('modSec')) + '</h4>';
    r.models.forEach(function(m, i) {
      var codes = (m.device_codes || []).map(function(c) {
        return '<button class="ai-chip" onclick="aiPickCode(this.getAttribute(\'data-c\'))" data-c="' + escHtml(c) + '">' + escHtml(c) + '</button>';
      }).join(' ');
      html += '<div class="ai-card"><div class="ai-card-h"><span class="ai-rank">#' + (i + 1) + '</span><b>' + escHtml(m.model_name) + '</b>'
        + '<span class="ai-muted">' + [m.manufacturer, m.analyzer_type].filter(Boolean).map(escHtml).join(' · ') + '</span>' + aiFitBadge(m.fit)
        + '<span class="ai-score">' + m.score + '</span></div>' + aiScoreBar(m.score)
        + '<div class="ai-meta">' + m.units + ' ' + escHtml(tt('units')) + ' · ' + escHtml(tt('avgHealth')) + ' ' + Math.round(m.avg_health)
        + ' · ' + escHtml(tt('onlineRate')) + ' ' + Math.round(m.online_rate * 100) + '%</div><div>' + aiReasons(m.reasons) + '</div>'
        + '<div class="ai-meta">' + escHtml(tt('unitsOf')) + ': ' + codes + '</div></div>';
    });
    html += '<div class="ai-muted">' + escHtml(currentLang === 'zh' ? r.basis_zh : r.basis_en) + '</div>';
  }
  out.innerHTML = html;
}

// ---------- Chat binding ----------
function aiChatDeviceId() {
  var cb = aiEl('chatScope');
  return (AI_SEL && AI_SEL.id != null && cb && cb.checked) ? AI_SEL.id : null;
}
function aiRenderQuick() {
  var box = aiEl('chatQuick'); if (!box) return;
  box.innerHTML = ['q1', 'q2', 'q3'].map(function(k) {
    return '<button class="ai-chip" onclick="aiQuickPrompt(\'' + k + '\')">' + escHtml(tt(k)) + '</button>';
  }).join('');
}
function aiQuickPrompt(k) { aiEl('chatInput').value = tt(k); sendChat(); }

// ---------- i18n + page hooks ----------
function aiApplyLang() {
  document.querySelectorAll('[data-ai-i18n]').forEach(function(e) { e.textContent = tt(e.getAttribute('data-ai-i18n')); });
  document.querySelectorAll('[data-ai-ph]').forEach(function(e) { e.setAttribute('placeholder', tt(e.getAttribute('data-ai-ph'))); });
  aiRenderBar(); aiRenderLinks(); aiRenderQuick(); aiFillComps(AI_SEL);
  if (AI_LAST_SELECT) aiRenderSelection();
  if (AI_LAST_PICK && aiEl('aiPickList') && aiEl('aiPickList').style.display === 'block') aiRenderPickList();
}
function aiOnEnter() { aiApplyLang(); aiLoadFacets(); }
// (AI-DEVICE-BINDING END)

