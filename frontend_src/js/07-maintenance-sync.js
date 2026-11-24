// ===== 强制改密码弹窗 + 维护窗口 + 补传/同步状态（fix-3 移植，1.0.14）=====
function aimsPwdMsg(prefix, text, kind) {
  var el = document.getElementById(prefix + 'Result');
  if (!el) return;
  el.style.display = 'block';
  el.className = 'login-result' + (kind ? ' ' + kind : '');
  el.textContent = text;
}

function aimsPwdReason(msg) {          // 后端的密码策略提示是英文，中文界面下翻译常见几条
  if (currentLang !== 'zh') return msg;
  var m = String(msg || '');
  var map = [
    [/at least (\d+) characters/i, function(x) { return '密码至少 ' + x[1] + ' 个字符'; }],
    [/too common/i, function() { return '密码太常见'; }],
    [/must not contain the username/i, function() { return '密码不能包含用户名'; }],
    [/too repetitive/i, function() { return '密码过于重复'; }],
    [/mix at least 3/i, function() { return '需包含小写、大写、数字、符号中的至少 3 类'; }],
    [/at most (\d+) bytes/i, function(x) { return '密码最多 ' + x[1] + ' 字节'; }],
    [/must differ/i, function() { return '新密码不能与当前密码相同'; }]
  ];
  for (var i = 0; i < map.length; i++) { var r = map[i][0].exec(m); if (r) return map[i][1](r); }
  return m;
}

function aimsShowForcePwd(current) {
  var o = document.getElementById('forcePwdOverlay');
  if (!o) return;
  o.style.display = 'flex';
  if (current) document.getElementById('fpCur').value = current;
  setTimeout(function() { var f = document.getElementById(current ? 'fpNew' : 'fpCur'); if (f) f.focus(); }, 50);
}

function aimsHideForcePwd() {
  var o = document.getElementById('forcePwdOverlay');
  if (o) o.style.display = 'none';
  // 1.0.14 修复：藏弹窗时清掉当前口令输入框——doLogin 会把刚输的口令预填进来，
  // 旧代码只在改密成功时才清空，中途登出/放弃会让明文口令一直留在 DOM 里。
  var f = document.getElementById('fpCur');
  if (f) f.value = '';
}

function aimsSubmitChangePassword(prefix) {
  var cur = document.getElementById(prefix + 'Cur').value;
  var nw = document.getElementById(prefix + 'New').value;
  var nw2 = document.getElementById(prefix + 'New2').value;
  if (!cur || !nw) return aimsPwdMsg(prefix, t('pwdEmpty'), 'error');
  if (nw !== nw2) return aimsPwdMsg(prefix, t('pwdMismatch'), 'error');
  if (nw === cur) return aimsPwdMsg(prefix, t('pwdSame'), 'error');
  var btn = document.getElementById(prefix + 'Btn');
  if (btn) btn.disabled = true;
  aimsFetch('/auth/change-password', {
    method: 'POST', timeout: 20000,
    body: JSON.stringify({ current_password: cur, new_password: nw })
  }).then(function(data) {
    aimsStoreTokens(data);              // 服务端已作废旧的 refresh token，换成新签发的
    aimsScheduleRefresh();
    ['Cur', 'New', 'New2'].forEach(function(k) { var el = document.getElementById(prefix + k); if (el) el.value = ''; });
    if (btn) btn.disabled = false;
    aimsPwdMsg(prefix, t('pwdChanged'), 'success');
    // 1.0.14 修复：改密成功本身就算成功——旧代码把随后取 /auth/me 的调用
    // 串在同一条链上，/me 一失败（网络闪断/401）就进同一个 .catch，报"失败"
    // 且弹窗不关，用户明明已经改成功了。/me 只作刷新，失败了静默忽略。
    if (prefix === 'fp') {
      setTimeout(function() {
        aimsHideForcePwd();
        if (typeof refreshData === 'function') refreshData();
        aimsAfterLogin();
      }, 700);
    }
    aimsFetch('/auth/me').then(function(me) {
      _aimsUser = me;
      aimsRenderSession();
    }).catch(function() {});
  }).catch(function(e) {
    if (btn) btn.disabled = false;
    var st = e && e.httpStatus;
    if (st === 400) aimsPwdMsg(prefix, t('pwdCurWrong'), 'error');
    else if (st === 422) aimsPwdMsg(prefix, tf('pwdRejected', aimsPwdReason(e.message)), 'error');
    else if (st === 429) aimsPwdMsg(prefix, e.message, 'error');
    else aimsPwdMsg(prefix, (e && e.message) || t('loginErrUnreachable'), 'error');
  });
}

