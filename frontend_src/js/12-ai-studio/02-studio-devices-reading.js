// ---------- device dropdowns -> TAG dropdowns ----------
function studioFillComps(devSelId, compSelId, allowAny) {
  var ds = aiEl(devSelId), cs = aiEl(compSelId); if (!ds || !cs) return;
  var d = studioDev(ds.value), names = (d && d.components) || [], prev = cs.value;
  var html = (allowAny ? '<option value="">' + escHtml(tt('sopAnyComp')) + '</option>' : '')
    + names.map(function(n) { return '<option value="' + escHtml(n) + '">' + escHtml(n) + '</option>'; }).join('');
  cs.innerHTML = html || '<option value="">' + escHtml(tt('noTag')) + '</option>';
  for (var i = 0; i < cs.options.length; i++) { if (cs.options[i].value === prev) { cs.value = prev; break; } }
}
function labDevChanged() { studioFillComps('corrDev', 'corrComp', false); }
function studioAfterSync() { studioFillComps('sopDev', 'sopComp', true); labDevChanged(); if (typeof studioFillComps === 'function') studioFillComps('mwDev', 'mwComp', true); }

// ---------- 1. AI-generated SOP ----------
function generateSOP() {
  var out = aiEl('sopOutput'), d = studioDev(aiEl('sopDev').value);
  aiEl('sopMeta').innerHTML = ''; aiEl('sopActions').innerHTML = ''; aiEl('sopSources').innerHTML = ''; STUDIO.sop = null;
  if (!d || d.dbId == null) { out.textContent = tt('studioNeedReal'); return; }
  out.textContent = tt('loading');
  aimsFetch('/ai/sop/generate', {method: 'POST', timeout: 180000, body: JSON.stringify({
    device_id: d.dbId, sop_type: aiEl('sopType').value, component_name: aiEl('sopComp').value || null, lang: studioLang()})
  }).then(function(r) { STUDIO.sop = r; studioRenderSop(); })
    .catch(function(e) { out.textContent = ''; aiEl('sopMeta').innerHTML = studioBad(e); });
}
function studioRenderSop() {
  var r = STUDIO.sop; if (!r) return;
  aiEl('sopOutput').textContent = r.content;
  var c = r.context || {};
  aiEl('sopMeta').innerHTML = '<span class="ai-pill" style="background:#fff7e6;color:#d46b08">' + escHtml(tt('sopDraft')) + '</span> ' + studioBy(r.generated_by)
    + '<div class="ai-muted" style="margin-top:4px">' + escHtml(tt('ctxUsed')) + ': ' + (c.has_vetted_sop ? escHtml(tt('ctxVetted')) + ' · ' : '') + escHtml(c.open_alarms) + ' ' + escHtml(tt('ctxAlarms'))
    + ' · ' + escHtml(c.open_work_orders) + ' ' + escHtml(tt('ctxWos')) + ' · ' + escHtml(c.spare_parts) + ' ' + escHtml(tt('ctxParts')) + ' · ' + escHtml(c.knowledge_hits) + ' ' + escHtml(tt('ctxKb')) + '</div>' + studioNotes(r.notes);
  var lbl = {sop: 'srcSop', knowledge: 'srcKb', diagnosis: 'srcDiag', correlation: 'srcCorr'};
  aiEl('sopSources').innerHTML = (r.sources && r.sources.length) ? '<div class="ai-meta"><b>' + escHtml(tt('sources')) + '</b>' + r.sources.map(function(s) {
    return '<div>• <span class="ai-pill">' + escHtml(tt(lbl[s.type] || 'sources')) + '</span> ' + escHtml(s.title) + (s.excerpt ? ' — ' + escHtml(s.excerpt) : '') + '</div>';
  }).join('') + '</div>' : '';
  aiEl('sopActions').innerHTML = '<div class="ai-actions"><button class="btn btn-gray" id="sopSaveBtn" onclick="studioSaveSop()">' + escHtml(tt('sopSave')) + '</button></div><div id="sopSaveMsg"></div>';
}
function studioSaveSop() {
  var r = STUDIO.sop; if (!r) return;
  var btn = aiEl('sopSaveBtn'), msg = aiEl('sopSaveMsg'); if (btn) btn.disabled = true;   // saves exactly the text the reviewer saw
  aimsFetch('/maintenance/sop', {method: 'POST', body: JSON.stringify({
    device_model_id: r.device_model_id, sop_type: r.sop_type, title: r.title, content: r.content, version: 'AI-draft'})
  }).then(function(row) {
    msg.innerHTML = '<div class="alert-item alert-normal">' + escHtml(tt('sopSaved', {id: row.id})) + (r.device_model_id == null ? '<br>' + escHtml(tt('sopSaveNoModel')) : '') + '</div>';
  }).catch(function(e) { if (btn) btn.disabled = false; msg.innerHTML = studioBad(e); });
}

