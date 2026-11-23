// ---------- 趋势图 ----------
function dmLoadComponents(preselect) {
  var dev = document.getElementById('dmTrendDev').value;
  var box = document.getElementById('dmTrendComps');
  if (!dev) { box.innerHTML = '<span class="ai-muted">' + L('Select a device first', '请先选择设备') + '</span>'; return Promise.resolve(); }
  return aimsFetch('/measurements/components?device_id=' + dev).then(function(list) {
    var prev = preselect || Array.prototype.map.call(box.querySelectorAll('input:checked'), function(i) { return i.value; });
    box.innerHTML = (list || []).map(function(c, i) {
      var on = prev.length ? prev.indexOf(c) >= 0 : i < 2;
      return '<label class="da-check" style="margin:0;display:inline-flex;align-items:center;gap:4px"><input type="checkbox" value="' + escHtml(c) + '"' + escHtml((on ? ' checked' : '')) + '><span>' + escHtml(c) + '</span></label>';
    }).join('') || '<span class="ai-muted">' + L('No data for this device — import a file first, or sync under “Cloud Data”', '该设备暂无数据 — 先导入文件，或在「云数据」里同步') + '</span>';
  }).catch(function(e) { box.innerHTML = '<span style="color:#f5222d">' + escHtml(e.message) + '</span>'; });
}

function renderTrend() {
  var dev = document.getElementById('dmTrendDev').value;
  var hours = parseInt(document.getElementById('trendHours').value, 10) || 168;
  var comps = Array.prototype.map.call(document.querySelectorAll('#dmTrendComps input:checked'), function(i) { return i.value; });
  var msg = document.getElementById('dmTrendMsg'), area = document.getElementById('trendChart');
  if (!dev) { msg.textContent = L('Select a device', '请选择设备'); return; }
  if (!comps.length) { msg.textContent = L('Tick at least one curve field', '请至少勾选一个曲线字段'); return; }
  msg.textContent = L('Loading…', '加载中…');
  var q = '/measurements/trend?device_id=' + dev + '&hours=' + hours + comps.map(function(c) { return '&components=' + encodeURIComponent(c); }).join('');
  aimsFetch(q, {timeout: 20000}).then(function(series) {
    var n = series.reduce(function(a, s) { return a + s.points.length; }, 0);
    msg.textContent = n ? (L('', '共 ') + n + L(' data points', ' 个数据点')) : L('No data in the selected time window (try a larger Hours value)', '所选时间窗口内没有数据（可加大 Hours）');
    area.innerHTML = dmTrendSvg(series);
  }).catch(function(e) { msg.textContent = ''; area.innerHTML = '<span style="color:#f5222d">' + escHtml(e.message) + '</span>'; });
}

