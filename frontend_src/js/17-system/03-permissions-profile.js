function permReload() {
  Promise.all([aimsFetch('/system/role-permissions'), aimsFetch('/system/permissions')]).then(function(r) {
    _permData = {roles: r[0] || [], perms: r[1] || []};
    var sel = document.getElementById('permRole');
    var keep = sel.value;
    sel.innerHTML = _permData.roles.map(function(x) { return '<option value="' + escHtml(x.id) + '">' + escHtml(x.name) + ' (' + escHtml(x.code) + ')</option>'; }).join('');
    if (keep) sel.value = keep;
    permRender();
  }).catch(function(e) {
    var g = document.getElementById('permGrid');
    if (g) g.innerHTML = '<span style="color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml((e && e.message) || e) + '</span>';
  });
}
function permLabel(p) {
  if (p.module === 'page') {
    var id = p.code.replace(/^page\./, '');
    return escHtml(((translations[currentLang] || {})['pageTitle_' + id]) || id);
  }
  return escHtml(p.name);
}
function permRender() {
  var grid = document.getElementById('permGrid'), sel = document.getElementById('permRole');
  if (!_permData || !grid || !sel) return;
  var role = _permData.roles.filter(function(x) { return String(x.id) === sel.value; })[0];
  if (!role) { grid.innerHTML = ''; return; }
  var isAdminRole = role.code === 'admin';
  var has = {}; (role.permissions || []).forEach(function(c) { has[c] = true; });
  var groups = {};
  _permData.perms.forEach(function(p) { (groups[p.module === 'page' ? 'page' : 'api'] = groups[p.module === 'page' ? 'page' : 'api'] || []).push(p); });
  var titles = {page: L('Page access (enforced by the interface)', '页面访问（由界面限制）'), api: L('API permissions (enforced by the server)', '接口权限（由服务端强制）')};
  grid.innerHTML = ['page', 'api'].filter(function(g) { return groups[g]; }).map(function(g) {
    return '<div style="margin-bottom:12px"><div style="font-weight:600;margin-bottom:6px">' + titles[g] + '</div><div style="display:grid;grid-template-columns:repeat(auto-fill,minmax(200px,1fr));gap:6px">'
      + groups[g].map(function(p) {
        return '<label style="font-size:13px"><input type="checkbox" class="permChk" value="' + escHtml(p.code) + '"' + escHtml(((isAdminRole || has[p.code]) ? ' checked' : '')) + escHtml((isAdminRole ? ' disabled' : '')) + '> ' + permLabel(p) + '</label>';
      }).join('') + '</div></div>';
  }).join('') + (isAdminRole ? '<div class="ai-muted">' + L('The Administrator role always has every permission.', '管理员角色永远拥有全部权限，不可修改。') + '</div>' : '');
  document.getElementById('permSaveBtn').disabled = isAdminRole;
}
function permSave() {
  var sel = document.getElementById('permRole');
  var codes = Array.prototype.slice.call(document.querySelectorAll('#permGrid .permChk:checked')).map(function(c) { return c.value; });
  aimsFetch('/system/roles/' + sel.value + '/permissions', {method: 'PUT', body: JSON.stringify({permissions: codes})}).then(function() {
    acctShow('permResult', 'success', L('Permissions saved. Affected users see the change the next time they sign in.', '权限已保存。受影响的用户下次登录后生效。'));
    permReload();
  }).catch(function(e) {
    acctShow('permResult', 'error', (e && e.httpStatus === 403) ? t('rpErrForbidden') : (L('Save failed: ', '保存失败：') + ((e && e.message) || e)));
  });
}

