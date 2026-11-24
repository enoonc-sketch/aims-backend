// ===== 数据管理 Data (导入 / 趋势图 / 历史数据 / 云数据同步) =====
// 数据来源统一存在 measurements 表：本地导入 与 云数据(外部数据源)同步 共用一套数据，
// 来源由 measurement_imports.source 区分(local/cloud)。
var dmDevices = [];
var dmHis = {offset: 0, limit: 50, total: 0, rows: [], external_database_id: null, import_id: null, label: ''};
var DM_COLORS = ['#1890ff', '#52c41a', '#faad14', '#f5222d', '#722ed1', '#13c2c2', '#eb2f96', '#fa8c16'];

function dmFmt(t) { return t ? escHtml(String(t).replace('T', ' ').slice(0, 19)) : '-'; }
function dmSrcTag(src) { return src === 'cloud' ? '<span class="tag tg">' + L('☁ Cloud', '☁ 云数据') + '</span>' : '<span class="tag to">' + L('Local', '本地') + '</span>'; }

function dmOnEnter() {
  dmLoadDevices().then(function() { dmLoadImports(); });
}

function dmLoadDevices() {
  return aimsFetch('/devices?limit=200').then(function(rows) {
    dmDevices = Array.isArray(rows) ? rows : [];
    var opts = dmDevices.map(function(d) {
      return '<option value="' + d.id + '">' + escHtml(d.device_code) + ' ' + escHtml(d.name) + '</option>';
    }).join('');
    var pick = function(id, html, keep) {
      var el = document.getElementById(id); if (!el) return;
      var old = el.value; el.innerHTML = html;
      if (old && el.querySelector('option[value="' + old + '"]')) el.value = old;
      else if (keep == null && AI_SEL && AI_SEL.id != null && el.querySelector('option[value="' + AI_SEL.id + '"]')) el.value = String(AI_SEL.id);
    };
    var none = '<option value="">No devices — add one first</option>';
    pick('dmImpDev', opts || none);
    pick('dmTrendDev', opts || none);
    pick('dmHisDev', '<option value="">' + L('All Devices', '全部设备') + '</option>' + opts, true);
    dmLoadComponents();
  }).catch(function() {
    ['dmImpDev', 'dmTrendDev'].forEach(function(id) { var el = document.getElementById(id); if (el) el.innerHTML = '<option value="">Backend unreachable</option>'; });
  });
}

function switchDataTab(tab, btn, noLoad) {
  document.querySelectorAll('#page-data .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-data .tc').forEach(function(c){c.classList.remove('active')});
  if (btn) btn.classList.add('active');
  document.getElementById('data-'+tab).classList.add('active');
  if (noLoad) return;
  if (tab === 'import') dmLoadImports();
  if (tab === 'trend') dmLoadComponents();
  if (tab === 'history') dmLoadHistory(0);
  if (tab === 'cloud') dmLoadCloud();
}

var dmNav = false;       // 程序化跳转时，跳过 showPage 里默认的 dmOnEnter，避免重复/竞态加载
var dmCloudNames = {};   // 云数据库 id -> 名称（用于筛选提示，避免把名称塞进内联 onclick）

// 从其它页面(云数据 / 设备…)跳到数据管理某个标签；设备下拉先加载完再赋值
function dmShowTab(tab, noLoad) {
  return dmLoadDevices().then(function() {
    dmNav = true;
    gotoPage('data');
    var btn = null;
    document.querySelectorAll('#page-data .tab-btn').forEach(function(b) {
      if ((b.getAttribute('onclick') || '').indexOf("switchDataTab('" + tab + "'") === 0) btn = b;
    });
    switchDataTab(tab, btn, noLoad);
  });
}

// 云数据 -> 数据管理·历史数据：只看某个云数据库(或某次导入批次)写入的数据
function dmOpenHistory(opts) {
  opts = opts || {};
  dmHis.external_database_id = opts.external_database_id || null;
  dmHis.import_id = opts.import_id || null;
  dmHis.label = opts.external_database_id ? (dmCloudNames[opts.external_database_id] || '') : (opts.import_id ? '#' + opts.import_id : '');
  dmShowTab('history', true).then(function() {
    document.getElementById('dmHisSrc').value = opts.source || (opts.external_database_id ? 'cloud' : '');
    document.getElementById('dmHisDev').value = opts.device_id ? String(opts.device_id) : '';
    document.getElementById('dmHisComp').value = opts.component_name || '';
    dmLoadHistory(0);
  });
}

// 云数据 -> 数据管理·趋势图：直接看某设备某组分的曲线
function dmOpenTrend(deviceId, component) {
  dmShowTab('trend', true).then(function() {
    if (deviceId != null) document.getElementById('dmTrendDev').value = String(deviceId);
    return dmLoadComponents(component ? [component] : null);
  }).then(function() { renderTrend(); });
}

