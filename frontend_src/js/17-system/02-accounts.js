// 角色页的改密码入口：只给超级管理员看（用户管理权限），改的是当前登录账号自己的口令，
// 与“系统设置 → 修改密码”调同一个 POST /auth/change-password。
function doRoleChangePassword() {
  if (_pwLockTimer) return;                          // 被锁：倒计时在显示
  var cur = document.getElementById('rolePwCurrent').value;
  var nw = document.getElementById('rolePwNew').value;
  var cf = document.getElementById('rolePwConfirm').value;
  if (!cur || !nw || !cf) return aimsPwShow('error', t('pwErrEmpty'), 'rolePwResult');
  if (nw !== cf) return aimsPwShow('error', t('pwErrMismatch'), 'rolePwResult');
  if (nw === cur) return aimsPwShow('error', t('pwErrSame'), 'rolePwResult');
  if (nw.length < 12) return aimsPwShow('error', tf('pwErrShort', 12), 'rolePwResult');
  aimsPwShow('', t('pwChanging'), 'rolePwResult');
  aimsPwBusy(true, 'rolePwBtn');
  _postChangePassword(cur, nw).then(function(data) {
    aimsStoreTokens(data);
    aimsScheduleRefresh();
    aimsRefreshLocks();
    ['rolePwCurrent', 'rolePwNew', 'rolePwConfirm'].forEach(function(id) { document.getElementById(id).value = ''; });
    aimsPwBusy(false, 'rolePwBtn');
    aimsPwShow('success', t('pwSuccess'), 'rolePwResult');
  }).catch(function(e) {
    var st = e && e.httpStatus;
    if (st === 429) return aimsPwStartLockout(e.retryAfter || 900, 'rolePwResult', 'rolePwBtn');
    aimsPwBusy(false, 'rolePwBtn');
    if (st === 401) { aimsSessionExpired(aimsExpiredMsg()); return; }
    if (st) return aimsPwShow('error', aimsPwServerMsg(st, e.message), 'rolePwResult');
    aimsPwShow('error', (e && e.name === 'AbortError') ? t('loginErrTimeout') : t('loginErrUnreachable'), 'rolePwResult');
  });
}

// ===== 系统设置 → 设置：存在后端 /system/settings，localStorage 只做离线兜底 =====
// 存两项：ui.api_endpoint（API 端点）、ui.refresh_interval（自动刷新间隔秒数）。
// 打开设置页时先读后端；后端连不上才用本机保存的值。保存时先写后端；写失败
// （连不上）才只写本机，并如实告诉用户；没权限（403）则不写本机、直接提示。
function _settingsShow(kind, text) {
  var r = document.getElementById('saveResult');
  if (!r) return;
  var cls = kind === 'critical' ? 'alert-critical' : (kind === 'warning' ? 'alert-warning' : 'alert-normal');
  r.innerHTML = '<div class="alert-item ' + cls + '">' + escHtml(text) + '</div>';
}