// ---------- 2. AI-generated ROI ----------
var ROI_ROWS = [
  ['purchase_value', 'Purchase value', '购置价值', 0], ['net_book_value', 'Net book value', '账面净值', 0], ['net_book_value_pct', 'NBV %', '净值占比 %', 1],
  ['depreciation_in_period', 'Depreciation in period', '期间折旧', 0], ['maintenance_cost', 'Maintenance cost', '期间维护成本', 0],
  ['annual_maintenance_cost', 'Annualised maintenance', '年化维护成本', 0], ['maintenance_cost_ratio_pct', 'Maintenance / purchase %', '维护成本占比 %', 2],
  ['total_cost_period', 'Total cost in period', '期间总成本', 0], ['work_orders', 'Work orders', '工单数', 0], ['corrective_share_pct', 'Corrective share %', '故障性工单占比 %', 0],
  ['alarms', 'Alarms', '报警次数', 0], ['cost_per_work_order', 'Cost / work order', '单工单成本', 0], ['benefit_period', 'Benefit in period', '期间收益', 0],
  ['net_benefit_period', 'Net benefit', '期间净收益', 0], ['roi_pct', 'ROI %', 'ROI %', 1], ['payback_months', 'Payback (months)', '回收期（月）', 1]
];
function calcROI() {
  var out = aiEl('roiResult'), d = studioDev(aiEl('roiDev').value);
  STUDIO.roi = null;
  if (!d || d.dbId == null) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('studioNeedReal')) + '</div>'; return; }
  var b = parseFloat(aiEl('roiBenefit').value);
  var body = {device_id: d.dbId, period_months: Math.max(1, Math.min(120, parseInt(aiEl('roiPer').value, 10) || 12)), lang: studioLang()};
  if (!isNaN(b) && b >= 0) body.annual_benefit = b;
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/roi/generate', {method: 'POST', body: JSON.stringify(body), timeout: 180000}).then(function(r) { STUDIO.roi = r; studioRenderRoi(); })
    .catch(function(e) { out.innerHTML = studioBad(e); });
}
function studioRenderRoi() {
  var r = STUDIO.roi, out = aiEl('roiResult'); if (!r || !out) return;
  var zh = studioLang() === 'zh', m = r.metrics;
  var cards = ROI_ROWS.filter(function(x) { return m[x[0]] != null; }).map(function(x) {
    var big = x[0] === 'roi_pct';
    var tone = big ? (m.roi_pct >= 0 ? '#52c41a' : '#f5222d') : '#333';
    return '<div class="st-card"><div class="k">' + escHtml(zh ? x[2] : x[1]) + '</div><div class="v" style="color:' + tone + '">' + escHtml(studioNum(m[x[0]], x[3])) + '</div></div>';
  }).join('');
  var assump = (r.assumptions || []).concat(r.formulas || []);
  out.innerHTML = '<div class="ai-meta"><b>' + escHtml(r.device_code) + '</b>' + (r.asset_code ? ' · ' + escHtml(r.asset_code) : '') + ' · ' + escHtml(m.period_months) + ' ' + escHtml((zh ? '个月' : 'months')) + ' ' + studioBy(r.generated_by) + '</div>'
    + '<div class="ai-muted">' + escHtml(tt('roiMetrics')) + '</div><div class="st-cards">' + cards + '</div>'
    + (m.roi_pct == null ? '<div class="ai-muted">' + escHtml(tt('roiNote')) + '</div>' : '')
    + (r.flags && r.flags.length ? '<h4 style="margin:12px 0 6px">' + escHtml(tt('roiFlags')) + '</h4>' + studioMsgs(r.flags, 'warning') : '')
    + (r.data_gaps && r.data_gaps.length ? '<h4 style="margin:12px 0 6px">' + escHtml(tt('roiGaps')) + '</h4>' + studioMsgs(r.data_gaps, 'normal') : '')
    + '<div style="white-space:pre-wrap;margin:12px 0;font-size:13px">' + escHtml(r.narrative) + '</div>' + studioNotes(r.notes)
    + (assump.length ? '<details style="margin-top:8px"><summary class="ai-muted">' + escHtml(tt('roiAssump')) + '</summary>' + assump.map(function(a) { return '<div class="ai-muted">• ' + escHtml(a[studioLang()]) + '</div>'; }).join('') + '</details>' : '');
}

