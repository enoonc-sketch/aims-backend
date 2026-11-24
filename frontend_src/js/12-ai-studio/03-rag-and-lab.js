// ---------- 4. Knowledge base <-> AI ----------
function askRAG() {
  var q = aiEl('ragQuestion').value.trim(), out = aiEl('ragAnswer'); if (!q) return;
  var scope = aiEl('ragScope'), body = {question: q, lang: studioLang(), device_id: (scope && scope.checked && AI_SEL && AI_SEL.id != null) ? AI_SEL.id : null};
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/knowledge/ask', {method: 'POST', body: JSON.stringify(body), timeout: 180000}).then(function(r) {
    var src = (r.sources || []).map(function(s, i) {
      return '<div>[' + (i + 1) + '] <a href="#" class="ai-link" data-t="' + escHtml(s.title) + '" onclick="kbOpenSource(this.getAttribute(\'data-t\'));return false">' + escHtml(s.title) + '</a>'
        + ' <span class="ai-muted">(' + escHtml(tt('kbOpen')) + ' · ' + (s.score != null ? s.score : '') + ')</span></div>';
    }).join('');
    out.innerHTML = (r.grounded ? '' : '<div class="alert-item alert-warning">' + escHtml(tt('kbNotGrounded')) + '</div>')
      + '<div style="white-space:pre-wrap">' + escHtml(r.answer) + '</div>' + (r.generated_by !== 'none' ? '<div style="margin-top:8px">' + studioBy(r.generated_by) + '</div>' : '')
      + (src ? '<div class="ai-meta" style="margin-top:8px"><b>' + escHtml(tt('kbCitations')) + '</b>' + src + '</div>' : '') + studioNotes(r.notes);
  }).catch(function(e) { out.innerHTML = studioBad(e); });
}
function kbOpenSource(title) {
  var btn = null;
  document.querySelectorAll('#page-know .tab-btn').forEach(function(b) { if ((b.getAttribute('onclick') || '').indexOf("switchKbTab('search'") === 0) btn = b; });
  if (btn) switchKbTab('search', btn);
  aiEl('kbSearch').value = title; searchKB();
}
function searchKB() {
  var query = aiEl('kbSearch').value.trim(), results = aiEl('kbResults');
  if (!query) { results.innerHTML = ''; return; }
  aimsFetch('/knowledge/search?q=' + encodeURIComponent(query)).then(function(rows) {
    if (!Array.isArray(rows)) throw new Error('unexpected response');
    results.innerHTML = rows.map(function(r) {
      return '<div class="knowledge-item"><h4>' + escHtml(r.title || r.document_title || '(untitled)') + '</h4><p>' + escHtml(r.content || r.snippet || '') + '</p></div>';
    }).join('') || '<div style="text-align:center;padding:40px;color:#999">No results found</div>';
  }).catch(function() { results.innerHTML = '<div style="text-align:center;padding:40px;color:#999">' + escHtml(tt('failed')) + '</div>'; });
}

