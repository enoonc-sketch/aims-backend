function tplLoadVersions(id) {
  aimsFetch('/templates/' + id + '/versions').then(function(vs){
    var box = document.getElementById('tplVersions');
    if (!box) return;
    if (!vs.length) { box.innerHTML = '<div style="color:#999;font-size:12px">' + L('No version history', '无版本记录') + '</div>'; return; }
    box.innerHTML = '<table style="width:100%;font-size:12px;border-collapse:collapse">' +
      '<tr style="color:#999"><th style="text-align:left;padding:4px">' + L('Version', '版本') + '</th><th style="text-align:left">' + L('Notes', '说明') + '</th><th style="text-align:left">' + L('Time', '时间') + '</th><th></th></tr>' +
      vs.map(function(v){
        return '<tr><td style="padding:4px">v' + escHtml(v.version) + '</td><td>' + tplEsc(v.changelog || '—') + '</td>' +
        '<td>' + escHtml((v.created_at ? new Date(v.created_at).toLocaleString() : '-')) + '</td>' +
        '<td><button class="btn btn-link" style="padding:2px 6px" onclick="tplRestore(' + Number(id) + ',' + Number(v.version) + ')">' + L('Roll back to this version', '回退到此版') + '</button></td></tr>';
      }).join('') + '</table>';
  }).catch(function(e){ if (document.getElementById('tplVersions')) document.getElementById('tplVersions').textContent = L('Load failed: ', '加载失败：') + e.message; });
}

function tplRestore(id, version) {
  if (!confirm(L('Roll back to v', '回退到 v') + version + L('? A new version will be created (history is kept; you can roll back again).', '？将生成一个新版本（历史保留，可再次回退）。'))) return;
  aimsFetch('/templates/' + id + '/versions/' + version + '/restore', {method:'POST'})
    .then(function(){ tplShowDetail(id); tplLoad(); }).catch(function(e){ alert(L('Roll back failed: ', '回退失败：') + e.message); });
}

function tplApply(id) {
  var t = tplState.templates.filter(function(x){ return x.id === id; })[0] || {};
  var deviceHint = '';
  if ((t.category || '').indexOf('报警') === 0 || t.category === 'TAG 点位') {
    deviceHint = L('\n(This template is applied to the target device; leave blank to use the first device in the system.)', '\n（该模板将应用到目标设备；留空则使用系统中第一台设备）');
  }
  if (!confirm(L('Apply template “', '应用模板「') + (t.name || id) + L('”?\nThis creates the corresponding records in your business data (idempotent: existing codes are skipped and nothing is overwritten).', '」？\n将在业务数据中创建对应记录（幂等：已存在的编码会跳过，不会覆盖现有数据）。') + deviceHint)) return;
  aimsFetch('/templates/' + id + '/apply', {method:'POST', body: JSON.stringify({})})
    .then(function(res){
      var created = (res.result || {}).created || {};
      var lines = Object.keys(created).map(function(k){ return k + ': ' + (Array.isArray(created[k]) ? created[k].join(', ') || L('(nothing new, all already exist)', '（无新增，均已存在）') : created[k]); });
      alert(L('Applied successfully:\n', '应用成功：\n') + (lines.join('\n') || L('(no new data)', '（无新增数据）')));
      tplShowDetail(id);
    })
    .catch(function(e){ alert(L('Apply failed: ', '应用失败：') + e.message); });
}

function tplDuplicate(id) {
  aimsFetch('/templates/' + id + '/duplicate', {method:'POST'}).then(function(){ tplLoad(); alert(L('Duplicated into “My Templates”.', '已复制为「我的模板」。')); })
    .catch(function(e){ alert(L('Duplicate failed: ', '复制失败：') + e.message); });
}

function tplToggleFav(id) {
  aimsFetch('/templates/' + id + '/favorite', {method:'POST'}).then(function(){ tplShowDetail(id); tplLoad(); })
    .catch(function(e){ alert(L('Operation failed: ', '操作失败：') + e.message); });
}

function tplDelete(id) {
  if (!confirm(L('Delete this template?\nOnly the template and its version history are deleted; devices / alarms etc. already created from it are not affected.', '删除该模板？\n只删除模板与其版本历史；已应用生成的设备/报警等业务数据不受影响。'))) return;
  aimsFetch('/templates/' + id, {method:'DELETE'}).then(function(){ tplState.currentId = null; document.getElementById('tplDetail').style.display='none'; tplLoad(); })
    .catch(function(e){ alert(L('Delete failed: ', '删除失败：') + e.message); });
}

