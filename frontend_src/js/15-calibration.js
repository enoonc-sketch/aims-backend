// ===== Calibration 标定管理 (1.0.13 P2) =====
function calibSelectedDeviceId() {
  var sel = document.getElementById('calibDev');
  return sel && sel.value ? parseInt(sel.value, 10) : null;
}
function calibFmt(t) { return t ? escHtml(String(t).replace('T', ' ').slice(0, 19)) : '-'; }
function calibNum(v) { return (v == null || v === '') ? null : Number(v); }

function loadCalibrationPage() {
  var sel = document.getElementById('calibDev');
  if (sel && devices && devices.length) {
    var cur = sel.value;
    sel.innerHTML = devices.map(function(d) {
      return '<option value="' + escHtml(d.dbId) + '">' + escHtml(d.id) + ' · ' + escHtml(d.name) + '</option>';
    }).join('');
    if (cur) sel.value = cur;
    if (!sel.value && sel.options.length) sel.selectedIndex = 0;
  }
  loadCalibrationList();
  loadCalibrationTrend();
  loadCalibrationDue();
}

function calibDevChanged() { loadCalibrationList(); loadCalibrationTrend(); }

function loadCalibrationDue() {
  var box = document.getElementById('calibDue');
  if (!box) return;
  aimsFetch('/calibration/due').then(function(rows) {
    if (!Array.isArray(rows) || !rows.length) {
      box.innerHTML = '<div class="alert-item alert-normal">No device is due for calibration within 7 days</div>';
      return;
    }
    box.innerHTML = '<div class="alert-item alert-warning">Calibration due within 7 days: ' + rows.map(function(r) {
      return escHtml(r.device_code) + ' (' + escHtml(r.next_due) + ', ' +
        escHtml((r.overdue ? 'overdue ' + Math.abs(r.days_left) + ' day(s)' : r.days_left + ' day(s) left')) + ')';
    }).join('; ') + '</div>';
  }).catch(function() { /* backend unreachable */ });
}

function loadCalibrationList() {
  var tbody = document.getElementById('calibBody');
  if (!tbody) return;
  var devId = calibSelectedDeviceId();
  var comp = (document.getElementById('calibCompFilter') || {}).value || '';
  var q = '/calibration/?limit=100' + (devId ? '&device_id=' + devId : '') + (comp ? '&component_name=' + encodeURIComponent(comp) : '');
  aimsFetch(q).then(function(rows) {
    if (!Array.isArray(rows)) return;
    tbody.innerHTML = rows.map(function(r) {
      return '<tr><td>' + calibFmt(r.calibrated_at) + '</td><td>' + escHtml(r.component_name || '-') + '</td><td>' + escHtml(r.gas_batch || '-') +
        '</td><td>' + escHtml((r.gas_concentration != null ? r.gas_concentration : '-')) + '</td><td>' + escHtml(r.gas_expires_at || '-') +
        '</td><td>' + escHtml((r.deviation_before != null ? r.deviation_before : '-')) + '</td><td>' + escHtml((r.deviation_after != null ? r.deviation_after : (r.deviation != null ? r.deviation : '-'))) +
        '</td><td>' + escHtml(r.result || '-') + '</td><td>' + escHtml(r.operator || '-') +
        '</td><td><button class="btn btn-gray" onclick="deleteCalibration(' + Number(r.id) + ')">Delete</button></td></tr>';
    }).join('') || '<tr><td colspan="10" style="text-align:center;color:#999">No calibration records yet</td></tr>';
  }).catch(function() { /* backend unreachable */ });
}

function loadCalibrationTrend() {
  var box = document.getElementById('calibTrend');
  if (!box) return;
  var devId = calibSelectedDeviceId();
  if (!devId) { box.innerHTML = 'Select a device to see its drift trend'; return; }
  aimsFetch('/calibration/' + devId + '/trend').then(function(t) {
    if (!t || !t.points) return;
    var slope = (t.slope_per_day == null) ? 'not enough records for a slope' : ('slope ' + Number(t.slope_per_day).toFixed(4) + ' / day, ' + t.direction);
    box.innerHTML = '<div style="margin-bottom:8px">' + escHtml(t.n) + ' record(s); ' + escHtml(slope) +
      '; first-to-last change ' + escHtml((t.first_last_diff != null ? t.first_last_diff : '-')) + '</div>' +
      '<div class="table-wrap" style="box-shadow:none;padding:0"><table><thead><tr><th>Calibrated at</th><th>Deviation</th><th>Result</th></tr></thead><tbody>' +
      t.points.map(function(p) {
        return '<tr><td>' + calibFmt(p.calibrated_at) + '</td><td>' + escHtml((p.deviation != null ? p.deviation : '-')) + '</td><td>' + escHtml(p.result || '-') + '</td></tr>';
      }).join('') + '</tbody></table></div>';
  }).catch(function() { /* backend unreachable */ });
}

function submitCalibration() {
  var msg = document.getElementById('calibFormMsg');
  var devId = calibSelectedDeviceId();
  if (!devId) { if (msg) msg.innerHTML = '<div class="alert-item alert-warning">Select a device first</div>'; return; }
  var at = (document.getElementById('calibAt') || {}).value || null;
  var body = {
    device_id: devId,
    component_name: (document.getElementById('calibComp') || {}).value || null,
    calibrated_at: at ? new Date(at).toISOString() : null,
    calibration_gas: (document.getElementById('calibGas') || {}).value || null,
    gas_batch: (document.getElementById('calibGasBatch') || {}).value || null,
    gas_concentration: calibNum((document.getElementById('calibGasConc') || {}).value),
    gas_expires_at: (document.getElementById('calibGasExp') || {}).value || null,
    deviation_before: calibNum((document.getElementById('calibDevBefore') || {}).value),
    deviation_after: calibNum((document.getElementById('calibDevAfter') || {}).value),
    result: (document.getElementById('calibResult') || {}).value || null,
    operator: (document.getElementById('calibOperator') || {}).value || null,
    notes: (document.getElementById('calibNotes') || {}).value || null,
    next_due: (document.getElementById('calibNextDue') || {}).value || null
  };
  aimsFetch('/calibration/', {method: 'POST', body: JSON.stringify(body)}).then(function(r) {
    if (msg) msg.innerHTML = '<div class="alert-item alert-normal">Calibration record saved</div>';
    loadCalibrationList(); loadCalibrationTrend(); loadCalibrationDue();
  }).catch(function(e) {
    if (msg) msg.innerHTML = '<div class="alert-item alert-critical">Save failed: ' + escHtml((e && e.message) || e) + '</div>';
  });
}

function deleteCalibration(id) {
  if (!confirm('Delete this calibration record?')) return;
  aimsFetch('/calibration/' + id, {method: 'DELETE'}).then(function() {
    loadCalibrationList(); loadCalibrationTrend(); loadCalibrationDue();
  }).catch(function() { /* backend unreachable */ });
}


