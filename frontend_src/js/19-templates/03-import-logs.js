function tplShowCreateDone(){ /* 新建后列表自动刷新即可 */ }

// ---------- 导入（先预览后确认，12.5 第四/五步） ----------
function tplImportPreview(input) {
  var files = Array.prototype.slice.call(input.files || []);
  if (!files.length) return;
  var box = document.getElementById('tplPreview');
  box.innerHTML = '<div style="color:#1890ff">' + L('Parsing (', '解析中（共 ') + files.length + L(' files; automatic security checks: ZIP path traversal / size / JSON structure / version compatibility)…', ' 个文件，自动安全检查：ZIP 路径穿越 / 体积 / JSON 结构 / 版本兼容）…') + '</div>';
  var fd = new FormData();
  files.forEach(function(f){ fd.append('files', f); });
  var token = aimsTokens().access;
  var opts = { method: 'POST', body: fd };
  if (token) opts.headers = { 'Authorization': 'Bearer ' + token };
  fetch(apiBase() + '/templates/import?confirm=false', opts)
    .then(function(r){ return r.json().catch(function(){return {};}); })
    .then(function(data){
      if (!data.results) { box.innerHTML = '<div style="color:#f5222d">' + L('Preview failed (HTTP ', '预览失败（HTTP ') + r.status + L('): please sign in first.', '）：请先登录。') + '</div>'; return; }
      tplRenderPreview(data, files);
    })
    .catch(function(e){ box.innerHTML = '<div style="color:#f5222d">' + L('Preview failed: ', '预览失败：') + escHtml(e.message) + '</div>'; });
  input.value = '';
}

function tplRenderPreview(data, files) {
  var box = document.getElementById('tplPreview');
  var anyFail = data.results.some(function(r){ return !r.ok; });
  var html = '<div style="padding:12px;background:' + (anyFail ? '#fff2f0' : '#f6ffed') + ';border-radius:8px;margin-bottom:12px">' +
    L('Parsed: ', '解析完成：') + data.ok_count + ' / ' + data.total + L(' templates can be imported.', ' 个模板可导入。') +
    (data.ok_count && !anyFail ? L(' Click the button below to import once everything looks right.', ' 确认无误后点击下方按钮正式导入。') : '') + '</div>';
  data.results.forEach(function(r){
    if (!r.ok) {
      html += '<div style="padding:10px;border:1px solid #ffa39e;background:#fff;border-radius:6px;margin-bottom:8px">' +
        '<b>' + tplEsc(r.filename) + '</b> <span style="color:#f5222d">✘ ' + L('Import failed', '导入失败') + '</span>' +
        '<div style="font-size:12px;color:#cf1322;margin-top:4px">' + L('Reason: ', '原因：') + tplEsc(r.error || L('unknown', '未知')) + '</div></div>';
      return;
    }
    var m = r.manifest || {};
    var conflicts = (r.conflicts || []).map(function(c){ return '<li>' + tplEsc(c.detail) + '</li>'; }).join('');
    var missing = (r.missing_dependencies || []).join(', ');
    html += '<div style="padding:10px;border:1px solid #d9d9d9;background:#fff;border-radius:6px;margin-bottom:8px">' +
      '<b>' + tplEsc(r.filename) + '</b> ✔ ' + L('Structure check passed', '结构检查通过') +
      '<div style="font-size:12px;color:#555;margin:6px 0">' + L('Name: ', '名称：') + tplEsc(m.name) + L(' · Category: ', ' · 分类：') + tplCatLabel(m.category) +
      L(' · Package version: ', ' · 包版本：') + tplEsc(m.version) + L(' · Min compatible: ', ' · 最低兼容：') + tplEsc(m.min_aims_version) + L(' · Author: ', ' · 作者：') + tplEsc(m.author || '-') + '</div>' +
      '<div style="font-size:12px;color:#555">' + L('Contents: ', '内容：') + JSON.stringify(r.summary || {}) + '</div>' +
      (conflicts ? '<div style="font-size:12px;color:#fa8c16;margin-top:4px">' + L('Version conflicts:', '版本冲突：') + '<ul style="margin:4px 0">' + conflicts + '</ul></div>' : '') +
      (missing ? '<div style="font-size:12px;color:#fa8c16">' + L('Missing dependencies: ', '缺失依赖：') + tplEsc(missing) + '</div>' : '') +
      (r.scripts && r.scripts.count ? '<div style="font-size:12px;color:#999">' + L('Script files: ', '脚本文件 ') + r.scripts.count + L(' (disabled by default; there is no way to execute them in the system).', ' 个：默认禁用，系统内无执行入口。') + '</div>' : '') +
      '<div style="font-size:11px;color:#aaa">SHA-256：' + tplEsc(r.sha256 || '') + '</div></div>';
  });
  if (data.ok_count > 0) {
    html += '<button class="btn btn-primary" id="tplConfirmBtn" onclick="tplImportConfirm()">' + L('Confirm Import (', '确认导入（') + data.ok_count + L(')', ' 个）') + '</button>';
    tplState.lastPreview = files;
  }
  box.innerHTML = html;
}