// 模板导出是二进制（.aimstpl / zip）且需要 Bearer 认证，用 fetch+blob 触发下载
function tplBlobDownload(method, path, body, fallbackName) {
  var token = aimsTokens().access;
  var opts = { method: method };
  if (body) { opts.body = JSON.stringify(body); opts.headers = { 'Content-Type': 'application/json' }; }
  if (token) opts.headers = Object.assign(opts.headers || {}, { 'Authorization': 'Bearer ' + token });
  fetch(apiBase() + path, opts).then(function(r){
    if (!r.ok) {
      if (r.status === 401) { aimsSessionExpired(aimsExpiredMsg()); throw new Error(aimsExpiredMsg()); }
      throw new Error('HTTP ' + r.status);
    }
    var cd = r.headers.get('Content-Disposition') || '';
    var m = cd.match(/filename="?([^";]+)"?/);
    var name = m ? m[1] : fallbackName;
    return r.blob().then(function(b){
      var url = URL.createObjectURL(b);
      var a = document.createElement('a');
      a.href = url; a.download = name;
      document.body.appendChild(a); a.click(); a.remove();
      URL.revokeObjectURL(url);
    });
  }).catch(function(e){ alert(L('Export failed (please sign in first): ', '导出失败（请先登录）：') + e.message); });
}

function tplDownload(id) { tplBlobDownload('GET', '/templates/' + id + '/export', null, 'template.aimstpl'); }

function tplExportAllCustom() {
  if (!confirm(L('Export all “My Templates + Imported Templates” as one ZIP?', '导出全部「我的模板 + 已导入模板」为一个 ZIP？'))) return;
  tplBlobDownload('POST', '/templates/export/batch', {all_custom: true}, 'aims-templates.zip');
}

// ---------- 新建/编辑 ----------
function tplShowCreate() {
  tplState.editingId = null;
  document.getElementById('tplEditorTitle').textContent = L('New Template', '新建模板');
  document.getElementById('tplName').value = '';
  document.getElementById('tplAuthor').value = '';
  document.getElementById('tplTags').value = '';
  document.getElementById('tplDesc').value = '';
  document.getElementById('tplChangelog').value = '';
  document.getElementById('tplContent').value = '{\n  "devices": [\n    {"device_code": "DEV-{n}", "name": "设备 {n}", "protocol": "Modbus TCP",\n     "components": [{"component_name": "主测量值", "unit": "%"}]}\n  ],\n  "count": 1\n}';
  var sel = document.getElementById('tplCategory');
  sel.innerHTML = tplState.categories.map(function(c){ return tplCatOption(c, false); }).join('') || tplCatOption('设备台账', false);
  document.getElementById('tplEditor').style.display = 'block';
}

function tplEdit(id) {
  aimsFetch('/templates/' + id).then(function(t){
    if (t.source === 'system' && !confirm(L('This is a built-in system template: renaming / re-categorising is not allowed, but you can save a new version based on it. Continue?', '这是系统内置模板：不允许改名/改分类，但可以基于它保存新版本。继续？'))) return;
    tplState.editingId = id;
    document.getElementById('tplEditorTitle').textContent = L('Edit template #', '编辑模板 #') + id + L(' (saving creates v', '（保存将生成 v') + (t.current_version + 1) + L(')', '）');
    document.getElementById('tplName').value = t.name;
    var sel = document.getElementById('tplCategory');
    sel.innerHTML = tplState.categories.map(function(c){ return tplCatOption(c, c === t.category); }).join('');
    if (t.source === 'system') sel.setAttribute('disabled','disabled'); else sel.removeAttribute('disabled');
    document.getElementById('tplAuthor').value = t.author || '';
    document.getElementById('tplTags').value = (t.tags || []).join(', ');
    document.getElementById('tplDesc').value = t.description || '';
    document.getElementById('tplContent').value = JSON.stringify(t.content, null, 2);
    document.getElementById('tplChangelog').value = '';
    document.getElementById('tplEditor').style.display = 'block';
  }).catch(function(e){ alert(L('Load failed: ', '加载失败：') + e.message); });
}

function tplHideEditor() { document.getElementById('tplEditor').style.display = 'none'; }

function tplSave() {
  var name = document.getElementById('tplName').value.trim();
  var category = document.getElementById('tplCategory').value;
  var contentRaw = document.getElementById('tplContent').value;
  var content;
  try { content = JSON.parse(contentRaw); }
  catch (e) { alert(L('Template body is not valid JSON: ', '模板正文不是合法 JSON：') + e.message); return; }
  if (!name) { alert(L('Please enter a template name.', '请填写模板名称。')); return; }
  var payload = {
    name: name, category: category,
    description: document.getElementById('tplDesc').value.trim() || null,
    author: document.getElementById('tplAuthor').value.trim() || null,
    tags: document.getElementById('tplTags').value.split(/[,，]/).map(function(x){return x.trim();}).filter(Boolean),
    content: content,
    changelog: document.getElementById('tplChangelog').value.trim() || null
  };
  var call = tplState.editingId
    ? aimsFetch('/templates/' + tplState.editingId, {method:'PUT', body: JSON.stringify(payload)})
    : aimsFetch('/templates', {method:'POST', body: JSON.stringify(payload)});
  call.then(function(){ tplHideEditor(); tplLoad(); if (tplState.editingId) tplShowDetail(tplState.editingId); else tplShowCreateDone(); })
    .catch(function(e){ alert(L('Save failed: ', '保存失败：') + e.message); });
}