// 纯 SVG 折线图：不依赖外部库，离线/EXE 下同样可用
function dmTrendSvg(series) {
  var W = 900, H = 340, L = 56, R = 16, T = 16, B = 34;
  var all = [];
  series.forEach(function(s) { s.points.forEach(function(p) { all.push({t: new Date(p.time).getTime(), v: p.value}); }); });
  if (!all.length) return '<div class="ai-muted" style="padding:40px;text-align:center">' + L('No data', '没有数据') + '</div>';
  var tmin = Math.min.apply(null, all.map(function(a) { return a.t; })), tmax = Math.max.apply(null, all.map(function(a) { return a.t; }));
  var vmin = Math.min.apply(null, all.map(function(a) { return a.v; })), vmax = Math.max.apply(null, all.map(function(a) { return a.v; }));
  if (tmax === tmin) tmax = tmin + 1; if (vmax === vmin) { vmax += 1; vmin -= 1; }
  var pad = (vmax - vmin) * 0.06; vmin -= pad; vmax += pad;
  var x = function(t) { return L + (t - tmin) / (tmax - tmin) * (W - L - R); };
  var y = function(v) { return T + (1 - (v - vmin) / (vmax - vmin)) * (H - T - B); };
  var g = '';
  for (var i = 0; i <= 4; i++) {
    var v = vmin + (vmax - vmin) * i / 4, yy = y(v);
    g += '<line x1="' + L + '" x2="' + (W - R) + '" y1="' + yy + '" y2="' + yy + '" stroke="#eee"/><text x="' + (L - 6) + '" y="' + (yy + 4) + '" text-anchor="end" font-size="11" fill="#888">' + (Math.abs(v) >= 100 ? v.toFixed(0) : v.toFixed(2)) + '</text>';
  }
  for (var k = 0; k <= 4; k++) {
    var tt = tmin + (tmax - tmin) * k / 4, d = new Date(tt);
    var lab = (d.getMonth() + 1) + '/' + d.getDate() + ' ' + ('0' + d.getHours()).slice(-2) + ':' + ('0' + d.getMinutes()).slice(-2);
    g += '<text x="' + x(tt) + '" y="' + (H - 12) + '" text-anchor="' + (k === 0 ? 'start' : k === 4 ? 'end' : 'middle') + '" font-size="11" fill="#888">' + lab + '</text>';
  }
  var lines = '', legend = '';
  series.forEach(function(s, idx) {
    var col = DM_COLORS[idx % DM_COLORS.length];
    if (s.points.length) {
      var pts = s.points.map(function(p) { return x(new Date(p.time).getTime()).toFixed(1) + ',' + y(p.value).toFixed(1); }).join(' ');
      lines += s.points.length === 1
        ? '<circle cx="' + pts.split(',')[0] + '" cy="' + pts.split(',')[1] + '" r="3" fill="' + col + '"/>'
        : '<polyline fill="none" stroke="' + col + '" stroke-width="1.6" points="' + pts + '"/>';
    }
    legend += '<span style="margin-right:14px;font-size:12px"><span style="display:inline-block;width:10px;height:10px;background:' + col + ';border-radius:2px;margin-right:4px"></span>' + escHtml(s.component_name) + ' (' + s.points.length + ')</span>';
  });
  return '<div style="margin-bottom:6px">' + legend + '</div><div style="overflow-x:auto"><svg viewBox="0 0 ' + W + ' ' + H + '" style="width:100%;min-width:640px;height:auto">'
    + g + '<line x1="' + L + '" x2="' + L + '" y1="' + T + '" y2="' + (H - B) + '" stroke="#ccc"/><line x1="' + L + '" x2="' + (W - R) + '" y1="' + (H - B) + '" y2="' + (H - B) + '" stroke="#ccc"/>' + lines + '</svg></div>';
}

// ---------- 历史数据 ----------
function dmLoadHistory(offset) {
  offset = Math.max(0, offset || 0);
  var tbody = document.getElementById('dmHisBody');
  var q = '/measurements/history?limit=' + dmHis.limit + '&offset=' + offset;
  var dev = document.getElementById('dmHisDev').value, comp = document.getElementById('dmHisComp').value.trim();
  var src = document.getElementById('dmHisSrc').value;
  var st = document.getElementById('dmHisStart').value, en = document.getElementById('dmHisEnd').value;
  if (dev) q += '&device_id=' + dev;
  if (comp) q += '&component_name=' + encodeURIComponent(comp);
  if (src) q += '&source=' + src;
  if (dmHis.external_database_id) q += '&external_database_id=' + dmHis.external_database_id;
  if (dmHis.import_id) q += '&import_id=' + dmHis.import_id;
  if (st) q += '&start=' + encodeURIComponent(new Date(st).toISOString());
  if (en) q += '&end=' + encodeURIComponent(new Date(en).toISOString());
  var chip = document.getElementById('dmHisChip');
  var f = dmHis.external_database_id ? (L('Cloud DB ', '云数据库 ') + (dmHis.label || '#' + dmHis.external_database_id)) : dmHis.import_id ? (L('Import batch ', '导入批次 ') + (dmHis.label || '#' + dmHis.import_id)) : '';
  chip.innerHTML = f ? '<span class="tag tg">' + L('Filter: ', '筛选：') + escHtml(f) + '</span> <button class="btn btn-link" onclick="dmClearHisFilter()">' + L('Clear', '清除') + '</button>' : '';
  tbody.innerHTML = '<tr><td colspan="7" style="text-align:center;color:#999">' + L('Loading…', '加载中…') + '</td></tr>';
  aimsFetch(q, {timeout: 20000}).then(function(page) {
    dmHis.offset = page.offset; dmHis.total = page.total; dmHis.rows = page.items;
    tbody.innerHTML = page.items.map(function(r) {
      return '<tr><td>' + dmFmt(r.time) + '</td><td>' + escHtml(r.device_code || ('#' + r.device_id)) + '</td><td>' + escHtml(r.component_name) + '</td><td>' + escHtml(r.value)
        + '</td><td>' + escHtml(r.quality) + '</td><td>' + dmSrcTag(r.source) + '</td><td>' + escHtml(r.source_name || '-') + '</td></tr>';
    }).join('') || '<tr><td colspan="7" style="text-align:center;color:#999">' + L('No matching data', '没有符合条件的数据') + '</td></tr>';
    var from = page.total ? page.offset + 1 : 0, to = Math.min(page.offset + page.limit, page.total);
    document.getElementById('dmHisInfo').textContent = tf('dmPageInfo', from, to, page.total);
    document.getElementById('dmHisPrev').disabled = page.offset <= 0;
    document.getElementById('dmHisNext').disabled = page.offset + page.limit >= page.total;
  }).catch(function(e) { tbody.innerHTML = '<tr><td colspan="7" style="color:#f5222d">' + escHtml(e.message) + '</td></tr>'; });
}
function dmClearHisFilter() { dmHis.external_database_id = null; dmHis.import_id = null; dmHis.label = ''; dmLoadHistory(0); }