// ---------- 5. Lab comparison + AI certification ----------
function labRequest(withCriteria) {
  var d = studioDev(aiEl('corrDev').value), comp = aiEl('corrComp').value, out = aiEl('corrResult');
  if (!d || d.dbId == null) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('studioNeedReal')) + '</div>'; return null; }
  if (!comp) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('noTag')) + '</div>'; return null; }
  var body = {device_id: d.dbId, component_name: comp, window_minutes: Math.max(1, Math.min(1440, parseFloat(aiEl('corrWin').value) || 30)), aggregate: aiEl('corrAgg').value, lang: studioLang()};
  if (withCriteria) {
    var crit = {}, num = function(id) { var v = parseFloat(aiEl(id).value); return isNaN(v) ? null : v; };
    var mp = num('crMinPairs'), r2 = num('crMinR2'), mape = num('crMaxMape'), bias = num('crMaxBias'), vd = num('crValid');
    if (mp != null) crit.min_pairs = Math.round(mp);
    if (r2 != null) crit.min_r2 = r2;
    if (mape != null) crit.max_mape_pct = mape;
    if (bias != null) crit.max_abs_bias_pct = bias;
    if (Object.keys(crit).length) body.criteria = crit;
    if (vd != null) body.valid_days = Math.max(1, Math.min(365, Math.round(vd)));
  }
  return body;
}
function runCorrelation() {
  var body = labRequest(false); if (!body) return;
  var out = aiEl('corrResult'); STUDIO.lab = null;
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/lab/analysis-compare', {method: 'POST', body: JSON.stringify(body), timeout: 60000}).then(function(r) { STUDIO.lab = {cmp: r, cert: null}; studioRenderLab(); })
    .catch(function(e) { out.innerHTML = studioBad(e); });
}
function runCertify() {
  var body = labRequest(true); if (!body) return;
  var out = aiEl('corrResult'); STUDIO.lab = null;
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/lab/certify', {method: 'POST', body: JSON.stringify(body), timeout: 180000}).then(function(r) { STUDIO.lab = {cmp: r, cert: r}; studioRenderLab(); })
    .catch(function(e) { out.innerHTML = studioBad(e); });
}
function labScatter(pairs, s) {
  var W = 380, H = 300, P = 44;
  if (!pairs.length) return '';
  var all = []; pairs.forEach(function(p) { all.push(p.lab, p.online); });
  var lo = Math.min.apply(null, all), hi = Math.max.apply(null, all); if (hi === lo) { hi += 1; lo -= 1; }
  var pad = (hi - lo) * 0.05; lo -= pad; hi += pad;
  function x(v) { return P + (v - lo) / (hi - lo) * (W - 2 * P); }
  function y(v) { return H - P - (v - lo) / (hi - lo) * (H - 2 * P); }
  var dots = pairs.map(function(p) {
    return '<circle cx="' + x(p.lab).toFixed(1) + '" cy="' + y(p.online).toFixed(1) + '" r="4" fill="#1890ff" fill-opacity="0.75"><title>' + escHtml((p.sample_no || '') + ': ' + p.lab + ' → ' + p.online) + '</title></circle>';
  }).join('');
  var reg = (s && s.slope != null) ? '<line x1="' + x(lo).toFixed(1) + '" y1="' + y(s.slope * lo + s.intercept).toFixed(1) + '" x2="' + x(hi).toFixed(1) + '" y2="' + y(s.slope * hi + s.intercept).toFixed(1) + '" stroke="#52c41a" stroke-width="1.5"/>' : '';
  return '<svg class="ai-svg" viewBox="0 0 ' + W + ' ' + H + '" style="max-width:380px" role="img">'
    + '<rect x="' + P + '" y="' + P + '" width="' + (W - 2 * P) + '" height="' + (H - 2 * P) + '" fill="none" stroke="#e8e8e8"/>'
    + '<line x1="' + x(lo).toFixed(1) + '" y1="' + y(lo).toFixed(1) + '" x2="' + x(hi).toFixed(1) + '" y2="' + y(hi).toFixed(1) + '" stroke="#bfbfbf" stroke-dasharray="4 3"/>' + reg + dots
    + '<text x="' + P + '" y="' + (H - 12) + '" font-size="10" fill="#999">' + lo.toFixed(2) + '</text><text x="' + (W - P) + '" y="' + (H - 12) + '" font-size="10" fill="#999" text-anchor="end">' + hi.toFixed(2) + '</text>'
    + '<text x="' + (W / 2) + '" y="' + (H - 2) + '" font-size="10" fill="#666" text-anchor="middle">' + escHtml(tt('thLab')) + '</text>'
    + '<text x="12" y="' + (H / 2) + '" font-size="10" fill="#666" text-anchor="middle" transform="rotate(-90 12 ' + (H / 2) + ')">' + escHtml(tt('thOnline')) + '</text></svg>';
}
function studioCertHtml(c) {
  var k = studioLang();
  STUDIO.certForWO = c;   // whichever certificate is on screen is what "create work order" acts on
  var checks = (c.checks || []).map(function(x) {
    return '<div class="ai-r ' + (x.ok ? 'ok' : 'no') + '" style="display:block">' + (x.ok ? '✓ ' : '✗ ') + escHtml(x[k]) + (x.hard ? ' <span class="ai-muted">[' + escHtml(tt('required')) + ']</span>' : '') + '</div>';
  }).join('');
  var vu = c.valid_until ? '<span class="ai-muted"> · ' + escHtml(tt('validUntil')) + ' ' + escHtml(String(c.valid_until).slice(0, 10)) + (c.expired ? ' (' + escHtml(tt('expired')) + ')' : '') + '</span>' : '';
  // P0（1.0.13）：创建标定工单是标定参数的写入口，须 calibration.write
  // （维护员/管理员/超管）；无权限时不显示按钮，服务端仍会再拦一次。
  var wo = (c.status === 'failed' || c.status === 'conditional') && aimsCanCalibrate()
    ? '<div class="ai-actions"><button class="btn btn-primary" id="labWoBtn" onclick="labCreateWorkOrder()">' + escHtml(tt('certWo')) + '</button></div><div id="labWoMsg"></div>'
    : '';
  return '<div class="st-cert st-' + escHtml(c.status) + '"><span class="st-status">' + escHtml(tt(c.status)) + '</span> <span>' + Math.round(c.score || 0) + '% ' + escHtml(tt('criteriaPassed')) + '</span>' + vu + '</div>'
    + '<div style="margin:8px 0">' + checks + '</div>'
    + (c.narrative ? '<div style="white-space:pre-wrap;font-size:13px;margin:8px 0">' + escHtml(c.narrative) + '</div>' : '')
    + (c.generated_by ? '<div>' + studioBy(c.generated_by) + '</div>' : '') + studioNotes(c.notes)
    + (c.disclaimer ? '<div class="ai-muted" style="margin-top:8px">' + escHtml(c.disclaimer[k]) + '</div>' : '') + wo;
}
function labShowTab(tab) {
  var btn = null;
  document.querySelectorAll('#page-lab .tab-btn').forEach(function(b) { if ((b.getAttribute('onclick') || '').indexOf("switchLabTab('" + tab + "'") === 0) btn = b; });
  if (btn) switchLabTab(tab, btn);
}
function maintShowTab(tab) {
  var btn = null;
  document.querySelectorAll('#page-maint .tab-btn').forEach(function(b) { if ((b.getAttribute('onclick') || '').indexOf("switchMaintTab('" + tab + "'") === 0) btn = b; });
  if (btn) switchMaintTab(tab, btn);
}
function labCreateWorkOrder() {
  var c = STUDIO.certForWO; if (!c) return;
  var btn = aiEl('labWoBtn'), msg = aiEl('labWoMsg');
  if (btn) btn.disabled = true;   // one click = one work order
  var title = ('[AI Cert] ' + c.device_code + ' ' + c.component_name + ': ' + c.status).slice(0, 190);
  aimsFetch('/maintenance/work-orders', {method: 'POST', body: JSON.stringify({
    device_id: c.device_id, title: title, order_type: 'calibration', priority: c.status === 'failed' ? 'high' : 'medium'})
  }).then(function(row) {
    if (msg) msg.innerHTML = '<div class="alert-item alert-normal">' + escHtml(tt('woDone')) + ' #' + escHtml(row.id)
      + ' · <a href="#" class="ai-link" onclick="gotoPage(\'maint\');if(typeof maintShowTab===\'function\')maintShowTab(\'import\');return false">' + escHtml(tt('woOpen')) + ' ↗</a></div>';
  }).catch(function(e) { if (btn) btn.disabled = false; if (msg) msg.innerHTML = studioBad(e); });
}