// ===== 设置页：登录账号与密码设置 / 权限设置 =====
// 服务端对 /system/users、/system/role-permissions 等都要求超级管理员；这里只决定显不显示。
var _permData = null;     // {roles: [...], perms: [...]}
function acctShow(id, cls, text) {
  var r = document.getElementById(id);
  if (!r) return;
  r.style.display = 'block'; r.className = 'login-result' + (cls ? ' ' + cls : ''); r.textContent = text;
}
function aimsLoadAccountSettings() {
  var mine = document.getElementById('acctMine');
  var admin = document.getElementById('acctAdmin'), perm = document.getElementById('permAdmin'), note = document.getElementById('acctNotAdmin');
  if (!mine) return;
  aimsFetch('/auth/me').then(function(me) {
    _aimsUser = me;
    mine.innerHTML = '<div>' + L('Signed in as: ', '当前登录账号：') + '<strong>' + escHtml(me.username) + '</strong></div>'
      + '<div>' + L('Permission: ', '使用权限：') + escHtml(me.permission || '-') + '</div>';
    var prof = document.getElementById('myProfile');
    if (prof) {
      prof.style.display = '';
      var f = document.getElementById('myFull'), em = document.getElementById('myEmail');
      if (f && document.activeElement !== f) f.value = me.full_name || '';
      if (em && document.activeElement !== em) em.value = me.email || '';
    }
    var isAdmin = !!me.is_superuser;
    if (admin) admin.style.display = isAdmin ? '' : 'none';
    if (perm) perm.style.display = isAdmin ? '' : 'none';
    if (note) note.style.display = isAdmin ? 'none' : '';
    if (isAdmin) { acctReload(); permReload(); }
  }).catch(function(e) { mine.textContent = L('Load failed: ', '加载失败：') + ((e && e.message) || e); });
}
function acctReload() {
  var body = document.getElementById('acctBody');
  Promise.all([aimsFetch('/system/users?limit=200'), aimsFetch('/system/roles')]).then(function(r) {
    var users = r[0] || [], roles = r[1] || [];
    var opts = function(sel) {
      return '<option value="">' + L('(no role)', '（无角色）') + '</option>' + roles.map(function(x) {
        return '<option value="' + escHtml(x.code) + '"' + (x.code === sel ? ' selected' : '') + '>' + escHtml(x.name) + '</option>'; }).join('');
    };
    var nr = document.getElementById('acctRole');
    if (nr) { var keep = nr.value; nr.innerHTML = opts(keep || 'engineer'); }
    var me = _aimsUser ? _aimsUser.id : null;
    body.innerHTML = users.map(function(u) {
      var self = (u.id === me);
      return '<tr><td>' + escHtml(u.id) + '</td><td>' + escHtml(u.username) + (u.is_superuser ? ' <span class="tag tg">' + L('Super admin', '超级管理员') + '</span>' : '') + '</td>'
        + '<td>' + (u.is_superuser ? '-' : '<select onchange="acctSetRole(' + Number(u.id) + ',this.value)" style="padding:4px;border:1px solid #d9d9d9;border-radius:4px">' + opts((u.roles || [])[0] || '') + '</select>') + '</td>'
        + '<td>' + (u.is_active ? '<span class="tag tg">' + L('Enabled', '启用') + '</span>' : '<span class="tag to">' + L('Disabled', '停用') + '</span>') + '</td>'
        + '<td><button class="btn btn-gray" style="padding:2px 8px" onclick="acctResetPw(' + Number(u.id) + ')">' + L('Set password', '设置密码') + '</button> '
        + (self ? '' : '<button class="btn btn-gray" style="padding:2px 8px" onclick="acctToggle(' + Number(u.id) + ',' + (u.is_active ? 'false' : 'true') + ')">' + (u.is_active ? L('Disable', '停用') : L('Enable', '启用')) + '</button>'
        + ' <button class="btn btn-gray" style="padding:2px 8px" onclick="sysDeleteUser(' + Number(u.id) + ',\'' + escHtml(u.username) + '\')">' + L('Delete', '删除') + '</button>') + '</td></tr>';
    }).join('') || '<tr><td colspan="5" style="text-align:center;color:#999">' + L('No users', '无用户') + '</td></tr>';
  }).catch(function(e) { if (body) body.innerHTML = '<tr><td colspan="5" style="color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml((e && e.message) || e) + '</td></tr>'; });
}
function doCreateAccount() {
  var u = document.getElementById('acctUser').value.trim(), p = document.getElementById('acctPass').value;
  var full = document.getElementById('acctFull').value.trim(), role = document.getElementById('acctRole').value;
  var sup = document.getElementById('acctSuper').checked;
  if (!u || !p) return acctShow('acctResult', 'error', L('Enter a username and a password.', '请填写用户名和密码。'));
  var b = document.getElementById('acctCreateBtn'); b.disabled = true;
  var body = {username: u, password: p, is_superuser: sup, roles: (role && !sup) ? [role] : []};
  if (full) body.full_name = full;
  aimsFetch('/system/users', {method: 'POST', body: JSON.stringify(body)}).then(function() {
    b.disabled = false;
    document.getElementById('acctUser').value = ''; document.getElementById('acctPass').value = ''; document.getElementById('acctFull').value = '';
    document.getElementById('acctSuper').checked = false;
    acctShow('acctResult', 'success', L('Account created: ', '账号已创建：') + u);
    acctReload();
  }).catch(function(e) {
    b.disabled = false;
    var st = e && e.httpStatus, m = (e && e.message) || '';
    if (st === 409) return acctShow('acctResult', 'error', L('That username already exists.', '该用户名已存在。'));
    if (st === 403) return acctShow('acctResult', 'error', t('rpErrForbidden'));
    acctShow('acctResult', 'error', aimsPwServerMsg(st, m));
  });
}
function acctSetRole(id, code) {
  aimsFetch('/system/users/' + id + '/roles', {method: 'PUT', body: JSON.stringify({roles: code ? [code] : []})})
    .then(acctReload).catch(function(e) { alert(L('Operation failed: ', '操作失败：') + ((e && e.message) || e)); acctReload(); });
}
function acctToggle(id, active) {
  if (!confirm(active ? L('Enable this user?', '启用该用户？') : L('Disable this user? They will not be able to sign in.', '停用该用户？停用后无法登录。'))) return;
  aimsFetch('/system/users/' + id, {method: 'PATCH', body: JSON.stringify({is_active: active})})
    .then(acctReload).catch(function(e) { alert(L('Operation failed: ', '操作失败：') + ((e && e.message) || e)); });
}
function acctResetPw(id) {
  var pw = prompt(L('New password for this account (12+ characters, mixing 3 of: lowercase, uppercase, digits, symbols). They will be signed out everywhere and must set their own password at next sign-in.',
                    '请输入该账号的新密码（至少 12 位，小写/大写/数字/符号至少三类）。该账号会在所有设备上被退出登录，下次登录时必须先改成自己的密码。'));
  if (!pw) return;
  aimsFetch('/system/users/' + id, {method: 'PATCH', body: JSON.stringify({password: pw})})
    .then(function() { alert(L('Password updated. They must set their own password at next sign-in.', '密码已更新。该账号下次登录时必须先改成自己的密码。')); })
    .catch(function(e) { alert(aimsPwServerMsg(e && e.httpStatus, (e && e.message) || '')); });
}
