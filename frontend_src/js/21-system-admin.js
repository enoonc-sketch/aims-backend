// ===== System: users / audit / components (阶段 7) =====
function loadSysUsers() {
  var tbody = document.getElementById('sysUserBody');
  if (!tbody) return;
  aimsFetch('/system/users?limit=200').then(function(rows) {
    if (!Array.isArray(rows) || !rows.length) { tbody.innerHTML = '<tr><td colspan="6" style="text-align:center;color:#999">' + L('No users', '无用户') + '</td></tr>'; return; }
    tbody.innerHTML = rows.map(function(u) {
      var self = _aimsUser && u.id === _aimsUser.id;
      return '<tr><td>' + escHtml(u.id) + '</td><td>' + escHtml(u.username) + '</td><td>' + escHtml(u.email || '-') + '</td>'
        + '<td>' + (u.is_active ? '<span class="tag tg">' + L('Enabled', '启用') + '</span>' : '<span class="tag to">' + L('Disabled', '停用') + '</span>') + '</td>'
        + '<td>' + escHtml((u.is_superuser ? L('Yes', '是') : L('No', '否'))) + '</td>'
        + '<td>' + (u.is_active ? '<button class="btn btn-gray" style="padding:2px 8px" onclick="sysToggleUser(' + Number(u.id) + ',false)">' + L('Disable', '停用') + '</button>' : '<button class="btn btn-gray" style="padding:2px 8px" onclick="sysToggleUser(' + Number(u.id) + ',true)">' + L('Enable', '启用') + '</button>')
        + (self ? '' : ' <button class="btn btn-gray" style="padding:2px 8px" onclick="sysDeleteUser(' + Number(u.id) + ',\'' + escHtml(u.username) + '\')">' + L('Delete', '删除') + '</button>') + '</td></tr>';
    }).join('');
  }).catch(function(e) { tbody.innerHTML = '<tr><td colspan="6" style="text-align:center;color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message || e) + '</td></tr>'; });
}
function sysToggleUser(id, active) {
  if (!confirm(active ? L('Enable this user?', '启用该用户？') : L('Disable this user? They will not be able to sign in.', '停用该用户？停用后无法登录。'))) return;
  aimsFetch('/system/users/' + id, {method: 'PATCH', body: JSON.stringify({is_active: active})})
    .then(loadSysUsers).catch(function(e){ alert(L('Operation failed: ', '操作失败：') + (e.message || e)); });
}
function loadSysAudit() {
  var tbody = document.getElementById('sysAuditBody');
  if (!tbody) return;
  // P0（1.0.13）：在管理界面说明审计保留期（system_settings 的
  // audit_log_retention_days，默认 730 天；未配或读不到时按 730 天显示）。
  var note = document.getElementById('sysAuditNote');
  if (note) {
    aimsFetch('/system/settings/audit_log_retention_days').then(function(s) {
      var days = (s && s.value) || '730';
      note.textContent = L('Audit logs are kept for ' + days + ' days (system setting audit_log_retention_days); expired rows are purged by the daily retention job. Audit records cannot be edited or deleted — export only.',
        '审计日志保留 ' + days + ' 天（系统设置 audit_log_retention_days），到期由每日保留任务自动清理；审计记录不可修改、不可删除，只能导出。');
    }).catch(function() {
      note.textContent = L('Audit logs are kept for 730 days by default (system setting audit_log_retention_days). Audit records cannot be edited or deleted — export only.',
        '审计日志默认保留 730 天（系统设置 audit_log_retention_days）；审计记录不可修改、不可删除，只能导出。');
    });
  }
  aimsFetch('/system/audit-logs?limit=100').then(function(r) {
    var rows = Array.isArray(r) ? r : (r.items || []);
    if (!rows.length) { tbody.innerHTML = '<tr><td colspan="5" style="text-align:center;color:#999">' + L('No audit records', '暂无审计记录') + '</td></tr>'; return; }
    tbody.innerHTML = rows.map(function(a) {
      return '<tr><td>' + escHtml((a.created_at || '').replace('T', ' ').slice(0, 19)) + '</td><td>' + escHtml(a.username || a.user_id || '-')
        + '</td><td>' + escHtml(a.action || '-') + '</td><td>' + escHtml(a.entity || '-') + '</td>'
        + '<td style="max-width:360px;word-break:break-all">' + escHtml(a.detail ? JSON.stringify(a.detail) : '-') + '</td></tr>';
    }).join('');
  }).catch(function(e) { tbody.innerHTML = '<tr><td colspan="5" style="text-align:center;color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message || e) + '</td></tr>'; });
}
function sysExportAudit(fmt) {
  // P0（1.0.13）：审计导出（JSON/CSV）。aimsFetch 只处理 JSON，这里用原生
  // fetch + blob 下载；服务端按 audit.export 权限放行（管理员/审计角色）。
  var token = aimsTokens().access;
  fetch(apiBase() + '/system/audit/export?format=' + fmt, {
    headers: token ? {'Authorization': 'Bearer ' + token} : {}
  }).then(function(resp) {
    if (!resp.ok) throw new Error(resp.status === 403
      ? L('No permission to export audit logs.', '没有导出审计日志的权限。')
      : ('HTTP ' + resp.status));
    return resp.blob();
  }).then(function(blob) {
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = 'aims-audit-export-' + new Date().toISOString().slice(0, 10) + '.' + fmt;
    document.body.appendChild(a);
    a.click();
    setTimeout(function() { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
  }).catch(function(e) { alert(L('Export failed: ', '导出失败：') + (e.message || e)); });
}
function loadSysComponents() {
  var box = document.getElementById('sysCompBox');
  if (!box) return;
  // 首次采集要递归统计 Models/Backup/Database 的目录占用，大目录可能要几秒；
  // 默认 4 秒超时会把它掐断，这里单独放宽到 20 秒并如实告知。
  box.innerHTML = '<div class="ai-muted">' + L('Loading… (the first directory-usage scan can take a few seconds)', '加载中…（首次统计目录占用可能需要数秒）') + '</div>';
  aimsFetch('/system/components', { timeout: 20000 }).then(function(d) {
    var rows = (d.components || []).map(function(c) {
      var st = c.status === 'running' || c.status === 'enabled' || c.status === 'installed';
      return '<tr><td>' + escHtml(c.name) + '</td><td>' + escHtml(c.version || '-') + '</td><td>' + escHtml(c.category || '-')
        + '</td><td><span class="tag ' + (st ? 'tg' : 'tw') + '">' + escHtml(c.status || '-') + '</span></td>'
        + '<td>' + escHtml(c.license || '-') + '</td><td style="max-width:280px;word-break:break-all;font-size:12px;color:#888">' + escHtml(c.path || '-') + '</td></tr>';
    }).join('');
    var usage = d.disk_usage || {};
    var usageTxt = Object.keys(usage).map(function(k){ return k + ': ' + (usage[k] == null ? L('n/a', '不可用') : usage[k] + ' MB'); }).join(' · ');
    box.innerHTML = '<div style="font-size:12px;color:#666;margin-bottom:8px">' + L('App ', '应用 ') + escHtml(d.app_version) + ' · Python ' + escHtml(d.python_version) + ' · ' + escHtml(d.platform) + '</div>'
      + '<div class="table-wrap"><table><thead><tr><th>' + L('Component', '组件') + '</th><th>' + L('Version', '版本') + '</th><th>' + L('Category', '类别') + '</th><th>' + L('Status', '状态') + '</th><th>' + L('License', '许可证') + '</th><th>' + L('Path', '路径') + '</th></tr></thead><tbody>' + rows + '</tbody></table></div>'
      + (usageTxt ? '<div style="font-size:12px;color:#666;margin-top:8px">' + L('Directory usage — ', '目录占用 — ') + escHtml(usageTxt) + '</div>' : '');
  }).catch(function(e) {
    if (e && e.httpStatus === 401) {
      // 会话失效不再只给一句死路提示：给一键跳转，用户点一下就能回到登录页。
      box.innerHTML = '<div style="color:#f5222d;padding:8px 0">' + L('Your session has expired; component info cannot be read.', '登录已失效，无法读取组件信息。')
        + '<button class="btn btn-primary" style="margin-left:12px" onclick="aimsGoToLogin()">' + L('Sign in again', '重新登录') + '</button></div>';
      return;
    }
    box.innerHTML = '<div style="color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message || e) + '</div>';
  });
}

