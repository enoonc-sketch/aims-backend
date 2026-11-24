function tt(key, vars) {
  var d = AI_T[currentLang] || AI_T.en;
  var s = d[key] != null ? d[key] : (AI_T.en[key] != null ? AI_T.en[key] : key);
  if (vars) { for (var k in vars) { s = s.split('{' + k + '}').join(vars[k]); } }
  return s;
}
function aiEl(id) { return document.getElementById(id); }
function escHtml(s) {
  return String(s == null ? '' : s).replace(/[&<>"']/g, function(c) {
    return {'&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;'}[c];
  });
}
// L-06：单引号 JS 字符串转义，专用于 onclick="fn('...')" 里的服务端值。
// escHtml 在这里不够：它把 ' 转成 &#39;，浏览器解析属性后又变回 '，
// 起不到 JS 字符串内的转义作用。HTML 文本/属性仍用 escHtml。
function jsSq(s) { return String(s == null ? '' : s).replace(/\\/g, '\\\\').replace(/'/g, "\\'"); }

var AI_SEL = null;            // the device picked in AI Center (a "hit" object)
var AI_LINKS = null;          // cross-menu footprint of AI_SEL
var AI_HITS = {};             // registry: key -> hit, so inline handlers never embed JSON
var AI_KEY = 0;
var AI_PICK_ITEMS = [], AI_PICK_ACTIVE = -1, AI_PICK_TIMER = null, AI_PICK_SEQ = 0;
var AI_LAST_DIAG = null, AI_LAST_SELECT = null, AI_LAST_PICK = null;

function aiReg(hit) { hit._k = 'k' + (++AI_KEY); AI_HITS[hit._k] = hit; return hit._k; }

// ---------- local fallback (backend unreachable / demo devices) ----------
function aiHitFromLocal(d) {
  var comps = (d.components && d.components.length) ? d.components : ['Nitrogen', 'Methane', 'CO2'];
  return {
    id: d.dbId != null ? d.dbId : null, device_code: d.id, name: d.name, status: d.status,
    health_score: d.health, protocol: d.protocol, model_name: d.model, location: d.location || null,
    components: comps, gateways: [], active_alarms: 0, open_work_orders: 0, points_24h: 0, lab_samples: 0,
    matched_in: [], _local: true
  };
}
function aiLocalHits(q) {
  q = (q || '').toLowerCase().trim();
  return devices.filter(function(d) {
    if (!q) return true;
    return [d.id, d.name, d.model, d.protocol, d.status, d.location].join(' ').toLowerCase().indexOf(q) !== -1;
  }).map(aiHitFromLocal);
}
function aiSearchDevices(q, limit) {
  return aimsFetch('/ai/devices/search?q=' + encodeURIComponent(q || '') + '&limit=' + limit).then(function(r) {
    return {items: r.items, parsed: r.parsed, total: r.total, local: false};
  }).catch(function() {
    var all = aiLocalHits(q);
    return {items: all.slice(0, limit), parsed: null, total: all.length, local: true};
  });
}

// ---------- the searchable picker ----------
function aiStatusTag(st) {
  var sc = st === 'online' ? 'tg' : st === 'offline' ? 'to' : st === 'warning' ? 'tw' : 'tr';
  return '<span class="tag ' + sc + '">' + escHtml(String(st || '').charAt(0).toUpperCase() + String(st || '').slice(1)) + '</span>';
}
function aiPickerInput() { clearTimeout(AI_PICK_TIMER); AI_PICK_TIMER = setTimeout(aiPickerRun, 180); }
function aiPickerRun() {
  var q = aiEl('aiPickInput').value, seq = ++AI_PICK_SEQ;
  aiSearchDevices(q, 8).then(function(r) {
    if (seq !== AI_PICK_SEQ) return;   // a newer keystroke superseded this response
    AI_LAST_PICK = r; AI_PICK_ITEMS = r.items; AI_PICK_ACTIVE = r.items.length ? 0 : -1;
    r.items.forEach(aiReg);
    aiRenderPickList();
  });
}
function aiRenderPickList() {
  var box = aiEl('aiPickList'), r = AI_LAST_PICK;
  if (!r) { box.style.display = 'none'; return; }
  var html = AI_PICK_ITEMS.map(function(h, i) {
    var chips = (h.matched_in || []).map(function(m) { return '<span class="ai-pill q">' + escHtml(m) + '</span>'; }).join('');
    var warn = (h.active_alarms ? ' <span class="ai-pill" style="background:#fff1f0;color:#cf1322">⚠ ' + h.active_alarms + '</span>' : '');
    return '<div class="ai-pick-item' + (i === AI_PICK_ACTIVE ? ' active' : '') + '" onclick="aiPickIdx(' + i + ')">'
      + '<b>' + escHtml(h.device_code) + '</b><span>' + escHtml(h.name) + '</span>'
      + '<span class="ai-muted">' + escHtml(h.model_name || '') + '</span>' + aiStatusTag(h.status)
      + '<span class="ai-muted">' + Math.round(h.health_score) + '%</span>' + warn + chips + '</div>';
  }).join('');
  if (!AI_PICK_ITEMS.length) html = '<div class="ai-pick-foot">' + escHtml(tt('noMatch')) + '</div>';
  html += '<div class="ai-pick-foot">' + escHtml(tt('matches', {n: r.total}) + (r.total > AI_PICK_ITEMS.length ? ' · ' + tt('showing', {n: AI_PICK_ITEMS.length}) : '')
    + (r.local ? ' · ' + tt('localData') : '')) + '</div>';
  box.innerHTML = html; box.style.display = 'block';
  var p = r.parsed, chips2 = [];
  if (p) {
    (p.components || []).forEach(function(x) { chips2.push('TAG=' + x); });
    (p.statuses || []).forEach(function(x) { chips2.push('status=' + x); });
    (p.analyzer_types || []).forEach(function(x) { chips2.push('type=' + x); });
    (p.protocols || []).forEach(function(x) { chips2.push('protocol=' + x); });
    (p.terms || []).forEach(function(x) { chips2.push('"' + x + '"'); });
  }
  aiEl('aiPickParsed').innerHTML = chips2.length
    ? escHtml(tt('understood')) + ': ' + chips2.map(function(c) { return '<span class="ai-pill q">' + escHtml(c) + '</span>'; }).join('') : '';
}
function aiPickerKey(e) {
  var n = AI_PICK_ITEMS.length;
  if (e.key === 'ArrowDown' && n) { AI_PICK_ACTIVE = (AI_PICK_ACTIVE + 1) % n; aiRenderPickList(); e.preventDefault(); }
  else if (e.key === 'ArrowUp' && n) { AI_PICK_ACTIVE = (AI_PICK_ACTIVE - 1 + n) % n; aiRenderPickList(); e.preventDefault(); }
  else if (e.key === 'Enter') { if (AI_PICK_ACTIVE >= 0) aiPickIdx(AI_PICK_ACTIVE); e.preventDefault(); }
  else if (e.key === 'Escape') { aiClosePickList(); }
}
function aiClosePickList() { var b = aiEl('aiPickList'); if (b) b.style.display = 'none'; }
function aiPickIdx(i) { var h = AI_PICK_ITEMS[i]; if (h) { aiSelect(h); } }
document.addEventListener('click', function(e) {
  var t = e.target;
  while (t && t.nodeType === 1) { if (t.classList && t.classList.contains('ai-picker-box')) return; t = t.parentNode; }
  aiClosePickList();
});

// ---------- selecting a device ----------
function aiFillComps(hit, comp) {
  ['diagComp', 'predComp'].forEach(function(id) {
    var sel = aiEl(id); if (!sel) return;
    var names = (hit && hit.components) || [];
    if (!names.length) {
      sel.innerHTML = '<option value="">' + escHtml(hit ? tt('noTag') : tt('pickDevFirst')) + '</option>'; sel.disabled = true; return;
    }
    sel.disabled = false;
    var want = comp != null ? comp : sel.value;
    sel.innerHTML = names.map(function(n) {
      return '<option value="' + escHtml(n) + '"' + escHtml((want === n ? ' selected' : '')) + '>' + escHtml(n) + '</option>';
    }).join('');
  });
}
function aiSyncMenus(hit) {
  ['sopDev', 'roiDev', 'corrDev', 'mwDev'].forEach(function(id) {
    var sel = aiEl(id); if (!sel) return;
    for (var i = 0; i < sel.options.length; i++) { if (sel.options[i].value === hit.device_code) { sel.value = hit.device_code; break; } }
  });
  var da = aiEl('daImportDevice'); if (da && hit.id != null) da.value = String(hit.id);
}
function aiSelect(hit, tab, comp, links) {
  if (hit._k == null) aiReg(hit);
  AI_SEL = hit; AI_LINKS = null; AI_LAST_DIAG = null;
  var inp = aiEl('aiPickInput'); if (inp) inp.value = '';
  aiClosePickList(); aiEl('aiPickParsed').innerHTML = '';
  ['diagResult', 'predResult', 'healthResult'].forEach(function(id) { var e = aiEl(id); if (e) e.innerHTML = ''; });
  aiFillComps(hit, comp); aiSyncMenus(hit); aiRenderBar();
  if (links) { AI_LINKS = links; aiRenderLinks(); }
  else if (hit.id != null) {
    aimsFetch('/ai/devices/' + hit.id + '/context').then(function(r) {
      if (AI_SEL !== hit) return; AI_LINKS = r.links; aiRenderLinks();
    }).catch(function() { if (AI_SEL === hit) { AI_LINKS = aiLocalLinks(hit); aiRenderLinks(); } });
  } else { AI_LINKS = aiLocalLinks(hit); aiRenderLinks(); }
  if (tab) aiShowTab(tab);
}
function aiClear() {
  AI_SEL = null; AI_LINKS = null; AI_LAST_DIAG = null;
  aiFillComps(null); aiRenderBar(); aiRenderLinks();
  ['diagResult', 'predResult', 'healthResult'].forEach(function(id) { var e = aiEl(id); if (e) e.innerHTML = ''; });
}
function aiLocalLinks(h) {
  return [
    {menu: 'dev', label_zh: '设备管理', label_en: 'Devices', count: null},
    {menu: 'comm', label_zh: '通讯（TAG/网关）', label_en: 'Comm (TAGs / gateways)', count: (h.components || []).length},
    {menu: 'danal', label_zh: '数据（近24h点数）', label_en: 'Data (24h points)', count: h.points_24h || 0},
    {menu: 'dash', label_zh: '活动报警', label_en: 'Active alarms', count: h.active_alarms || 0},
    {menu: 'maint', label_zh: '未关闭工单', label_en: 'Open work orders', count: h.open_work_orders || 0},
    {menu: 'asset', label_zh: '资产', label_en: 'Asset', count: h.asset_code ? 1 : 0},
    {menu: 'lab', label_zh: '实验室样本', label_en: 'Lab samples', count: h.lab_samples || 0}
  ];
}
function aiRenderBar() {
  var box = aiEl('aiPickSel'), d = AI_SEL;
  if (box) {
    box.innerHTML = d
      ? '<b>' + escHtml(d.device_code) + '</b><span>' + escHtml(d.name) + '</span>'
        + '<span class="ai-muted">' + escHtml(d.model_name || '') + '</span>' + aiStatusTag(d.status)
        + '<span class="ai-muted">' + Math.round(d.health_score) + '%</span>'
        + '<button class="ai-chip" onclick="aiClear()">✕ ' + escHtml(tt('clear')) + '</button>'
      : '<span class="ai-muted">' + escHtml(tt('noSel')) + '</span>';
  }
  var sc = aiEl('chatScopeDev'); if (sc) sc.textContent = d ? d.device_code : tt('chatNoDev');
}