// ===== 角色页：实时权限矩阵（以前是写死的假表，与真实角色/权限对不上）=====
// 行是权限（页面访问 + 接口权限），列是角色，✓/– 直接取自 /system/role-permissions。
function loadRoleMatrix() {
  var box = document.getElementById('roleMatrix');
  var adminBox = document.getElementById('roleAdmin');
  if (!box) return;
  Promise.all([aimsFetch('/system/role-permissions'), aimsFetch('/system/permissions')]).then(function(r) {
    var roles = r[0] || [], perms = r[1] || [];
    var isAdmin = _aimsUser && _aimsUser.is_superuser;
    if (adminBox) adminBox.style.display = isAdmin ? '' : 'none';
    if (!roles.length) { box.innerHTML = '<div class="ai-muted">' + L('No roles', '暂无角色') + '</div>'; return; }
    var has = {};
    roles.forEach(function(x) { has[x.code] = {}; (x.permissions || []).forEach(function(c) { has[x.code][c] = true; }); });
    var groups = {page: [], api: []};
    perms.forEach(function(p) { groups[p.module === 'page' ? 'page' : 'api'].push(p); });
    var titles = {page: L('Page access', '页面访问'), api: L('API permissions', '接口权限')};
    var html = ['page', 'api'].filter(function(g) { return groups[g].length; }).map(function(g) {
      var rows = groups[g].map(function(p) {
        return '<tr><td>' + permLabel(p) + '</td>' + roles.map(function(x) {
          return '<td style="text-align:center">' + (has[x.code][p.code] ? '✓' : '-') + '</td>';
        }).join('') + '</tr>';
      }).join('');
      return '<div style="margin-bottom:12px;font-weight:600">' + titles[g] + '</div>'
        + '<div class="table-wrap"><table><thead><tr><th>' + L('Permission', '权限') + '</th>'
        + roles.map(function(x) { return '<th style="text-align:center">' + escHtml(x.name) + '</th>'; }).join('')
        + '</tr></thead><tbody>' + rows + '</tbody></table></div>';
    }).join('');
    if (isAdmin) {
      html += '<div style="margin-top:12px">' + roles.map(function(x) {
        if (x.code === 'admin') return '';
        return '<button class="btn btn-gray" style="padding:2px 8px;margin-right:6px" onclick="roleDelete(' + x.id + ',\'' + escHtml(x.code) + '\')">'
          + L('Delete role: ', '删除角色：') + escHtml(x.name) + '</button>';
      }).join('') + '</div>';
    }
    box.innerHTML = html;
  }).catch(function(e) {
    box.innerHTML = '<span style="color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml((e && e.message) || e) + '</span>';
  });
}
function doCreateRole() {
  var code = document.getElementById('roleCode').value.trim().toLowerCase();
  var name = document.getElementById('roleName').value.trim();
  var desc = document.getElementById('roleDesc').value.trim();
  if (!code || !name) return acctShow('roleResult', 'error', L('Enter a role code and name.', '请填写角色代号和名称。'));
  if (!/^[a-z0-9_]+$/.test(code)) return acctShow('roleResult', 'error', L('Role code: lowercase letters, digits and underscores only.', '角色代号只允许小写字母、数字、下划线。'));
  var b = document.getElementById('roleCreateBtn'); b.disabled = true;
  aimsFetch('/system/roles', {method: 'POST', body: JSON.stringify({code: code, name: name, description: desc || null})}).then(function() {
    b.disabled = false;
    document.getElementById('roleCode').value = ''; document.getElementById('roleName').value = ''; document.getElementById('roleDesc').value = '';
    acctShow('roleResult', 'success', L('Role created: ', '角色已创建：') + code);
    loadRoleMatrix(); permReload();
  }).catch(function(e) {
    b.disabled = false;
    var st = e && e.httpStatus;
    if (st === 409) return acctShow('roleResult', 'error', L('That role code already exists.', '该角色代号已存在。'));
    if (st === 422) return acctShow('roleResult', 'error', L('Invalid role code or name.', '角色代号或名称不符合要求。'));
    acctShow('roleResult', 'error', L('Create failed: ', '创建失败：') + ((e && e.message) || e));
  });
}
function roleDelete(id, code) {
  if (!confirm(L('Delete role "' + code + '"? Roles in use cannot be deleted; reassign those users first.', '删除角色“' + code + '”？正在使用的角色删不掉，请先把用这个角色的账号移走。'))) return;
  aimsFetch('/system/roles/' + id, {method: 'DELETE'}).then(function() {
    loadRoleMatrix(); permReload();
  }).catch(function(e) { alert(L('Delete failed: ', '删除失败：') + ((e && e.message) || e)); });
}

// ===== 删账号（用户页与设置页共用）：不能删自己、不能删最后一个超级管理员，后端同样会拦 =====
function sysDeleteUser(id, username) {
  if (!confirm(L('Delete user "' + username + '"? This cannot be undone.', '删除账号“' + username + '”？删除后无法恢复。'))) return;
  aimsFetch('/system/users/' + id, {method: 'DELETE'}).then(function() {
    loadSysUsers(); acctReload();
  }).catch(function(e) { alert(L('Delete failed: ', '删除失败：') + ((e && e.message) || e)); loadSysUsers(); });
}

// ===== 我的资料：本人改自己的姓名与邮箱（不经过管理员）=====
function doSaveMyProfile() {
  var full = document.getElementById('myFull').value.trim();
  var email = document.getElementById('myEmail').value.trim();
  var body = {};
  if (full) body.full_name = full; else body.full_name = null;
  if (email) body.email = email; else body.email = null;
  aimsFetch('/auth/me', {method: 'PATCH', body: JSON.stringify(body)}).then(function(me) {
    _aimsUser = me;
    acctShow('myProfileResult', 'success', L('Profile saved.', '资料已保存。'));
    aimsLoadAccountSettings();
  }).catch(function(e) {
    acctShow('myProfileResult', 'error', L('Save failed: ', '保存失败：') + ((e && e.message) || e));
  });
}

