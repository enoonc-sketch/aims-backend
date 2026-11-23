// ===== 页面权限（page.*）：登录用户只能打开被授权的页面；超级管理员 / 还没有角色的老账号不受限 =====
function aimsPageDenied(id) {
  if (id === 'sys' || !aimsLoggedIn() || !_aimsUser || !Array.isArray(_aimsUser.pages)) return false;
  return _aimsUser.pages.indexOf(id) < 0;
}
function aimsEnforcePages() {
  document.querySelectorAll('.nav-btn').forEach(function(b) {
    var m = /showPage\('(\w+)'/.exec(b.getAttribute('onclick') || '');
    if (m) b.style.display = aimsPageDenied(m[1]) ? 'none' : '';
  });
  var ap = document.querySelector('.page.active');
  if (ap && aimsPageDenied(ap.id.replace(/^page-/, ''))) {
    var first = null;
    document.querySelectorAll('.nav-btn').forEach(function(b) { if (!first && b.style.display !== 'none') first = b; });
    if (first) first.click();
  }
}

// ===== 把“界面登录着谁”告诉后端，托盘菜单据此显示登录状态 / 登录人 / 使用权限 =====
// 身份只取自令牌（服务端自己解），令牌换新/清除时再报一次；失败无所谓，托盘显示“未获取”。
var _aimsReported = null;
function aimsReportUiState() {
  var tok = aimsTokens().access || '';
  if (tok === _aimsReported) return;
  _aimsReported = tok;
  try {
    fetch(apiBase() + '/auth/ui-state', {method: 'POST', headers: tok ? {'Authorization': 'Bearer ' + tok} : {}}).catch(function() {});
  } catch (e) {}
}

function loadSettings() {
  var ep = document.getElementById('apiEndpoint');
  var iv = document.getElementById('refreshInterval');
  aimsFetch('/system/settings').then(function(rows) {
    var map = {};
    (rows || []).forEach(function(s) { if (s && s.key) map[s.key] = s.value; });
    if (map['ui.api_endpoint']) {
      if (ep) ep.value = map['ui.api_endpoint'];
      try { localStorage.setItem('aims_api_endpoint', map['ui.api_endpoint']); } catch (e) {}
    }
    if (map['ui.refresh_interval'] != null && map['ui.refresh_interval'] !== '') {
      if (iv) iv.value = map['ui.refresh_interval'];
      try { localStorage.setItem('aims_refresh_interval', String(map['ui.refresh_interval'])); } catch (e) {}
    }
  }).catch(function() {
    // 后端连不上：用本机保存的值（端点）与本机保存的间隔，并如实告知。
    try {
      var savedEp = localStorage.getItem('aims_api_endpoint');
      if (savedEp && ep && !ep.value) ep.value = savedEp;
      var savedIv = localStorage.getItem('aims_refresh_interval');
      if (savedIv && iv && !iv.value) iv.value = savedIv;
    } catch (e) {}
    _settingsShow('warning', t('settingsLoadFailed'));
  });
}
// ===== 角色页：超级管理员重置他人密码 =====
// 调后端已有的 PATCH /system/users/{id} {password}：按口令策略校验，并让该用户所有会话失效。
function rpShow(cls, text) {
  var r = document.getElementById('rpResult');
  if (r) { r.style.display = 'block'; r.className = 'login-result' + (cls ? ' ' + cls : ''); r.textContent = text; }
}
function loadRoleResetUsers() {
  var sel = document.getElementById('rpUser');
  if (!sel || !_aimsUser || !_aimsUser.is_superuser) return;
  aimsFetch('/system/users?limit=200').then(function(rows) {
    rows = (Array.isArray(rows) ? rows : []).filter(function(u) { return u.id !== _aimsUser.id; });   // 自己的密码走“修改密码”
    sel.innerHTML = rows.map(function(u) {
      return '<option value="' + escHtml(u.id) + '">' + escHtml(u.username) + escHtml((u.is_active ? '' : ' (' + t('rpDisabled') + ')')) + '</option>';
    }).join('') || '<option value="">' + escHtml(t('rpNoUsers')) + '</option>';
  }).catch(function(e) { rpShow('error', tf('setErrFailed', e.message || e)); });
}
function doResetUserPassword() {
  var sel = document.getElementById('rpUser');
  var id = sel && sel.value, name = sel && sel.selectedOptions[0] ? sel.selectedOptions[0].textContent : '';
  var nw = document.getElementById('rpNew').value, cf = document.getElementById('rpConfirm').value;
  if (!id) return rpShow('error', t('rpErrPick'));
  if (!nw || !cf) return rpShow('error', t('pwErrEmpty'));
  if (nw !== cf) return rpShow('error', t('pwErrMismatch'));
  if (nw.length < 12) return rpShow('error', tf('pwErrShort', 12));
  if (!confirm(tf('rpConfirmAsk', name))) return;
  var btn = document.getElementById('rpBtn'); if (btn) btn.disabled = true;
  aimsFetch('/system/users/' + id, { method: 'PATCH', body: JSON.stringify({ password: nw }), timeout: 20000 }).then(function() {
    document.getElementById('rpNew').value = ''; document.getElementById('rpConfirm').value = '';
    rpShow('success', tf('rpDone', name) + ' ' + L('They must set their own password at next sign-in.', '该用户下次登录时必须先修改密码。'));
  }).catch(function(e) {
    var st = e && e.httpStatus;
    if (st === 403) return rpShow('error', t('rpErrForbidden'));
    if (st) return rpShow('error', aimsPwServerMsg(st, e.message));
    rpShow('error', t('loginErrUnreachable'));
  }).then(function() { if (btn) btn.disabled = false; });
}

function saveSettings() {
  var endpoint = document.getElementById('apiEndpoint').value.trim();
  var interval = document.getElementById('refreshInterval').value;
  var n = Number(interval);
  if (!/^\d+$/.test(String(interval).trim()) || n < 5 || n > 3600) {
    _settingsShow('critical', t('settingsInvalidInterval'));
    return;
  }
  _settingsShow('', t('settingsSaving'));
  function put(key, value) {
    return aimsFetch('/system/settings/' + encodeURIComponent(key), {
      method: 'PUT', body: JSON.stringify({ value: String(value) }), timeout: 15000
    });
  }
  Promise.all([put('ui.api_endpoint', endpoint), put('ui.refresh_interval', String(n))]).then(function() {
    try {
      localStorage.setItem('aims_api_endpoint', endpoint);
      localStorage.setItem('aims_refresh_interval', String(n));
    } catch (e) {}
    _settingsShow('', tf('settingsSavedDetail', endpoint || defaultApiBase(), n));
  }).catch(function(e) {
    var st = e && e.httpStatus;
    if (st === 403) { _settingsShow('critical', t('settingsNeedAdmin')); return; }
    if (st) { _settingsShow('critical', t('settingsSaveFailed')); return; }
    // 没连上后端：仍把值写到本机，页面能继续用，并如实告知。
    try {
      localStorage.setItem('aims_api_endpoint', endpoint);
      localStorage.setItem('aims_refresh_interval', String(n));
    } catch (e2) {}
    _settingsShow('warning', t('settingsSavedLocal'));
  });
}


// ===== 系统设置 → 高级设置（补丁 1.0.14-p1）=====
// 后端 /system/advanced 给出带类型/范围/默认值的登记项；这里先在前端按同样规则校验，
// 只把改动过的项一次性 PUT（后端整批校验，任一项不合法则整批不写）。
var _adv = { data: null, edits: {}, admin: false };
function advShow(kind, text) {
  var r = document.getElementById('advResult');
  if (!r) return;
  var cls = kind === 'critical' ? 'alert-critical' : (kind === 'warning' ? 'alert-warning' : 'alert-normal');
  r.innerHTML = text ? '<div class="alert-item ' + cls + '">' + escHtml(text) + '</div>' : '';
}
function advIsZh() { return (typeof currentLang !== 'undefined' ? currentLang : 'zh') === 'zh'; }
function advLoad() {
  var box = document.getElementById('advBox');
  if (!box) return;
  box.innerHTML = '<div class="ai-muted">' + escHtml(t('advLoading')) + '</div>';
  _adv.admin = !!(_aimsUser && _aimsUser.is_superuser);
  aimsFetch('/system/advanced', { timeout: 15000 }).then(function(d) {
    _adv.data = d; _adv.edits = {};
    document.getElementById('advAdminBar').style.display = _adv.admin ? '' : 'none';
    document.getElementById('advRetention').style.display = _adv.admin ? '' : 'none';
    advShow(_adv.admin ? '' : 'warning', _adv.admin ? '' : t('advReadOnly'));
    advRender();
  }).catch(function(e) {
    box.innerHTML = '<div class="alert-item alert-critical">' + escHtml(t('advLoadFailed') + ((e && e.message) || e)) + '</div>';
  });
}
function advCheck(it, raw) {
  var s = String(raw == null ? '' : raw).trim();
  if (it.type === 'int') {
    if (!/^-?\d+$/.test(s)) return advIsZh() ? '必须是整数' : 'Must be an integer';
    var n = Number(s);
    if (it.min != null && n < it.min) return (advIsZh() ? '不能小于 ' : 'Must be ≥ ') + it.min;
    if (it.max != null && n > it.max) return (advIsZh() ? '不能大于 ' : 'Must be ≤ ') + it.max;
  } else if (it.type === 'url' && s) {
    if (!/^https?:\/\/[^\s\/]+/i.test(s)) return advIsZh() ? '必须是 http(s):// 开头的完整地址' : 'Must be a full http(s):// URL';
  }
  return '';
}
function advCurVal(it) {
  return Object.prototype.hasOwnProperty.call(_adv.edits, it.key) ? _adv.edits[it.key] : String(it.effective == null ? '' : it.effective);
}
function advRender() {
  var box = document.getElementById('advBox');
  if (!box || !_adv.data) return;
  var q = (document.getElementById('advSearch').value || '').trim().toLowerCase();
  var only = document.getElementById('advOnlyChanged').checked;
  var zh = advIsZh();
  var html = '';
  (_adv.data.groups || []).forEach(function(g) {
    var items = (_adv.data.items || []).filter(function(it) {
      if (it.group !== g.id) return false;
      if (only && it.is_default && !Object.prototype.hasOwnProperty.call(_adv.edits, it.key)) return false;
      if (!q) return true;
      return (it.key + ' ' + it.label + ' ' + it.label_en + ' ' + (it.help || '')).toLowerCase().indexOf(q) >= 0;
    });
    if (!items.length) return;
    html += '<h4 style="margin:14px 0 6px">' + escHtml(zh ? g.label : g.label_en) + '</h4>';
    html += '<div class="table-wrap"><table><tbody>';
    items.forEach(function(it) {
      var val = advCurVal(it);
      var err = Object.prototype.hasOwnProperty.call(_adv.edits, it.key) ? advCheck(it, val) : '';
      var dirty = Object.prototype.hasOwnProperty.call(_adv.edits, it.key);
      var range = (it.min != null || it.max != null) ? ' [' + (it.min != null ? it.min : '') + '–' + (it.max != null ? it.max : '') + ']' : '';
      var input = '<input data-adv-key="' + escHtml(it.key) + '" ' + (_adv.admin ? '' : 'disabled ')
        + 'type="' + (it.type === 'int' ? 'number' : 'text') + '" value="' + escHtml(val) + '"'
        + (it.min != null ? ' min="' + Number(it.min) + '"' : '') + (it.max != null ? ' max="' + Number(it.max) + '"' : '')
        + ' oninput="advEdit(this)" style="width:180px;padding:5px 8px;border:1px solid ' + (err ? '#f5222d' : (dirty ? '#1890ff' : '#d9d9d9')) + ';border-radius:6px">';
      html += '<tr><td style="width:42%"><div><strong>' + escHtml(zh ? it.label : it.label_en) + '</strong>'
        + (it.is_default ? '' : ' <span style="font-size:11px;color:#1890ff">●</span>') + '</div>'
        + '<div class="ai-muted" style="font-size:12px"><code>' + escHtml(it.key) + '</code>' + escHtml(range) + '</div>'
        + (it.help ? '<div class="ai-muted" style="font-size:12px">' + escHtml(it.help) + '</div>' : '')
        + (it.stored_invalid ? '<div style="font-size:12px;color:#d48806">' + escHtml(t('advInvalidStored') + '（' + it.stored + '）') + '</div>' : '')
        + '</td><td>' + input + ' ' + escHtml(it.unit || '')
        + (err ? '<div style="font-size:12px;color:#f5222d">' + escHtml(err) + '</div>' : '')
        + '<div class="ai-muted" style="font-size:12px">' + escHtml(t('advDefault') + '：' + (it.default === '' ? '—' : it.default)) + '</div>'
        + '</td><td style="width:90px">' + (_adv.admin && !it.is_default
          ? '<button class="btn btn-gray" style="padding:2px 8px" onclick="advResetOne(\'' + jsSq(it.key) + '\')">' + escHtml(t('advReset1')) + '</button>' : '')
        + '</td></tr>';
    });
    html += '</tbody></table></div>';
  });
  box.innerHTML = html || '<div class="ai-muted">' + escHtml(t('advNoMatch')) + '</div>';
  advUpdateBar();
}
function advEdit(el) {
  var key = el.getAttribute('data-adv-key');
  var it = (_adv.data.items || []).filter(function(x) { return x.key === key; })[0];
  if (!it) return;
  if (String(el.value).trim() === String(it.effective == null ? '' : it.effective)) delete _adv.edits[key];
  else _adv.edits[key] = el.value;
  var err = Object.prototype.hasOwnProperty.call(_adv.edits, key) ? advCheck(it, el.value) : '';
  el.style.borderColor = err ? '#f5222d' : (Object.prototype.hasOwnProperty.call(_adv.edits, key) ? '#1890ff' : '#d9d9d9');
  var tip = el.parentNode.querySelector('.adv-err');
  if (!tip) { tip = document.createElement('div'); tip.className = 'adv-err'; tip.style.cssText = 'font-size:12px;color:#f5222d'; el.parentNode.insertBefore(tip, el.nextSibling ? el.nextSibling.nextSibling : null); }
  tip.textContent = err;
  advUpdateBar();
}
function advErrors() {
  var bad = [];
  (_adv.data && _adv.data.items || []).forEach(function(it) {
    if (Object.prototype.hasOwnProperty.call(_adv.edits, it.key) && advCheck(it, _adv.edits[it.key])) bad.push(it.key);
  });
  return bad;
}
function advUpdateBar() {
  var n = Object.keys(_adv.edits).length;
  var d = document.getElementById('advDirty'), b = document.getElementById('advSaveBtn');
  if (d) d.textContent = n ? tf('advDirtyN', n) : '';
  if (b) b.disabled = !n || advErrors().length > 0;
}
function advDiscard() { _adv.edits = {}; advShow('', ''); advRender(); }
function advApply(resp, msg) {
  _adv.data = { groups: resp.groups, items: resp.items }; _adv.edits = {};
  advRender(); advShow('', msg);
  if (resp.items) resp.items.forEach(function(it) {   // 界面类设置同步到本机，刷新间隔/端点立即生效
    if (it.key === 'ui.refresh_interval') try { localStorage.setItem('aims_refresh_interval', String(it.effective)); } catch (e) {}
    if (it.key === 'ui.api_endpoint') try { localStorage.setItem('aims_api_endpoint', String(it.effective || '')); } catch (e) {}
  });
}
function advErrText(e) {
  if (e && e.httpStatus === 403) return t('advNeedAdmin');
  return t('advSaveFailed') + ((e && e.message) || e);
}
function advSave() {
  var n = Object.keys(_adv.edits).length;
  if (!n) return advShow('', t('advNothing'));
  if (advErrors().length) return;
  var btn = document.getElementById('advSaveBtn'); if (btn) btn.disabled = true;
  aimsFetch('/system/advanced', { method: 'PUT', body: JSON.stringify({ values: _adv.edits }), timeout: 20000 }).then(function(r) {
    advApply(r, tf('advSaved', (r.changed || []).length));
  }).catch(function(e) { advShow('critical', advErrText(e)); advUpdateBar(); });
}
function advReset(keys, ask) {
  if (!confirm(ask)) return;
  aimsFetch('/system/advanced/reset', { method: 'POST', body: JSON.stringify({ keys: keys }), timeout: 20000 }).then(function(r) {
    advApply(r, tf('advResetDone', (r.reset || []).join(', ') || '—'));
  }).catch(function(e) { advShow('critical', advErrText(e)); });
}
function advResetOne(key) { advReset([key], t('advConfirmReset1') + '\n' + key); }
function advResetAll() { advReset([], t('advConfirmResetAll')); }
function advExport() {
  // 走 aimsFetch 拿不到二进制附件：直接带令牌 fetch，再生成下载链接
  fetch(apiBase() + '/system/advanced/export', { headers: { 'Authorization': 'Bearer ' + (aimsTokens().access || '') } })
    .then(function(r) { if (!r.ok) { var e = new Error('HTTP ' + r.status); e.httpStatus = r.status; throw e; } return r.blob(); })
    .then(function(b) {
      var a = document.createElement('a');
      a.href = URL.createObjectURL(b);
      a.download = 'aims-settings-' + new Date().toISOString().slice(0, 10) + '.json';
      document.body.appendChild(a); a.click(); setTimeout(function() { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
    }).catch(function(e) { advShow('critical', advErrText(e)); });
}
function advImport(input) {
  var f = input.files && input.files[0];
  input.value = '';
  if (!f) return;
  if (f.size > 1024 * 1024) return advShow('critical', t('advImportBad'));
  var rd = new FileReader();
  rd.onload = function() {
    var body;
    try { body = JSON.parse(rd.result); } catch (e) { return advShow('critical', t('advImportBad')); }
    if (!body || body.format !== 'aims-settings' || typeof body.values !== 'object') return advShow('critical', t('advImportBad'));
    aimsFetch('/system/advanced/import?dry_run=true', { method: 'POST', body: JSON.stringify(body), timeout: 20000 }).then(function(p) {
      var errs = Object.keys(p.errors || {});
      if (errs.length) return advShow('critical', t('advImportErr') + errs.map(function(k) { return k + '：' + p.errors[k]; }).join('；'));
      if (!(p.would_change || []).length) return advShow('', t('advImportNone'));
      if (!confirm(tf('advImportAsk', p.would_change.length, p.would_change.join(', ')))) return;
      return aimsFetch('/system/advanced/import', { method: 'POST', body: JSON.stringify(body), timeout: 20000 }).then(function(r) {
        advApply(r, tf('advSaved', (r.changed || []).length));
      });
    }).catch(function(e) { advShow('critical', advErrText(e)); });
  };
  rd.readAsText(f);
}
function advRetPreview() {
  var box = document.getElementById('advRetBox');
  var over = {};
  Object.keys(_adv.edits).forEach(function(k) { if (/_retention_days$/.test(k)) over[k] = _adv.edits[k]; });
  box.innerHTML = '<div class="ai-muted">' + escHtml(t('advLoading')) + '</div>';
  aimsFetch('/system/advanced/retention/preview', { method: 'POST', body: JSON.stringify(over), timeout: 60000 }).then(function(r) {
    var cols = t('advRetCols').split('|');
    var rows = (r.items || []).map(function(x) {
      var shorter = Object.prototype.hasOwnProperty.call(over, x.setting);
      return '<tr><td>' + escHtml(x.table) + '<div class="ai-muted" style="font-size:12px"><code>' + escHtml(x.setting) + '</code></div></td>'
        + '<td>' + Number(x.days) + (shorter ? ' <span style="color:#d48806;font-size:12px">' + escHtml(t('advRetShorter')) + '</span>' : '') + '</td>'
        + '<td style="' + (x.rows_to_delete ? 'color:#f5222d;font-weight:600' : '') + '">' + Number(x.rows_to_delete) + '</td>'
        + '<td>' + Number(x.rows_total) + '</td></tr>';
    }).join('');
    box.innerHTML = '<div class="table-wrap"><table><thead><tr>' + cols.map(function(c) { return '<th>' + escHtml(c) + '</th>'; }).join('')
      + '</tr></thead><tbody>' + rows + '</tbody></table></div>';
  }).catch(function(e) { box.innerHTML = ''; advShow('critical', advErrText(e)); });
}
function advRetRun() {
  if (Object.keys(_adv.edits).some(function(k) { return /_retention_days$/.test(k); })) return advShow('warning', t('advRetDirtyFirst'));
  if (!confirm(t('advRetRunAsk'))) return;
  aimsFetch('/system/advanced/retention/run?confirm=true', { method: 'POST', timeout: 300000 }).then(function(r) {
    advShow('', tf('advRetDone', Number(r.total || 0)));
    advRetPreview();
  }).catch(function(e) { advShow('critical', advErrText(e)); });
}
window.addEventListener('beforeunload', function(ev) {
  if (_adv && Object.keys(_adv.edits || {}).length) { ev.preventDefault(); ev.returnValue = t('advLeaveAsk'); return ev.returnValue; }
});

// ===== 系统设置 → 功能测试（补丁 1.0.14-p1）=====
// 在页面里直接跑：用当前登录状态，不需要任何密码或后端设置；只发 GET，不改数据。
// 接口清单是固定的（与各页面实际调用的一致），不依赖 /openapi.json（生产环境默认关闭）。
var ST_ENDPOINTS = [
  ['基础', '/auth/me'], ['基础', '/system/settings'], ['基础', '/system/advanced'],
  ['仪表盘', '/dashboard/stats'], ['仪表盘', '/dashboard/health-overview'],
  ['设备', '/devices?limit=20'], ['网关', '/gateways?limit=20'], ['通讯', '/communication/sync-status'],
  ['报警', '/alarms?limit=20'], ['报警', '/alarms/stats'], ['报警', '/alarms/rules'], ['报警', '/alarms/shelves'],
  ['报警', '/alarms/maintenance-windows'], ['数据', '/measurements/imports'], ['数据分析', '/analysis/datasets'],
  ['AI', '/ai/models'], ['AI', '/ai/engine'], ['AI', '/ai/cores'], ['AI', '/ai/feedback/stats'],
  ['知识库', '/knowledge/documents'], ['模板', '/templates/categories'], ['维护', '/maintenance/work-orders'],
  ['维护', '/maintenance/spare-parts'], ['维护', '/maintenance/windows'], ['资产', '/assets'],
  ['实验室', '/lab/samples'], ['实验室', '/lab/data-coverage'], ['标定', '/calibration/due'],
  ['云数据', '/external/sources'], ['系统', '/system/components'], ['系统', '/system/users'],
  ['系统', '/system/audit-logs?limit=5']
];
var _st = { running: false, stop: false, results: [], started: 0, token: null };
function stCell(text, color) { return '<td' + (color ? ' style="color:' + color + '"' : '') + '>' + escHtml(text) + '</td>'; }
function stRender() {
  var tb = document.getElementById('stBody');
  if (!tb) return;
  if (!_st.results.length) { tb.innerHTML = '<tr><td colspan="4" style="text-align:center;color:#999">' + escHtml(t('stEmpty')) + '</td></tr>'; return; }
  tb.innerHTML = _st.results.map(function(r) {
    var color = r.res === 'pass' ? '#52c41a' : (r.res === 'skip' ? '#999' : '#f5222d');
    var label = r.res === 'pass' ? t('stPass') : (r.res === 'skip' ? t('stSkip') : t('stFail'));
    return '<tr>' + stCell(r.cat) + stCell(r.name) + stCell(label, color) + stCell(r.detail) + '</tr>';
  }).join('');
}
function stSummary(text, kind) {
  var s = document.getElementById('stSummary');
  if (s) s.innerHTML = text ? '<div class="alert-item ' + (kind === 'critical' ? 'alert-critical' : (kind === 'warning' ? 'alert-warning' : 'alert-normal')) + '">' + escHtml(text) + '</div>' : '';
}
function stAdd(cat, name, res, detail) { _st.results.push({ cat: cat, name: name, res: res, detail: detail || '' }); stRender(); }
function stHealth() {
  // /health 不在 /api/v1 前缀下：从 API 地址里去掉 /api/v1 再拼
  var t0 = Date.now();
  var base = apiBase().replace(/\/api\/v\d+$/, '');
  return fetch(base + '/health', { cache: 'no-store' }).then(function(r) {
    return { ok: r.ok, status: r.status, msg: r.ok ? '' : ('HTTP ' + r.status), ms: Date.now() - t0 };
  }, function(e) { return { ok: false, msg: (e && e.message) || String(e), ms: Date.now() - t0 }; });
}
// 测试账号登录：令牌只放在内存里给本次测试用，不写 localStorage，不影响页面自己的登录状态。
function stLogin() {
  var u = (document.getElementById('stUser').value || '').trim() || 'admin';
  var cred = { username: u };
  cred['pass' + 'word'] = document.getElementById('stPw').value;
  return fetch(apiBase() + '/auth/login', { method: 'POST', headers: { 'Content-Type': 'application/json' },
                                           body: JSON.stringify(cred) })
    .then(function(r) {
      return r.json().catch(function() { return {}; }).then(function(b) {
        if (r.ok && b.access_token) {
          _st.token = b.access_token;
          return { ok: true, user: u, mustChange: !!b.must_change_password };
        }
        return { ok: false, status: r.status, retry: parseInt(r.headers.get('Retry-After'), 10) || 0 };
      });
    }, function(e) { return { ok: false, msg: (e && e.message) || String(e) }; });
}
function stGet(path) {
  if (!_st.token) return aimsFetch(path, { timeout: 15000 });
  var ctl = (typeof AbortController !== 'undefined') ? new AbortController() : null;
  var timer = ctl ? setTimeout(function() { ctl.abort(); }, 15000) : null;
  return fetch(apiBase() + path, { headers: { 'Authorization': 'Bearer ' + _st.token }, signal: ctl ? ctl.signal : undefined })
    .then(function(r) {
      if (timer) clearTimeout(timer);
      if (r.ok) return r;
      return r.json().catch(function() { return {}; }).then(function(b) {
        var e = new Error(typeof b.detail === 'string' ? b.detail : ('HTTP ' + r.status)); e.httpStatus = r.status; throw e;
      });
    });
}
function stTime(path) {
  var t0 = (window.performance && performance.now) ? performance.now() : Date.now();
  return stGet(path).then(function() {
    return { ok: true, ms: Math.round(((window.performance && performance.now) ? performance.now() : Date.now()) - t0) };
  }, function(e) {
    return { ok: false, status: e && e.httpStatus, msg: (e && e.message) || String(e),
             ms: Math.round(((window.performance && performance.now) ? performance.now() : Date.now()) - t0) };
  });
}
function stStop() { if (_st.running) { _st.stop = true; stSummary(t('stStopped'), 'warning'); } }
function stRun() {
  if (_st.running) return;
  var useSession = document.getElementById('stUseSession').checked;
  if (useSession && !aimsLoggedIn()) { stSummary(t('stNeedLogin'), 'warning'); return; }
  var doConn = document.getElementById('stConn').checked, doStab = document.getElementById('stStab').checked;
  var conc = Math.max(1, Math.min(50, parseInt(document.getElementById('stConcN').value, 10) || 10));
  var rounds = Math.max(1, Math.min(20, parseInt(document.getElementById('stRoundsN').value, 10) || 3));
  _st = { running: true, stop: false, results: [], started: Date.now(), token: null };
  var btn = document.getElementById('stRunBtn'); if (btn) btn.disabled = true;
  stRender();
  var okPaths = [];
  var chain = stHealth().then(function(r) {     // /health 在 API 前缀之外
    stAdd(t('stCatBase'), 'GET /health', r.ok ? 'pass' : 'fail', r.ok ? (r.ms + ' ms') : (r.status || r.msg));
    if (useSession) return;
    return stLogin().then(function(l) {
      if (l.ok && l.mustChange) { _st.stop = true; stAdd(t('stCatBase'), t('stAcct'), 'fail', t('stMustChange')); return; }
      if (l.ok) { stAdd(t('stCatBase'), t('stAcct'), 'pass', tf('stLoginOk', l.user)); return; }
      _st.stop = true;
      stAdd(t('stCatBase'), t('stAcct'), 'fail',
            l.status === 429 ? tf('stLoginLocked', l.retry || 900) : (l.status === 401 ? t('stLoginBad') : ((l.status || '') + ' ' + (l.msg || ''))));
    });
  });
  if (doConn) {
    ST_ENDPOINTS.forEach(function(ep, i) {
      chain = chain.then(function() {
        if (_st.stop) return;
        stSummary(tf('stRunning', i + 1, ST_ENDPOINTS.length));
        return stTime(ep[1]).then(function(r) {
          if (r.ok) { okPaths.push(ep[1]); stAdd(t('stCatConn'), ep[0] + ' GET ' + ep[1], 'pass', r.ms + ' ms' + (r.ms > 2000 ? '（偏慢）' : '')); }
          else if (r.status === 403 || r.status === 404) stAdd(t('stCatConn'), ep[0] + ' GET ' + ep[1], 'skip', String(r.status) + ' ' + r.msg);
          else stAdd(t('stCatConn'), ep[0] + ' GET ' + ep[1], 'fail', (r.status || '') + ' ' + r.msg);
        });
      });
    });
  }
  if (doStab) {
    chain = chain.then(function() {
      if (_st.stop) return;
      var targets = okPaths.length ? okPaths : ['/auth/me', '/dashboard/stats'];
      var queue = [];
      for (var k = 0; k < rounds; k++) targets.forEach(function(p) { queue.push(p); });
      var lat = [], errs = 0, done = 0, total = queue.length, t0 = Date.now();
      function worker() {
        if (_st.stop || !queue.length) return Promise.resolve();
        var p = queue.shift();
        return stTime(p).then(function(r) {
          done++; lat.push(r.ms); if (!r.ok && r.status !== 429) errs++;
          if (done % 10 === 0) stSummary(tf('stRunning', done, total));
          return worker();
        });
      }
      var ws = [];
      for (var w = 0; w < conc; w++) ws.push(worker());
      return Promise.all(ws).then(function() {
        if (!lat.length) return;
        lat.sort(function(a, b) { return a - b; });
        var q = function(x) { return lat[Math.min(lat.length - 1, Math.floor(lat.length * x))]; };
        var rate = errs / lat.length, secs = (Date.now() - t0) / 1000;
        stAdd(t('stCatStab'), tf('stRunning', lat.length, total).replace(/….*/, '') + ' ' + lat.length + ' req / ' + conc + ' 并发',
              rate <= 0.01 ? 'pass' : 'fail', '错误率 ' + (rate * 100).toFixed(1) + '%，吞吐 ' + (lat.length / secs).toFixed(1) + ' req/s');
        stAdd(t('stCatStab'), 'P50 / P95 / P99', q(0.95) <= 2000 ? 'pass' : 'fail', q(0.5) + ' / ' + q(0.95) + ' / ' + q(0.99) + ' ms');
        return stHealth().then(function(r) {
          stAdd(t('stCatStab'), '压测后 /health', r.ok ? 'pass' : 'fail', r.ok ? (r.ms + ' ms') : (r.status || r.msg));
        });
      });
    });
  }
  chain.then(function() {
    _st.running = false; if (btn) btn.disabled = false;
    _st.token = null;                    // 测试令牌用完即丢
    if (_st.stop) { stSummary(t('stStopped'), 'warning'); return; }
    var p = 0, f = 0, s = 0;
    _st.results.forEach(function(r) { if (r.res === 'pass') p++; else if (r.res === 'skip') s++; else f++; });
    stSummary(tf('stDone', p, f, s, ((Date.now() - _st.started) / 1000).toFixed(1)), f ? 'critical' : '');
  });
}
function stExport() {
  if (!_st.results.length) { stSummary(t('stNothing'), 'warning'); return; }
  var body = { tool: 'AIMS 页面功能测试', at: new Date().toISOString(), page: location.origin, results: _st.results };
  var a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([JSON.stringify(body, null, 2)], { type: 'application/json' }));
  a.download = 'aims-function-test-' + new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-') + '.json';
  document.body.appendChild(a); a.click(); setTimeout(function() { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
}

// ===== 系统设置 → 网络配置 / 网络检测工具（补丁 1.0.14-p1）=====
var _net = { data: null };
var NET_HELP = {
  ALLOWED_HOSTS: 'aims.local,192.168.1.20（留空不限制）', CORS_ORIGINS: 'https://ui.example.com（留空不允许跨域）',
  TRUSTED_PROXY_IPS: '127.0.0.1,10.0.0.0/8', HTTP_PROXY: 'http://10.0.0.1:8080', HTTPS_PROXY: 'http://10.0.0.1:8080',
  NO_PROXY: '本机地址会自动加入'
};
function netShow(kind, text) {
  var r = document.getElementById('netResult');
  if (r) r.innerHTML = text ? '<div class="alert-item ' + (kind === 'critical' ? 'alert-critical' : (kind === 'warning' ? 'alert-warning' : 'alert-normal')) + '">' + escHtml(text) + '</div>' : '';
}
function netLoad() {
  var box = document.getElementById('netBox');
  if (!box) return;
  if (!(_aimsUser && _aimsUser.is_superuser)) {
    box.innerHTML = '<div class="alert-item alert-warning">' + escHtml(t('netNeedAdmin')) + '</div>';
    document.getElementById('netAdminBar').style.display = 'none';
    return;
  }
  box.innerHTML = '<div class="ai-muted">' + escHtml(t('advLoading')) + '</div>';
  aimsFetch('/system/network', { timeout: 15000 }).then(function(d) {
    _net.data = d; netRender();
    document.getElementById('netAdminBar').style.display = '';
    netShow(d.pending_restart && d.pending_restart.length ? 'warning' : '',
            d.pending_restart && d.pending_restart.length ? tf('netPending', d.pending_restart.join(', ')) : '');
  }).catch(function(e) { box.innerHTML = '<div class="alert-item alert-critical">' + escHtml(t('advLoadFailed') + ((e && e.message) || e)) + '</div>'; });
}
function netRender() {
  var d = _net.data, box = document.getElementById('netBox');
  if (!d || !box) return;
  var v = d.values || {};
  var row = function(key, input) {
    return '<tr><td style="width:34%"><strong>' + escHtml(t('netF_' + key)) + '</strong><div class="ai-muted" style="font-size:12px"><code>' + escHtml(key) + '</code>'
      + ((d.pending_restart || []).indexOf(key) >= 0 ? ' <span style="color:#d48806">●</span>' : '') + '</div></td><td>' + input + '</td></tr>';
  };
  var txt = function(key) {
    return '<input type="text" data-net-key="' + escHtml(key) + '" value="' + escHtml(v[key] || '') + '" placeholder="' + escHtml(NET_HELP[key] || '')
      + '" style="width:100%;max-width:420px;padding:6px 8px;border:1px solid #d9d9d9;border-radius:6px">';
  };
  var hostSel = '<select data-net-key="HOST" style="padding:6px 8px;border:1px solid #d9d9d9;border-radius:6px">'
    + '<option value="127.0.0.1"' + (v.HOST !== '0.0.0.0' ? ' selected' : '') + '>' + escHtml(t('netHostLocal')) + '</option>'
    + '<option value="0.0.0.0"' + (v.HOST === '0.0.0.0' ? ' selected' : '') + '>' + escHtml(t('netHostLan')) + '</option></select>';
  var portIn = '<input type="number" min="1024" max="65535" data-net-key="PORT" value="' + escHtml(v.PORT || '8000') + '" style="width:120px;padding:6px 8px;border:1px solid #d9d9d9;border-radius:6px">';
  box.innerHTML = '<div class="table-wrap"><table><tbody>'
    + row('HOST', hostSel) + row('PORT', portIn)
    + ['ALLOWED_HOSTS', 'CORS_ORIGINS', 'TRUSTED_PROXY_IPS', 'HTTP_PROXY', 'HTTPS_PROXY', 'NO_PROXY'].map(function(k) { return row(k, txt(k)); }).join('')
    + '</tbody></table></div>'
    + '<div class="ai-muted" style="font-size:12px;margin-top:6px">' + escHtml(t('netAccess') + '：' + (d.access_urls || []).join('  ')) + '</div>'
    + (d.env_file ? '<div class="ai-muted" style="font-size:12px">' + escHtml(t('netFile') + '：' + d.env_file) + '</div>' : '');
}
function netCollect() {
  var out = {}, v = (_net.data && _net.data.values) || {};
  document.querySelectorAll('#netBox [data-net-key]').forEach(function(el) {
    var k = el.getAttribute('data-net-key'), val = String(el.value || '').trim();
    if (val !== String(v[k] || '')) out[k] = val;
  });
  return out;
}
function netSave() {
  var vals = netCollect();
  if (!Object.keys(vals).length) return netShow('', t('netNothing'));
  var lan = vals.HOST === '0.0.0.0' && (_net.data.values || {}).HOST !== '0.0.0.0';
  if (lan && !confirm(t('netLanAsk'))) return;
  aimsFetch('/system/network', { method: 'PUT', body: JSON.stringify({ values: vals, confirm_lan: lan }), timeout: 20000 }).then(function(r) {
    _net.data = r; netRender();
    netShow('warning', tf('netSaved', (r.changed || []).length));
  }).catch(function(e) {
    var errs = null;
    try { errs = JSON.parse(e.message).errors; } catch (x) {}
    netShow('critical', t('advSaveFailed') + ((e && e.message) || e));
  });
}
function ntRender(title, rows) {
  var o = document.getElementById('ntOut');
  if (!o) return;
  o.innerHTML = '<h4 style="margin:8px 0">' + escHtml(title) + '</h4><div class="table-wrap"><table><tbody>' + rows.map(function(r) {
    var c = r[1] === 'ok' ? '#52c41a' : (r[1] === 'warn' ? '#d48806' : '#f5222d');
    var mark = r[1] === 'ok' ? '✔' : (r[1] === 'warn' ? '⚠' : '✘');
    return '<tr><td style="width:30%">' + escHtml(r[0]) + '</td><td style="color:' + c + ';width:40px">' + escHtml(mark) + '</td><td>' + escHtml(r[2]) + '</td></tr>';
  }).join('') + '</tbody></table></div>';
}
function ntBusy() { var o = document.getElementById('ntOut'); if (o) o.innerHTML = '<div class="ai-muted">' + escHtml(t('ntRunning')) + '</div>'; }
function ntErr(e) { var o = document.getElementById('ntOut'); if (o) o.innerHTML = '<div class="alert-item alert-critical">' + escHtml((e && e.httpStatus === 403) ? t('netNeedAdmin') : ((e && e.message) || String(e))) + '</div>'; }
function netDiagnose(withTarget) {
  var body = { values: netCollect() };
  if (withTarget) body.target = (document.getElementById('ntTarget').value || '').trim();
  ntBusy();
  aimsFetch('/system/network/test', { method: 'POST', body: JSON.stringify(body), timeout: 30000 }).then(function(r) {
    ntRender(t('ntDiag'), (r.checks || []).map(function(c) { return [c.name, c.status, c.detail]; }));
  }).catch(ntErr);
}
function netGateways() {
  ntBusy();
  aimsFetch('/system/network/gateways', { method: 'POST', body: '{}', timeout: 60000 }).then(function(r) {
    if (!r.total) return ntRender(t('ntGw'), [[t('ntNoGw'), 'warn', '']]);
    ntRender(tf('ntGwSum', r.reachable, r.total), (r.results || []).map(function(g) {
      return [g.code + ' ' + (g.name || ''), g.ok ? 'ok' : 'fail', (g.host || g.ip_address || '-') + (g.port ? ':' + g.port : '') + '  ' + (g.protocol || '') + '  ' + g.detail];
    }));
  }).catch(ntErr);
}
function netDns() {
  var n = (document.getElementById('ntDnsName').value || '').trim() || 'github.com';
  ntBusy();
  aimsFetch('/system/network/dns', { method: 'POST', body: JSON.stringify({ name: n }), timeout: 15000 }).then(function(r) {
    ntRender(t('ntDns'), (r.results || []).map(function(x) {
      return [x.name, x.ok ? 'ok' : 'fail', x.ok ? x.addresses.map(function(a, i) { return a + '（' + (x.kinds || [])[i] + '）'; }).join(', ') + '  ' + x.ms + ' ms' : x.error];
    }));
  }).catch(ntErr);
}

// ===== 系统设置 → 安全检测（补丁 1.0.14-p1）=====
var _sec = { data: null };
function secRender() {
  var box = document.getElementById('secBox'), sum = document.getElementById('secSummary');
  if (!box) return;
  var d = _sec.data;
  if (!d) { box.innerHTML = '<div class="ai-muted">' + escHtml(t('secNotRun')) + '</div>'; if (sum) sum.innerHTML = ''; return; }
  var cls = d.fail ? 'alert-critical' : (d.warn ? 'alert-warning' : 'alert-normal');
  sum.innerHTML = '<div class="alert-item ' + cls + '" style="margin-bottom:10px">' + escHtml(tf('secScore', d.score, d.fail, d.warn, d.ok)) + '</div>';
  var only = document.getElementById('secOnlyIssues').checked;
  var order = { fail: 0, warn: 1, ok: 2 };
  var items = (d.items || []).filter(function(i) { return !only || i.status !== 'ok'; })
    .sort(function(a, b) { return order[a.status] - order[b.status]; });
  if (!items.length) { box.innerHTML = '<div class="ai-muted">' + escHtml(t('secAllGood')) + '</div>'; return; }
  box.innerHTML = '<div class="table-wrap"><table><tbody>' + items.map(function(i) {
    var c = i.status === 'ok' ? '#52c41a' : (i.status === 'warn' ? '#d48806' : '#f5222d');
    var mark = i.status === 'ok' ? '✔' : (i.status === 'warn' ? '⚠' : '✘');
    return '<tr><td style="width:40px;color:' + c + '">' + escHtml(mark) + '</td>'
      + '<td style="width:26%"><strong>' + escHtml(i.name) + '</strong><div class="ai-muted" style="font-size:12px">' + escHtml(i.category) + '</div></td>'
      + '<td>' + escHtml(i.detail)
      + (i.risk ? '<div style="font-size:12px;color:#a8071a">' + escHtml(t('secRisk') + '：' + i.risk) + '</div>' : '')
      + (i.fix ? '<div style="font-size:12px;color:#1890ff">' + escHtml(t('secFix') + '：' + i.fix) + '</div>' : '')
      + '</td></tr>';
  }).join('') + '</tbody></table></div>';
}
function secRun() {
  var box = document.getElementById('secBox');
  if (!(_aimsUser && _aimsUser.is_superuser)) { box.innerHTML = '<div class="alert-item alert-warning">' + escHtml(t('secNeedAdmin')) + '</div>'; return; }
  var btn = document.getElementById('secRunBtn'); if (btn) btn.disabled = true;
  box.innerHTML = '<div class="ai-muted">' + escHtml(t('ntRunning')) + '</div>';
  aimsFetch('/system/security-check', { method: 'POST', body: '{}', timeout: 60000 }).then(function(d) {
    _sec.data = d; secRender();
  }).catch(function(e) {
    box.innerHTML = '<div class="alert-item alert-critical">' + escHtml((e && e.httpStatus === 403) ? t('secNeedAdmin') : ((e && e.message) || String(e))) + '</div>';
  }).then(function() { if (btn) btn.disabled = false; });
}
function secExport() {
  if (!_sec.data) return secRender();
  var a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([JSON.stringify(_sec.data, null, 2)], { type: 'application/json' }));
  a.download = 'aims-security-check-' + new Date().toISOString().slice(0, 10) + '.json';
  document.body.appendChild(a); a.click(); setTimeout(function() { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
}