function dmExportHistory() {
  if (!dmHis.rows.length) { alert(L('No data on this page', '当前页没有数据')); return; }
  var lines = ['time,device,component,value,quality,source,source_name'].concat(dmHis.rows.map(function(r) {
    return [r.time, r.device_code || r.device_id, r.component_name, r.value, r.quality, r.source, r.source_name || ''].map(function(v) { return '"' + String(v).replace(/"/g, '""') + '"'; }).join(',');
  }));
  var a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob(['\ufeff' + lines.join('\n')], {type: 'text/csv;charset=utf-8'}));
  a.download = 'history_data.csv'; a.click();
}

// ---------- 云数据同步(数据管理内的入口，配置在「云数据」页) ----------
function dmLoadCloud() {
  var tbody = document.getElementById('dmCloudBody');
  Promise.all([
    aimsFetch('/external/databases?limit=200'),
    aimsFetch('/measurements/imports?source=cloud&limit=200').catch(function() { return []; })
  ]).then(function(res) {
    var dbs = res[0] || [], stored = {};
    (res[1] || []).forEach(function(b) { if (b.external_database_id != null) stored[b.external_database_id] = (stored[b.external_database_id] || 0) + b.rows_stored; });
    dbs.forEach(function(r) { dmCloudNames[r.id] = r.name; });
    tbody.innerHTML = dbs.map(function(r) {
      var auto = r.auto_refresh_enabled && r.refresh_interval_minutes ? L('Every ', '每 ') + escHtml(r.refresh_interval_minutes) + L(' min', ' 分钟') : L('Manual only', '仅手动');
      var arg = "{external_database_id:" + Number(r.id) + "}";
      return '<tr><td>' + escHtml(r.id) + '</td><td>' + escHtml(r.name) + '</td><td>' + extTag(r.last_status)
        + (r.last_error ? '<div class="ai-muted" style="max-width:260px">' + escHtml(r.last_error).slice(0, 140) + '</div>' : '')
        + '</td><td>' + extFmt(r.last_synced_at) + '</td><td>' + escHtml(r.last_rows_imported) + '</td><td>' + escHtml((stored[r.id] || 0)) + '</td><td>' + auto
        + '</td><td><button class="btn btn-success" onclick="cloudSync(' + Number(r.id) + ',this,\'dmCloudMsg\')">' + L('Sync Now', '立即同步') + '</button> '
        + '<button class="btn btn-gray" onclick="dmOpenHistory(' + arg + ')">' + L('View Data', '查看数据') + '</button></td></tr>';
    }).join('') || '<tr><td colspan="8" style="text-align:center;color:#999">' + L('No cloud databases configured yet — click “Configure Cloud Sources” at the top right', '尚未配置云数据库 — 点右上角「配置云数据源」') + '</td></tr>';
  }).catch(function(e) {
    tbody.innerHTML = '<tr><td colspan="8" style="color:#f5222d">' + t('backendUnreachable') + escHtml(e.message) + '</td></tr>';
  });
}