function tplImportConfirm() {
  var files = tplState.lastPreview || [];
  if (!files.length) return;
  var fd = new FormData();
  files.forEach(function(f){ fd.append('files', f); });
  var token = aimsTokens().access;
  var opts = { method: 'POST', body: fd };
  if (token) opts.headers = { 'Authorization': 'Bearer ' + token };
  document.getElementById('tplConfirmBtn').disabled = true;
  fetch(apiBase() + '/templates/import?confirm=true', opts)
    .then(function(r){ return r.json().catch(function(){return {};}); })
    .then(function(data){
      var ok = (data.results || []).filter(function(r){ return r.ok; }).length;
      var fail = (data.results || []).length - ok;
      document.getElementById('tplPreview').innerHTML =
        '<div style="padding:12px;background:' + (fail ? '#fff7e6' : '#f6ffed') + ';border-radius:8px">' + L('Import finished: ', '导入完成：成功 ') + ok + L(' succeeded', ' 个') +
        (fail ? L(', ', '，失败 ') + fail + L(' failed (see the import log below for reasons)', ' 个（失败原因见下方导入记录）') : '') + L('. Templates are now under “Imported Templates” and ready to use.', '。模板已进入「已导入模板」分类，可立即使用。') + '</div>';
      tplLoad();
    })
    .catch(function(e){ alert(L('Import failed: ', '导入失败：') + e.message); document.getElementById('tplConfirmBtn').disabled = false; });
}

function tplLoadLogs() {
  aimsFetch('/templates/import/logs').then(function(rows){
    var box = document.getElementById('tplLogList');
    if (!rows.length) { box.innerHTML = '<div style="color:#999">' + L('No import records yet.', '还没有导入记录。') + '</div>'; return; }
    box.innerHTML = '<table style="width:100%;font-size:12px;border-collapse:collapse">' +
      '<tr style="color:#999"><th style="text-align:left;padding:4px">' + L('Time', '时间') + '</th><th style="text-align:left">' + L('File', '文件') + '</th><th style="text-align:left">' + L('Template', '模板') + '</th><th style="text-align:left">' + L('Status', '状态') + '</th><th style="text-align:left">' + L('Reason', '原因') + '</th></tr>' +
      rows.map(function(r){
        return '<tr><td style="padding:4px">' + escHtml((r.created_at ? new Date(r.created_at).toLocaleString() : '-')) + '</td>' +
        '<td>' + tplEsc(r.filename) + '</td><td>' + tplEsc(r.template_name || '-') + '</td>' +
        '<td>' + (r.status === 'success' ? '<span style="color:#52c41a">' + L('Success', '成功') + '</span>' : '<span style="color:#f5222d">' + L('Failed', '失败') + '</span>') + '</td>' +
        '<td style="color:#999;max-width:320px;word-break:break-all">' + tplEsc(r.reason || '') + '</td></tr>';
      }).join('') + '</table>';
  }).catch(function(e){ document.getElementById('tplLogList').innerHTML = '<div style="color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message) + '</div>'; });
}

