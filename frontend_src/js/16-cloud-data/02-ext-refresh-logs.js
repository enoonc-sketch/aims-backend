function extRefresh(id, btn) { cloudSync(id, btn, 'extRefreshMsg'); }

function extShowLogs(id) {
  var box = document.getElementById('extLogBox');
  aimsFetch('/external/databases/' + id + '/logs?limit=20').then(function(rows) {
    box.innerHTML = '<h4 style="margin:0 0 8px">' + L('Database #' + id + ' — recent fetch logs', '数据库 #' + id + ' 最近抓取记录') + '</h4><div class="table-wrap"><table><thead><tr><th>'
      + [L('Start', '开始'), L('Trigger', '触发'), L('Status', '状态'), L('File', '文件'), L('Downloaded / Imported', '下载/导入'), L('Gaps', '断点'), L('Message', '信息')].join('</th><th>')
      + '</th></tr></thead><tbody>'
      + (rows.map(function(l) {
        return '<tr><td>' + extFmt(l.started_at) + '</td><td>' + escHtml(l.triggered_by) + '</td><td>' + extTag(l.status) + '</td><td>' + escHtml(l.file_name || '-')
          + '</td><td>' + escHtml(l.rows_downloaded) + ' / ' + escHtml(l.rows_imported) + '</td><td>' + escHtml(l.gaps_found) + '</td><td>' + escHtml((l.error_message || '').slice(0, 200)) + '</td></tr>';
      }).join('') || '<tr><td colspan="7" style="text-align:center;color:#999">' + L('No records yet', '暂无记录') + '</td></tr>') + '</tbody></table></div>';
  }).catch(function(e) { box.textContent = e.message; });
}

function extFillDeviceSelect() {
  var sel = document.getElementById('extGapDev');
  if (sel.options.length) return;
  aimsFetch('/devices?limit=200').then(function(rows) {
    sel.innerHTML = '<option value="">' + L('All Devices', '全部设备') + '</option>' + (rows || []).map(function(d) {
      return '<option value="' + escHtml(d.id) + '">' + escHtml(d.device_code) + ' ' + escHtml(d.name) + '</option>';
    }).join('');
  }).catch(function() {});
}

function loadExtGaps() {
  var tbody = document.getElementById('extGapBody');
  var q = '/external/gaps?limit=200';
  var dev = document.getElementById('extGapDev').value;
  if (dev) q += '&device_id=' + dev;
  if (document.getElementById('extGapUnres').checked) q += '&resolved=false';
  aimsFetch(q).then(function(rows) {
    tbody.innerHTML = rows.map(function(g) {
      var cls = g.severity === 'critical' ? 'tr' : g.severity === 'warning' ? 'tw' : 'to';
      return '<tr><td>' + aiDevLink(g.device_id) + '</td><td>' + escHtml(g.component_name) + ' <a href="#" class="ai-link" data-comp="' + escHtml(g.component_name) + '" onclick="dmOpenTrend(' + Number(g.device_id) + ',this.dataset.comp);return false">' + L('View Trend ↗', '看趋势 ↗') + '</a></td><td>' + extFmt(g.gap_start) + '</td><td>' + extFmt(g.gap_end)
        + '</td><td>' + Math.round(g.gap_minutes) + '</td><td><span class="tag ' + cls + '">' + escHtml(g.severity) + '</span></td><td>' + escHtml((g.alarm_id ? '#' + g.alarm_id : '-'))
        + '</td><td>' + (g.resolved ? L('Resolved', '已处理') : '<button class="btn btn-gray" onclick="extResolveGap(' + Number(g.id) + ')">' + L('Mark Resolved', '标记已处理') + '</button>') + '</td></tr>';
    }).join('') || '<tr><td colspan="8" style="text-align:center;color:#999">' + L('No gap records', '没有断点记录') + '</td></tr>';
  }).catch(function(e) { tbody.innerHTML = '<tr><td colspan="8" style="color:#f5222d">' + escHtml(e.message) + '</td></tr>'; });
}

function extResolveGap(id) {
  aimsFetch('/external/gaps/' + id + '/resolve', {method: 'POST'}).then(loadExtGaps).catch(function(e) { alert(e.message); });
}

function extLoadCoverage() {
  var box = document.getElementById('extCovBox');
  var dev = document.getElementById('extGapDev').value;
  var comp = document.getElementById('extGapComp').value.trim();
  if (!dev || !comp) { box.innerHTML = '<span class="ai-muted">' + L('Pick a specific device and enter a component name', '请选择具体设备并填写组分名') + '</span>'; return; }
  var hours = document.getElementById('extGapHours').value || 168;
  var exp = document.getElementById('extGapExp').value || 60;
  Promise.all([
    aimsFetch('/external/coverage?device_id=' + dev + '&component_name=' + encodeURIComponent(comp) + '&hours=' + hours + '&expected_interval_minutes=' + exp),
    aimsFetch('/lab/data-coverage?device_id=' + dev + '&component_name=' + encodeURIComponent(comp))
  ]).then(function(r) {
    var c = r[0], l = r[1];
    var bar = c.coverage_pct >= 95 ? 'pfg' : c.coverage_pct >= 70 ? 'pfy' : 'pfr';
    var html = '<div class="stat-card" style="margin-bottom:8px"><div class="label">' + tf('extCoverageLabel', c.window_hours, c.expected_points, c.actual_points) + '</div>'
      + '<div class="value">' + c.coverage_pct + '%</div><div class="pb" style="margin:8px 0"><div class="' + bar + '" style="width:' + c.coverage_pct + '%"></div></div>'
      + '<div class="ai-muted">' + tf('extGapSummary', c.gap_count, c.longest_gap_minutes) + extFmt(c.last_data_at)
      + (c.currently_stale ? ' <span class="tag tr">' + t('extStale') + '</span>' : '') + '</div></div>';
    html += '<div class="stat-card"><div class="label">' + tf('extLabLinkLabel', l.window_minutes) + '</div><div class="value">'
      + (l.covered_pct != null ? l.covered_count + ' / ' + l.sample_count + L(' (', '（') + l.covered_pct + L('%)', '%）') : L('No lab samples yet', '暂无化验样品')) + '</div>';
    var miss = l.items.filter(function(i) { return !i.covered; });
    if (miss.length) html += '<div class="ai-muted" style="margin-top:6px">' + L('Samples without online data: ', '无在线数据的样品：') + miss.map(function(i) {
      return escHtml(i.sample_no || ('#' + i.sample_id)) + L(' (', '（') + extFmt(i.sampled_at) + (i.explained_by_gap_id ? L(', gap #', '，断点 #') + i.explained_by_gap_id : '') + L(')', '）');
    }).join(L(', ', '、')) + '</div>';
    box.innerHTML = html + '</div>';
  }).catch(function(e) { box.innerHTML = '<span style="color:#f5222d">' + escHtml(e.message) + '</span>'; });
}

