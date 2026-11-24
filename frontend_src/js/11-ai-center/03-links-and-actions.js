function aiRenderLinks() {
  var box = aiEl('aiLinks'); if (!box) return;
  if (!AI_SEL || !AI_LINKS) { box.innerHTML = ''; return; }
  var zh = currentLang === 'zh';
  box.innerHTML = AI_LINKS.map(function(l) {
    var warn = (l.menu === 'dash' || l.menu === 'maint') && l.count > 0;
    var label = escHtml(zh ? l.label_zh : l.label_en);
    var extra = (l.count != null ? ' <b>' + escHtml(l.count) + '</b>' : '') + (l.detail ? ' <span class="ai-muted">' + escHtml(l.detail) + '</span>' : '');
    return '<button class="ai-chip' + escHtml((warn ? ' warn' : '')) + '" onclick="aiJump(\'' + jsSq(l.menu) + '\')">' + label + extra + ' ↗</button>';
  }).join('');
}

// ---------- navigation helpers (AI Center <-> other menus) ----------
function gotoPage(id) {
  var btn = null;
  document.querySelectorAll('.nav-btn').forEach(function(b) {
    if ((b.getAttribute('onclick') || '').indexOf("showPage('" + id + "'") === 0) btn = b;
  });
  showPage(id, btn);
}
function aiShowTab(tab) {
  var btn = null;
  document.querySelectorAll('#page-ai .tab-btn').forEach(function(b) {
    if ((b.getAttribute('onclick') || '').indexOf("switchAiTab('" + tab + "'") === 0) btn = b;
  });
  if (btn) switchAiTab(tab, btn);
}
function aiJump(menu) {
  var d = AI_SEL;
  // "cert" (Lab AI certification) and "roi" (ROI / cost health) are cross-menu summaries, not
  // pages of their own: they open the device's certification / ROI tools in Lab / Maintenance.
  if (menu === 'cert') {
    gotoPage('lab'); if (typeof labShowTab === 'function') labShowTab('corr');
    if (d) { var cs = aiEl('corrDev'); if (cs) { cs.value = d.device_code; if (typeof labDevChanged === 'function') labDevChanged(); } }
    return;
  }
  if (menu === 'roi') {
    gotoPage('maint'); if (typeof maintShowTab === 'function') maintShowTab('roi');
    if (d) { var rs = aiEl('roiDev'); if (rs) rs.value = d.device_code; }
    return;
  }
  gotoPage(menu);
  if (!d) return;
  if (menu === 'dev') { var s = aiEl('devSearch'); if (s) { s.value = d.device_code; if (typeof filterDevices === 'function') filterDevices(); } }
  aiSyncMenus(d);
}
function aiOpenForId(id, tab, comp) {
  gotoPage('ai');
  aimsFetch('/ai/devices/' + id + '/context').then(function(r) { aiSelect(r.device, tab || 'diag', comp, r.links); })
    .catch(function() {
      var d = devices.filter(function(x) { return x.dbId === id; })[0];
      if (d) aiSelect(aiHitFromLocal(d), tab || 'diag', comp); else aiShowTab(tab || 'diag');
    });
}
function aiOpenForDevice(d, tab, comp) {
  if (d && d.dbId != null) { aiOpenForId(d.dbId, tab, comp); return; }
  gotoPage('ai');
  if (d) aiSelect(aiHitFromLocal(d), tab || 'diag', comp); else aiShowTab(tab || 'sel');
}
function aiOpenForIdx(i) { aiOpenForDevice(devices[i], 'diag'); }
function aiOpenSelection() { gotoPage('ai'); aiShowTab('sel'); }
// A clickable "🤖 code" for any list that only knows the numeric device id.
function aiDevLink(devId) {
  if (devId == null) return '-';
  var d = devices.filter(function(x) { return x.dbId === devId; })[0];
  return '<a href="#" class="ai-link" title="Ask AI" onclick="aiOpenForId(' + Number(devId) + ',\'diag\');return false">🤖 ' + escHtml(d ? d.id : ('Device #' + devId)) + '</a>';
}
function aiUse(key, tab) { var h = AI_HITS[key]; if (h) { gotoPage('ai'); aiSelect(h, tab || 'diag'); } }
function aiUseJump(key, menu) { var h = AI_HITS[key]; if (h) aiJumpFor(h, menu); }
function aiJumpFor(h, menu) {
  gotoPage(menu);
  if (menu === 'dev') { var s = aiEl('devSearch'); if (s) { s.value = h.device_code; if (typeof filterDevices === 'function') filterDevices(); } }
}
function aiPickCode(code) {
  aiSearchDevices(code, 5).then(function(r) {
    var h = r.items.filter(function(x) { return x.device_code === code; })[0];
    if (h) { aiReg(h); gotoPage('ai'); aiSelect(h, 'diag'); }
  });
}

// Keep the hard-coded device dropdowns of other menus in sync with the real device list.
function aiBindDeviceSelects() {
  if (!devices || !devices.length) return;
  ['sopDev', 'roiDev', 'corrDev', 'mwDev'].forEach(function(id) {
    var sel = aiEl(id); if (!sel) return;
    var cur = sel.value;
    sel.innerHTML = devices.map(function(d) {
      return '<option value="' + escHtml(d.id) + '">' + escHtml(d.id) + ' · ' + escHtml(d.name) + '</option>';
    }).join('');
    var want = AI_SEL ? AI_SEL.device_code : cur;
    for (var i = 0; i < sel.options.length; i++) { if (sel.options[i].value === want) { sel.value = want; break; } }
  });
}

