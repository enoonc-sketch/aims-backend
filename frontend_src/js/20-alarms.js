// ===== Alarms (报警中心, 阶段 7) =====
var ALARM_CACHE = [];
function switchAlarmTab(tab, btn) {
  document.querySelectorAll('#page-alarm .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-alarm .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('alarm-'+tab).classList.add('active');
}
function alarmSevClass(sev) {
  return sev === 'critical' ? 'tr' : sev === 'warning' ? 'tw' : 'tg';
}
function loadAlarms() {
  var tbody = document.getElementById('alarmBody');
  if (!tbody) return;
  var st = document.getElementById('alarmStatusFilter');
  var sv = document.getElementById('alarmSeverityFilter');
  var qs = '?limit=200';
  if (st && st.value) qs += '&status=' + encodeURIComponent(st.value);
  if (sv && sv.value) qs += '&severity=' + encodeURIComponent(sv.value);
  tbody.innerHTML = '<tr><td colspan="9" style="text-align:center;color:#999">Loading...</td></tr>';
  aimsFetch('/alarms' + qs).then(function(rows) {
    ALARM_CACHE = Array.isArray(rows) ? rows : [];
    if (!ALARM_CACHE.length) {
      tbody.innerHTML = '<tr><td colspan="9" style="text-align:center;color:#999">' + L('No alarms (running within thresholds)', '暂无报警（阈值内运行正常）') + '</td></tr>';
    } else {
      tbody.innerHTML = ALARM_CACHE.map(function(a) {
        // P0（1.0.13）：无权限时不显示对应按钮（确认须 alarm.ack，解决须 alarm.close）；
        // 服务端仍会再拦一次，这里只是不让用户点到注定 403 的按钮。
        var canAck = a.status === 'active' && aimsCanAck();
        var canResolve = a.status !== 'resolved' && aimsCanResolve();
        return '<tr>'
          + '<td>#' + escHtml(a.id) + '</td>'
          + '<td>' + escHtml((a.triggered_at || '').replace('T', ' ').slice(0, 19)) + '</td>'
          + '<td>' + aiDevLink(a.device_id) + '</td>'
          + '<td>' + escHtml(a.component_name || '-') + '</td>'
          + '<td>' + escHtml(a.alarm_type || '-') + '</td>'
          + '<td><span class="tag ' + alarmSevClass(a.severity) + '">' + escHtml(a.severity) + '</span></td>'
          + '<td>' + escHtml(a.status) + '</td>'
          + '<td style="max-width:320px;word-break:break-all">' + escHtml(a.message || '') + '</td>'
          + '<td>' + (canAck ? '<button class="btn btn-gray" style="padding:2px 8px" onclick="alarmAck(' + Number(a.id) + ')">' + L('Acknowledge', '确认') + '</button> ' : '')
          + (canResolve ? '<button class="btn btn-success" style="padding:2px 8px" onclick="alarmResolve(' + Number(a.id) + ')">' + L('Resolve', '解决') + '</button>' : '-')
          + '</td></tr>';
      }).join('');
    }
    var sum = document.getElementById('alarmSummary');
    if (sum) {
      var act = ALARM_CACHE.filter(function(a){return a.status === 'active'}).length;
      var crit = ALARM_CACHE.filter(function(a){return a.severity === 'critical' && a.status !== 'resolved'}).length;
      sum.textContent = L('Total ', '共 ') + ALARM_CACHE.length + L(' · Unacknowledged ', ' 条 · 未确认 ') + act + L(' · Critical unresolved ', ' · 严重未解决 ') + crit;
    }
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="9" style="text-align:center;color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message || e) + '</td></tr>';
  });
}
function alarmAck(id) {
  aimsFetch('/alarms/' + id + '/acknowledge', {method: 'POST'}).then(loadAlarms).catch(function(e){ alert(L('Acknowledge failed: ', '确认失败：') + (e.message || e)); });
}
function alarmResolve(id) {
  if (!confirm(L('Mark this alarm as resolved?', '确认该报警已解决？'))) return;
  aimsFetch('/alarms/' + id + '/resolve', {method: 'POST'}).then(loadAlarms).catch(function(e){ alert(L('Operation failed: ', '操作失败：') + (e.message || e)); });
}
function loadAlarmRules() {
  var tbody = document.getElementById('alarmRuleBody');
  if (!tbody) return;
  // P0（1.0.13）：新建规则须 alarm.rule.write（仅管理员/超管），无权限时不显示按钮。
  var cb = document.getElementById('ruleCreateBtn');
  if (cb) cb.style.display = aimsCanRuleWrite() ? '' : 'none';
  aimsFetch('/alarms/rules').then(function(rows) {
    if (!Array.isArray(rows) || !rows.length) {
      tbody.innerHTML = '<tr><td colspan="7" style="text-align:center;color:#999">' + L('No rules', '暂无规则') + '</td></tr>';
      return;
    }
    tbody.innerHTML = rows.map(function(r) {
      var lowHigh = (r.low_limit != null ? L('Low ', '低 ') + escHtml(r.low_limit) : '') + (r.high_limit != null ? L(' High ', ' 高 ') + escHtml(r.high_limit) : '');
      var isa = L('Deadband ', '死区 ') + (r.deadband != null ? escHtml(r.deadband) : 0)
        + ' · ' + L('Delay ', '延时 ') + (r.delay_seconds != null ? escHtml(r.delay_seconds) : 0) + 's'
        + ' · ' + ((r.chatter_limit ? L('Chatter ', '抖动 ') + escHtml(r.chatter_limit) + '/' + escHtml(r.chatter_window_seconds || 60) + 's' : L('Chatter off', '抖动关')));
      return '<tr><td>' + escHtml(r.id) + '</td><td>' + escHtml(r.rule_type || '-')
        + (r.component_name ? ' · ' + escHtml(r.component_name) : '') + '</td>'
        + '<td>' + escHtml(r.rule_type || '-') + '</td>'
        + '<td>' + escHtml(lowHigh.trim() || '-') + '</td>'
        + '<td><span class="tag ' + alarmSevClass(r.severity) + '">' + escHtml(r.severity || '-') + '</span></td>'
        + '<td>' + escHtml((r.is_enabled === false ? L('No', '否') : L('Yes', '是'))) + '</td>'
        + '<td>' + escHtml(isa) + '</td></tr>';
    }).join('');
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="7" style="text-align:center;color:#f5222d">' + L('Load failed: ', '加载失败：') + escHtml(e.message || e) + '</td></tr>';
  });
}
function ruleShowForm() {
  var f = document.getElementById('ruleForm');
  if (f) f.style.display = '';
}
function ruleHideForm() {
  var f = document.getElementById('ruleForm');
  if (f) f.style.display = 'none';
  var m = document.getElementById('ruleFormMsg');
  if (m) m.textContent = '';
}
function ruleCreate() {
  var msg = document.getElementById('ruleFormMsg');
  var dev = document.getElementById('ruleDeviceId').value;
  var comp = document.getElementById('ruleComponent').value.trim();
  var low = document.getElementById('ruleLow').value;
  var high = document.getElementById('ruleHigh').value;
  if (!dev || !comp) {
    if (msg) msg.textContent = L('Device ID and component are required.', '设备 ID 与组分必填。');
    return;
  }
  var body = {device_id: parseInt(dev, 10), component_name: comp, rule_type: 'threshold',
    severity: document.getElementById('ruleSeverity').value};
  if (low !== '') body.low_limit = parseFloat(low);
  if (high !== '') body.high_limit = parseFloat(high);
  aimsFetch('/alarms/rules', {method: 'POST', body: JSON.stringify(body)}).then(function() {
    ruleHideForm();
    loadAlarmRules();
  }).catch(function(e) {
    if (msg) msg.textContent = (e && e.httpStatus === 403)
      ? L('No permission to manage alarm rules.', '没有管理报警规则的权限。')
      : L('Create failed: ', '新建失败：') + (e.message || e);
  });
}