// ---------- 导入 ----------
function handleFileUpload(input) {
  var dev = document.getElementById('dmImpDev').value;
  if (!dev) { alert(L('Select a target device first (add one under “Devices” if none exist)', '请先选择目标设备（没有设备请先到「设备管理」添加）')); input.value = ''; return; }
  handleTableImport(input, '/measurements/import', 'dmImpStatus', function() { return {device_id: dev}; }, function() {
    dmLoadImports();
  });
}
(function dmBindDrop() {
  var z = document.getElementById('dmDrop'), inp = document.getElementById('fileInput');
  if (!z || !inp) return;
  ['dragover', 'dragenter'].forEach(function(ev) { z.addEventListener(ev, function(e) { e.preventDefault(); z.style.borderColor = '#1890ff'; }); });
  z.addEventListener('dragleave', function() { z.style.borderColor = ''; });
  z.addEventListener('drop', function(e) {
    e.preventDefault(); z.style.borderColor = '';
    if (e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]) {
      try { var dt = new DataTransfer(); dt.items.add(e.dataTransfer.files[0]); inp.files = dt.files; handleFileUpload(inp); } catch (err) { alert(L('Please click to choose a file', '请点击选择文件')); }
    }
  });
})();
// handleTableImport 的结果渲染面向批量导入(inserted/...)，测量导入返回 rows_inserted，这里单独渲染
var _origRenderImportResult = renderImportResult;
renderImportResult = function(elId, r) {
  if (elId !== 'dmImpStatus') return _origRenderImportResult(elId, r);
  var el = document.getElementById(elId); if (!el) return;
  var html = '<div class="alert-item alert-normal"><strong>' + escHtml(r.file_name) + '</strong>' + L(': read ', '：读取 ') + r.row_count + L(' rows, ', ' 行，入库 ') + r.rows_inserted + L(' data points stored', ' 个数据点')
    + '<div style="font-size:12px;color:#666;margin-top:4px">' + L('Format: ', '格式：') + escHtml(r.format) + L(', time column: ', '，时间列：') + escHtml(r.time_column) + L(', detected columns: ', '，识别列：') + escHtml((r.columns_detected || []).join(', ')) + '</div>';
  if (r.warnings && r.warnings.length) html += '<div style="font-size:12px;color:#c07a00;margin-top:4px">' + r.warnings.slice(0, 8).map(escHtml).join('<br>') + '</div>';
  html += '<div style="margin-top:6px"><button class="btn btn-gray" onclick="dmOpenHistory({import_id:' + r.import_id + ',device_id:' + r.device_id + '})">' + L('View in History', '在历史数据中查看') + '</button> '
    + '<button class="btn btn-gray" onclick="dmOpenTrend(' + r.device_id + ')">' + L('View Trend Chart', '看趋势图') + '</button></div></div>';
  el.innerHTML = html;
};

function dmLoadImports() {
  var tbody = document.getElementById('dmImpBody');
  var src = document.getElementById('dmImpSrc').value;
  aimsFetch('/measurements/imports?limit=50' + (src ? '&source=' + src : '')).then(function(rows) {
    tbody.innerHTML = (rows || []).map(function(r) {
      var name = r.source === 'cloud' ? '☁ ' + escHtml(r.external_database_name || (L('Database #', '数据库#') + escHtml(r.external_database_id))) + '<div class="ai-muted">' + escHtml(r.file_name) + '</div>' : escHtml(r.file_name);
      var st = '<span class="tag ' + (r.status === 'done' ? 'tg' : r.status === 'failed' ? 'tr' : 'tw') + '">' + escHtml(r.status) + '</span>';
      var arg = "{import_id:" + Number(r.id) + (r.device_id ? ',device_id:' + Number(r.device_id) : '') + "}";
      return '<tr><td>' + escHtml(r.id) + '</td><td>' + dmSrcTag(r.source) + '</td><td>' + name + '</td><td>' + escHtml(r.device_code || '-')
        + '</td><td>' + escHtml(r.row_count) + '</td><td>' + escHtml(r.rows_stored) + '</td><td>' + st + '</td><td>' + dmFmt(r.created_at)
        + '</td><td><button class="btn btn-gray" onclick="dmOpenHistory(' + arg + ')">' + L('View Data', '查看数据') + '</button>'
        // P0（1.0.13）：删数据须 data.delete（仅管理员/超管），无权限时不显示删除按钮。
        + (aimsCanDeleteData() ? ' <button class="btn btn-gray" onclick="dmDeleteImport(' + Number(r.id) + ')">' + L('Delete', '删除') + '</button>' : '')
        + '</td></tr>';
    }).join('') || '<tr><td colspan="9" style="text-align:center;color:#999">' + L('No import records yet', '暂无导入记录') + '</td></tr>';
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="9" style="color:#f5222d">' + t('backendUnreachable') + escHtml(e.message) + '</td></tr>';
  });
}
function dmDeleteImport(id) {
  // P0（1.0.13）：删一个导入批次及其全部测量行；只删这批，不动其它批次与设备。
  if (!confirm(L('Delete this import batch and all its measurement rows? This cannot be undone.', '删除这个导入批次及其全部测量行？删除后无法恢复。'))) return;
  aimsFetch('/measurements/imports/' + id, {method: 'DELETE'}).then(function() {
    dmLoadImports();
  }).catch(function(e) {
    alert((e && e.httpStatus === 403)
      ? L('No permission to delete data.', '没有删除数据的权限。')
      : L('Delete failed: ', '删除失败：') + (e.message || e));
  });
}