// ---------- shared result helpers ----------
function aiNeedDevice(out) {
  if (AI_SEL) return true;
  out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('pickDevFirst')) + '</div>';
  return false;
}
function aiDemoNote() { return '<div class="ai-muted" style="margin-top:6px">' + escHtml(tt('demoNote')) + '</div>'; }
function aiErr(e) {
  return '<div class="alert-item alert-critical">' + escHtml(tt('failed')) + ': ' + escHtml(e && e.message ? e.message : e) + '</div>';
}
function aiPct(c) { c = Number(c) || 0; return Math.round(c <= 1 ? c * 100 : c); }

// ---------- Diagnosis ----------
function runDiagnosis() {
  var out = aiEl('diagResult');
  if (!aiNeedDevice(out)) return;
  var d = AI_SEL, comp = aiEl('diagComp').value, sym = aiEl('diagSym').value;
  if (!comp) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('noTag')) + '</div>'; return; }
  if (d.id == null) {   // local demo device — clearly labelled, never presented as real
    out.innerHTML = '<div class="alert-item alert-warning"><strong>' + escHtml(d.device_code) + '</strong> - ' + escHtml(comp)
      + ' ' + escHtml((sym || 'drift').toLowerCase()) + '.<br>' + escHtml(tt('recommendation')) + ': Schedule calibration within 7 days.' + aiDemoNote() + '</div>';
    return;
  }
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  var body = {device_id: d.id, component_name: comp};
  if (sym) body.symptom = sym;
  aimsFetch('/ai/diagnose', {method: 'POST', body: JSON.stringify(body), timeout: 30000}).then(function(r) {
    if (AI_SEL !== d) return;
    var conf = aiPct(r.confidence);
    var sev = /HIGH SEVERITY/i.test(r.diagnosis || '') ? 'critical' : (conf >= 60 ? 'warning' : 'normal');
    AI_LAST_DIAG = {device_id: d.id, device_code: d.device_code, component: comp, diagnosis: r.diagnosis || '', confidence: conf};
    out.innerHTML = '<div class="alert-item alert-' + sev + '"><strong>' + escHtml(d.device_code) + '</strong> · ' + escHtml(comp)
      + '<br>' + escHtml(tt('symptom')) + ': <b>' + escHtml(r.symptom) + '</b>' + (r.symptom_auto_detected ? ' <span class="ai-pill q">' + escHtml(tt('autoDet')) + '</span>' : '')
      + '<br>' + escHtml(r.diagnosis) + '<br>' + escHtml(tt('confidence')) + ': ' + conf + '%'
      + '<br>' + escHtml(L('Model version', '模型版本')) + ': ' + escHtml(r.model_version || 'unknown') + ' · ' + escHtml(L('Rule pack version', '规则包版本')) + ': ' + escHtml(r.rule_pack_version || 'unknown')
      + (r.evidence ? '<br>' + escHtml(L('Evidence', '诊断依据')) + ': ' + escHtml(L('rule', '规则')) + ' ' + escHtml(r.evidence.rule_id || '-') + ' · ' + escHtml(L('valid readings', '有效读数')) + ' ' + escHtml(String(r.evidence.points == null ? '-' : r.evidence.points)) + ' · ' + escHtml(L('bad readings excluded', '已剔除 bad 读数')) + ' ' + escHtml(String(r.evidence.bad_excluded == null ? '-' : r.evidence.bad_excluded)) : '')
      + '<br>' + escHtml(tt('recommendation')) + ': ' + escHtml(r.recommendation) + '</div>'
      + '<div class="ai-actions"><button class="btn btn-primary" id="aiWoBtn" onclick="aiCreateWorkOrder()">' + escHtml(tt('mkWo')) + '</button>'
      + '<button class="btn btn-gray" onclick="aiJump(\'maint\')">' + escHtml(tt('toSop')) + ' ↗</button>'
      + '<button class="btn btn-gray" onclick="aiJump(\'danal\')">' + escHtml(tt('toData')) + ' ↗</button></div><div id="aiWoMsg"></div>';
  }).catch(function(e) { if (AI_SEL === d) out.innerHTML = aiErr(e); });
}
function aiCreateWorkOrder() {
  var r = AI_LAST_DIAG; if (!r) return;
  var btn = aiEl('aiWoBtn'), msg = aiEl('aiWoMsg');
  if (btn) btn.disabled = true;   // one click = one work order
  var title = ('[AI] ' + r.device_code + ' ' + r.component + ': ' + r.diagnosis).slice(0, 190);
  aimsFetch('/maintenance/work-orders', {
    method: 'POST',
    body: JSON.stringify({device_id: r.device_id, title: title, order_type: 'inspection', priority: r.confidence >= 75 ? 'high' : 'medium'})
  }).then(function(wo) {
    if (msg) msg.innerHTML = '<div class="alert-item alert-normal">' + escHtml(tt('woDone')) + ' #' + escHtml(wo.id)
      + ' · <a href="#" class="ai-link" onclick="aiJump(\'maint\');return false">' + escHtml(tt('woOpen')) + ' ↗</a></div>';
    aiRefreshLinks();
  }).catch(function(e) { if (btn) btn.disabled = false; if (msg) msg.innerHTML = aiErr(e); });
}
function aiRefreshLinks() {
  var d = AI_SEL; if (!d || d.id == null) return;
  aimsFetch('/ai/devices/' + d.id + '/context').then(function(r) { if (AI_SEL === d) { AI_LINKS = r.links; aiRenderLinks(); } }).catch(function() {});
}