// ===== 维护窗口（报警屏蔽）=====
function mwFmt(t) { return t ? escHtml(new Date(t).toLocaleString()) : '-'; }
function mwStatusTag(st) {
  var map = {
    active: ['tag tg', L('Active', '生效中')], scheduled: ['tag to', L('Scheduled', '待生效')],
    expired: ['tag', L('Expired', '已到期')], ended: ['tag', L('Ended', '已结束')]
  };
  var m = map[st] || ['tag', escHtml(st)];
  return '<span class="' + m[0] + '">' + m[1] + '</span>';
}
function mwKindLabel(k) {
  return ({maintenance: L('Maintenance', '维护'), calibration: L('Calibration', '标定'), other: L('Other', '其他')})[k] || escHtml(k);
}
function mwSetMsg(text, ok) {
  var el = document.getElementById('mwMsg');
  if (!el) return;
  el.style.color = ok ? '#389e0d' : '#cf1322';
  el.textContent = text || '';
}
function mwLoad() {
  var body = document.getElementById('mwBody');
  if (!body) return;
  var ended = document.getElementById('mwShowEnded') && document.getElementById('mwShowEnded').checked;
  aimsFetch('/maintenance/windows?limit=100&include_ended=' + (ended ? 'true' : 'false')).then(function(rows) {
    if (!rows.length) {
      body.innerHTML = '<tr><td colspan="10" style="text-align:center;color:#999">' + L('No maintenance windows', '没有维护窗口') + '</td></tr>';
      return;
    }
    body.innerHTML = rows.map(function(w) {
      var live = (w.status === 'active' || w.status === 'scheduled');
      return '<tr><td>' + escHtml(w.device_code || w.device_id) + '</td><td>' + (w.component_name ? escHtml(w.component_name) : L('(whole device)', '（整台设备）'))
        + '</td><td>' + mwKindLabel(w.kind) + '</td><td>' + escHtml(w.reason) + '</td><td>' + mwFmt(w.start_time)
        + '</td><td>' + mwFmt(w.ended_at && w.ended_at < w.end_time ? w.ended_at : w.end_time) + '</td><td>' + mwStatusTag(w.status)
        + '</td><td>' + escHtml(w.suppressed_breaches) + '</td><td>' + escHtml(w.readings_flagged) + '</td><td>'
        + (live ? '<button class="btn btn-gray" onclick="mwEnd(' + Number(w.id) + ')">' + (w.status === 'scheduled' ? L('Cancel', '取消') : L('End now', '立即结束')) + '</button>' : '')
        + '</td></tr>';
    }).join('');
  }).catch(function(e) {
    var msg = (e && e.httpStatus) ? e.message : L('Cannot reach the backend — please start the backend service first.', '无法连接后端——请先启动后端服务。');
    body.innerHTML = '<tr><td colspan="10" style="text-align:center;color:#f5222d">' + escHtml(msg) + '</td></tr>';
  });
}
function mwCreate() {
  var d = studioDev(document.getElementById('mwDev').value);
  var reason = document.getElementById('mwReason').value.trim();
  var minutes = parseInt(document.getElementById('mwMinutes').value, 10);
  if (!d || d.dbId == null) return mwSetMsg(L('Pick a device from the database first.', '请先选择一台来自数据库的设备。'), false);
  if (reason.length < 2) return mwSetMsg(L('A reason is required (for the audit trail).', '必须写明原因（审计要用）。'), false);
  if (!(minutes >= 1 && minutes <= 10080)) return mwSetMsg(L('Duration must be between 1 minute and 7 days (10080 minutes).', '时长必须在 1 分钟到 7 天（10080 分钟）之间。'), false);
  mwSetMsg(L('Saving…', '保存中…'), true);
  aimsFetch('/maintenance/windows', {
    method: 'POST',
    body: JSON.stringify({
      device_id: d.dbId, component_name: document.getElementById('mwComp').value || null,
      kind: document.getElementById('mwKind').value, reason: reason, duration_minutes: minutes
    })
  }).then(function() {
    document.getElementById('mwReason').value = '';
    mwSetMsg(L('Window started: new readings are marked “maintenance” and raise no process alarms until it ends.', '窗口已开始：之后入库的读数会标记为“维护中”，到期或结束前不触发工艺报警。'), true);
    mwLoad();
  }).catch(function(e) { mwSetMsg(L('Failed: ', '失败：') + ((e && e.message) || ''), false); });
}
function mwEnd(id) {
  if (!confirm(L('End this window now? Readings arriving afterwards are evaluated normally again.', '立即结束这个窗口？之后到达的读数会恢复正常评估和报警。'))) return;
  aimsFetch('/maintenance/windows/' + id + '/end', {method: 'POST'}).then(function() { mwLoad(); })
    .catch(function(e) { mwSetMsg(L('Failed: ', '失败：') + ((e && e.message) || ''), false); });
}

// ===== 补传 / 同步状态（通讯管理页）=====
function syncFmtLag(sec) {
  if (sec == null) return '-';
  if (sec < 60) return sec + ' s';
  if (sec < 3600) return Math.round(sec / 60) + ' min';
  if (sec < 86400) return Math.floor(sec / 3600) + ' h ' + Math.round((sec % 3600) / 60) + ' min';
  return Math.floor(sec / 86400) + ' d ' + Math.round((sec % 86400) / 3600) + ' h';
}
function syncLoad() {
  var body = document.getElementById('syncBody');
  if (!body) return;
  aimsFetch('/communication/sync-status?hours=24').then(function(rows) {
    if (!rows.length) {
      body.innerHTML = '<tr><td colspan="7" style="text-align:center;color:#999">' + L('No gateways yet', '还没有网关') + '</td></tr>';
      return;
    }
    body.innerHTML = rows.map(function(g) {
      var lag = Number(g.lag_seconds), color = lag == null ? '#999' : (lag > 21600 ? '#f5222d' : (lag > 900 ? '#fa8c16' : '#389e0d'));
      return '<tr><td>' + escHtml(g.gateway_code) + '</td><td>' + escHtml(g.batches) + '</td><td>' + escHtml(g.backfill_batches)
        + '</td><td>' + escHtml(g.points_backfilled) + '</td><td>' + mwFmt(g.last_ingest_at)
        + '</td><td style="color:' + color + ';font-weight:bold">' + syncFmtLag(lag) + '</td><td>' + mwFmt(g.oldest_backfilled_point) + '</td></tr>';
    }).join('');
  }).catch(function(e) {
    var msg = (e && e.httpStatus) ? e.message : L('Cannot reach the backend — please start the backend service first.', '无法连接后端——请先启动后端服务。');
    body.innerHTML = '<tr><td colspan="7" style="text-align:center;color:#f5222d">' + escHtml(msg) + '</td></tr>';
  });
}