// ---------- 3. AI reading of Data Analysis ----------
function daAiRead() {
  var out = aiEl('daAiResult'), src = aiEl('daAiSource').value, body = {check_sum: aiEl('daAiSum').checked, lang: studioLang()};
  STUDIO.read = null;
  if (src === 'server') {
    var id = parseInt(aiEl('daImportDevice').value, 10);
    if (isNaN(id)) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('daNeedDev')) + '</div>'; return; }
    body.device_id = id; body.hours = Math.max(1, Math.min(2160, parseInt(aiEl('daAiHours').value, 10) || 24));
  } else {
    var ys = getYCols();
    if (!ys.length) { out.innerHTML = '<div class="alert-item alert-warning">' + escHtml(tt('daNoSeries')) + '</div>'; return; }
    var rows = daState.filtered.length ? daState.filtered : daState.rows, step = Math.max(1, Math.ceil(rows.length / 5000)), series = {};
    ys.slice(0, 40).forEach(function(y) {
      var v = []; for (var i = 0; i < rows.length; i += step) { var n = parseFloat(rows[i][y]); v.push(isNaN(n) ? null : n); }
      series[y] = v;
    });
    body.series = series;
  }
  out.innerHTML = '<div class="ai-muted">' + escHtml(tt('loading')) + '</div>';
  aimsFetch('/ai/analysis/read', {method: 'POST', body: JSON.stringify(body), timeout: 180000}).then(function(r) { STUDIO.read = r; studioRenderRead(); })
    .catch(function(e) { out.innerHTML = studioBad(e); });
}
function studioRenderRead() {
  var r = STUDIO.read, out = aiEl('daAiResult'); if (!r || !out) return;
  var k = studioLang(), mark = {critical: 'alert-critical', warning: 'alert-warning', info: 'alert-normal'};
  var rows = r.series.map(function(s) {
    return '<tr><td>' + escHtml(s.name) + '</td><td>' + escHtml(s.count) + '</td><td>' + studioNum(s.min, 3) + '</td><td>' + studioNum(s.max, 3) + '</td><td>' + studioNum(s.mean, 3)
      + '</td><td>' + studioNum(s.std, 3) + '</td><td>' + escHtml(s.trend ? tt(s.trend) : '-') + '</td></tr>';
  }).join('');
  var corr = (r.correlations || []).slice(0, 3).map(function(c) { return escHtml(c.a + ' ↔ ' + c.b + ': r=' + c.r); }).join(' · ');
  out.innerHTML = '<div class="ai-meta">' + studioBy(r.generated_by) + ' <span class="ai-pill">' + escHtml(r.source === 'server' ? tt('daSrcServer') : tt('daSrcSheet')) + '</span></div>'
    + '<div style="white-space:pre-wrap;margin:8px 0;font-size:13px">' + escHtml(r.narrative) + '</div>' + studioNotes(r.notes)
    + '<h4 style="margin:12px 0 6px">' + escHtml(tt('findings')) + '</h4>'
    + r.findings.map(function(f) { return '<div class="alert-item ' + mark[f.severity] + '">' + escHtml(f[k]) + '</div>'; }).join('')
    + '<h4 style="margin:12px 0 6px">' + escHtml(tt('seriesStats')) + '</h4><div class="table-wrap"><table><thead><tr><th>' + escHtml(tt('thName')) + '</th><th>' + escHtml(tt('thCount')) + '</th><th>'
    + escHtml(tt('thMin')) + '</th><th>' + escHtml(tt('thMax')) + '</th><th>' + escHtml(tt('thMean')) + '</th><th>' + escHtml(tt('thStd')) + '</th><th>' + escHtml(tt('thTrend')) + '</th></tr></thead><tbody>' + rows + '</tbody></table></div>'
    + (corr ? '<div class="ai-muted" style="margin-top:8px">' + escHtml(tt('corrTop')) + ': ' + corr + '</div>' : '');
}

