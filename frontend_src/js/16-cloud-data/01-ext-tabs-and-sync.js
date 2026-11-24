// ===== 云数据 Cloud Data (外部数据源: 网页抓取 / 刷新 / 连续性) — 同步结果直接进入「数据管理」 =====
function switchExtTab(tab, btn) {
  document.querySelectorAll('#page-ext .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-ext .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('ext-' + tab).classList.add('active');
  if (tab === 'db') loadExtDatabases();
  if (tab === 'gap') { extFillDeviceSelect(); loadExtGaps(); }
}
var EXT_ST = {ok:'tg', untested:'to', login_failed:'tr', error:'tr', success:'tg', running:'tw', failed:'tr', never_run:'to'};
function extTag(st) { return '<span class="tag ' + (EXT_ST[st] || 'to') + '">' + escHtml(st) + '</span>'; }
function extFmt(t) { return t ? escHtml(String(t).replace('T', ' ').slice(0, 19)) : '-'; }
var extSources = [];
function extOnEnter() { loadExtSources(); }

function loadExtSources() {
  var tbody = document.getElementById('extSrcBody');
  aimsFetch('/external/sources?limit=100').then(function(rows) {
    extSources = rows || [];
    tbody.innerHTML = extSources.map(function(r) {
      return '<tr><td>' + escHtml(r.id) + '</td><td>' + escHtml(r.name) + '</td><td>' + escHtml(r.login_url) + '</td><td>' + escHtml(r.username)
        + '</td><td>' + extTag(r.status) + (r.last_error ? '<div class="ai-muted" style="max-width:280px">' + escHtml(r.last_error).slice(0, 160) + '</div>' : '')
        + '</td><td>' + extFmt(r.last_login_at) + '</td><td>'
        + '<button class="btn btn-gray" onclick="extTestLogin(' + Number(r.id) + ',this)">' + L('Test Login', '测试登录') + '</button> '
        + '<button class="btn btn-danger" onclick="extDelete(\'/external/sources/' + escHtml(r.id) + '\',loadExtSources)">' + L('Delete', '删除') + '</button></td></tr>';
    }).join('') || '<tr><td colspan="7" style="text-align:center;color:#999">' + L('No data sources configured yet', '尚未配置数据源') + '</td></tr>';
    var sel = document.getElementById('extDbSrc');
    if (sel) sel.innerHTML = extSources.map(function(r) { return '<option value="' + escHtml(r.id) + '">' + escHtml(r.name) + '</option>'; }).join('');
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="7" style="color:#f5222d">' + t('backendUnreachable') + escHtml(e.message) + '</td></tr>';
  });
}

function extCreateSource() {
  var g = function(id) { return document.getElementById(id).value.trim(); };
  var msg = document.getElementById('extSrcMsg');
  if (!g('extSrcName') || !g('extSrcLogin') || !g('extSrcUser') || !document.getElementById('extSrcPass').value) {
    msg.textContent = L('Name, login page, account and password are required', '名称、登录页、账号、密码必填'); return;
  }
  aimsFetch('/external/sources', {method: 'POST', body: JSON.stringify({
    name: g('extSrcName'), base_url: g('extSrcBase') || g('extSrcLogin'), login_url: g('extSrcLogin'),
    username: g('extSrcUser'), password: document.getElementById('extSrcPass').value,
    username_selector: g('extSrcUsel'), password_selector: g('extSrcPsel'), submit_selector: g('extSrcSsel'),
    login_success_selector: g('extSrcOk') || null
  })}).then(function() {
    msg.textContent = L('Saved', '已保存'); document.getElementById('extSrcPass').value = ''; loadExtSources();
  }).catch(function(e) { msg.textContent = L('Save failed: ', '保存失败：') + e.message; });
}

function extTestLogin(id, btn) {
  btn.disabled = true; btn.textContent = L('Signing in…', '登录中…');
  aimsFetch('/external/sources/' + id + '/test-login', {method: 'POST', timeout: 90000})
    .then(function(r) { alert(r.message || L('Login successful', '登录成功')); })
    .catch(function(e) { alert(L('Login failed: ', '登录失败：') + e.message); })
    .then(function() { loadExtSources(); });
}

function extDelete(path, done) {
  if (!confirm(L('Delete this item? Linked database configurations are deleted too (already-imported measurements are kept).', '确定删除？关联的数据库配置也会一并删除（已导入的测量数据不受影响）。'))) return;
  aimsFetch(path, {method: 'DELETE'}).then(function() { done(); }).catch(function(e) { alert(L('Delete failed: ', '删除失败：') + e.message); });
}

function extCreateDatabase() {
  var g = function(id) { var v = document.getElementById(id).value.trim(); return v || null; };
  var msg = document.getElementById('extDbMsg');
  var steps = null;
  if (g('extDbSteps')) {
    try { steps = JSON.parse(g('extDbSteps')); } catch (e) { msg.textContent = L('Pre-download steps are not valid JSON', '下载前步骤不是合法 JSON'); return; }
  }
  var src = document.getElementById('extDbSrc').value;
  if (!src || !g('extDbName') || !g('extDbUrl')) { msg.textContent = L('Create a data source first, then fill in the name and data page URL', '请先建数据源，并填写名称和数据页地址'); return; }
  var interval = g('extDbInt') ? parseInt(g('extDbInt'), 10) : null;
  aimsFetch('/external/databases', {method: 'POST', body: JSON.stringify({
    source_id: parseInt(src, 10), name: g('extDbName'), list_url: g('extDbUrl'), download_selector: g('extDbDl') || 'text=下载',
    pre_download_steps: steps, data_format: document.getElementById('extDbFmt').value,
    device_code_column: g('extDbDevCol'), default_device_code: g('extDbDevDef'),
    component_column: g('extDbCompCol'), default_component_name: g('extDbCompDef'),
    time_column: g('extDbTimeCol'), value_column: g('extDbValCol'),
    expected_interval_minutes: parseInt(document.getElementById('extDbExp').value, 10) || 60,
    auto_refresh_enabled: !!interval, refresh_interval_minutes: interval
  })}).then(function() { msg.textContent = L('Saved', '已保存'); loadExtDatabases(); })
    .catch(function(e) { msg.textContent = L('Save failed: ', '保存失败：') + e.message; });
}

function loadExtDatabases() {
  var tbody = document.getElementById('extDbBody');
  aimsFetch('/external/databases?limit=200').then(function(rows) {
    return Promise.all((rows || []).map(function(r) {
      return aimsFetch('/external/databases/' + r.id + '/health').catch(function() { return null; })
        .then(function(h) { r._h = h; return r; });
    }));
  }).then(function(rows) {
    rows.forEach(function(r) { dmCloudNames[r.id] = r.name; });
    tbody.innerHTML = rows.map(function(r) {
      var h = r._h;
      var health = h ? ((h.success_rate_pct != null ? escHtml(h.success_rate_pct) + '%' : '-') + ' / ' + escHtml(h.consecutive_failures)
        + (h.unresolved_gaps ? ' <span class="tag tw">' + escHtml(h.unresolved_gaps) + L(' gaps', ' 个断点') + '</span>' : '')) : '-';
      var auto = r.auto_refresh_enabled && r.refresh_interval_minutes ? L('Every ', '每 ') + escHtml(r.refresh_interval_minutes) + L(' min', ' 分钟') : L('Manual only', '仅手动');
      return '<tr><td>' + escHtml(r.id) + '</td><td>' + escHtml(r.name) + '</td><td>' + extTag(r.last_status)
        + (r.last_error ? '<div class="ai-muted" style="max-width:260px">' + escHtml(r.last_error).slice(0, 140) + '</div>' : '')
        + '</td><td>' + extFmt(r.last_synced_at) + '</td><td>' + escHtml(r.last_rows_imported) + '</td><td>' + auto + '</td><td>' + health
        + '</td><td><button class="btn btn-success" onclick="extRefresh(' + Number(r.id) + ',this)">' + L('Refresh', '刷新') + '</button> '
        + '<button class="btn btn-gray" onclick="extShowLogs(' + Number(r.id) + ')">' + L('Logs', '日志') + '</button> '
        + '<button class="btn btn-gray" onclick="dmOpenHistory({external_database_id:' + Number(r.id) + '})">' + L('View in Data Management', '在数据管理中查看') + '</button> '
        + '<button class="btn btn-danger" onclick="extDelete(\'/external/databases/' + escHtml(r.id) + '\',loadExtDatabases)">' + L('Delete', '删除') + '</button></td></tr>';
    }).join('') || '<tr><td colspan="8" style="text-align:center;color:#999">' + L('No databases configured yet', '尚未配置数据库') + '</td></tr>';
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="8" style="color:#f5222d">' + escHtml(e.message) + '</td></tr>';
  });
}

// 云数据同步（云数据页 与 数据管理·云数据同步 共用）：同步完成后刷新数据管理里的导入记录/历史数据
function cloudSync(id, btn, msgId) {
  var msg = document.getElementById(msgId || 'extRefreshMsg');
  var label = btn.textContent;
  btn.disabled = true; btn.textContent = L('Syncing…', '同步中…');
  msg.textContent = L('Signing in and downloading; slow sites may take up to a minute…', '正在登录并下载，站点较慢时可能需要一分钟左右…');
  aimsFetch('/external/databases/' + id + '/refresh', {method: 'POST', timeout: 180000}).then(function(r) {
    msg.textContent = r.status === 'success'
      ? tf('cloudSyncDone', r.rows_downloaded, r.rows_imported, r.gaps_found,
          r.error_message ? (currentLang === 'zh' ? '（' + r.error_message + '）' : ' (' + r.error_message + ')') : '')
      : tf('cloudSyncFailed', r.error_message || t('unknownError'));
  }).catch(function(e) { msg.textContent = L('Request failed: ', '请求失败：') + e.message; })
    .then(function() {
      btn.disabled = false; btn.textContent = label;
      loadExtDatabases();
      if (document.getElementById('page-data').classList.contains('active')) { dmLoadCloud(); dmLoadImports(); }
    });
}
