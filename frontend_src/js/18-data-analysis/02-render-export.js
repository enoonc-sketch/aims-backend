function getYCols() {
  var res = [];
  var checks = document.getElementById('daYChecks').querySelectorAll('input:checked');
  checks.forEach(function(i){res.push(i.value)});
  return res;
}

function applyDARender() {
  var x = document.getElementById('daXSelect').value;
  var ys = getYCols();
  var rows = daState.rows.slice();
  
  var typeVal = document.getElementById('daTypeFilter').value;
  if (typeVal) {
    rows = rows.filter(function(r){return String(r[typeVal])===String(typeVal)});
  }
  
  var startTime = document.getElementById('daStartTime').value;
  var endTime = document.getElementById('daEndTime').value;
  if (startTime || endTime) {
    var st = startTime ? new Date(startTime) : null;
    var et = endTime ? new Date(endTime) : null;
    rows = rows.filter(function(r){
      var d = new Date(r[x]);
      if (!d) return true;
      return (!st||d>=st)&&(!et||d<=et);
    });
  }
  
  if (document.getElementById('daDropEmpty').checked && ys.length) {
    rows = rows.filter(function(r){return ys.some(function(y){return !isNaN(parseFloat(r[y]))})});
  }
  
  if (document.getElementById('daSortX').checked) {
    rows.sort(function(a,b){
      var da = new Date(a[x]), db = new Date(b[x]);
      if (da && db) return da - db;
      return String(a[x]).localeCompare(String(b[x]));
    });
  }
  
  daState.filtered = rows;
  updateDAMetrics();
  renderDAChart(ys);
  renderDAPreview();
  renderDAStats();
}

function renderDAChart(ys) {
  var chartDom = document.getElementById('daChart');
  if (!ys.length) {
    chartDom.innerHTML = '<div class="da-empty">Please select curve fields.</div>';
    return;
  }
  
  var canvas = document.createElement('canvas');
  canvas.width = chartDom.clientWidth || 800;
  canvas.height = 400;
  chartDom.innerHTML = '';
  chartDom.appendChild(canvas);
  var ctx = canvas.getContext('2d');
  
  var rows = daState.filtered.slice(0, 300);
  if (rows.length === 0) {
    chartDom.innerHTML = '<div class="da-empty">No data after filtering.</div>';
    return;
  }
  
  var colors = ['#2563eb','#059669','#f59e0b','#dc2626','#7c3aed','#0891b2','#db2777','#65a30d','#9333ea','#ea580c'];
  
  ctx.strokeStyle = '#e0e0e0';
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(60, 20);
  ctx.lineTo(60, 350);
  ctx.lineTo(760, 350);
  ctx.stroke();
  
  ctx.fillStyle = '#666';
  ctx.font = '11px sans-serif';
  ctx.fillText('Time', 380, 390);
  
  ys.forEach(function(y, idx) {
    ctx.strokeStyle = colors[idx % colors.length];
    ctx.lineWidth = 2;
    ctx.beginPath();
    
    rows.forEach(function(r, i) {
      var val = parseFloat(r[y]);
      if (isNaN(val)) return;
      var x = 60 + (i / (rows.length-1)) * 700;
      var yMin = 0, yMax = 100;
      var yVal = 350 - ((val - yMin) / (yMax - yMin)) * 330;
      
      if (i === 0) ctx.moveTo(x, yVal);
      else ctx.lineTo(x, yVal);
    });
    ctx.stroke();
  });
  
  var ly = 10;
  ys.forEach(function(y, idx) {
    ctx.fillStyle = colors[idx % colors.length];
    ctx.fillRect(60 + idx * 100, ly, 12, 12);
    ctx.fillStyle = '#333';
    ctx.font = '11px sans-serif';
    ctx.fillText(y, 76 + idx * 100, ly + 10);
  });
}

function renderDAPreview() {
  var table = document.getElementById('daPreviewTable');
  if (!daState.hdrs.length) {
    table.innerHTML = '<p style="text-align:center;padding:40px;color:#999">No data</p>';
    return;
  }
  
  var rows = daState.filtered.length ? daState.filtered : daState.rows.slice(0, 80);
  var showSum = document.getElementById('daEnableSumCheck').checked;
  
  var html = '<table><thead><tr>';
  daState.hdrs.forEach(function(h){html+='<th>'+h+'</th>'});
  if (showSum) html += '<th>Sum</th>';
  html += '</tr></thead><tbody>';
  
  rows.forEach(function(r) {
    html += '<tr>';
    daState.hdrs.forEach(function(h){
      html += '<td>' + (r[h] !== undefined ? r[h] : '') + '</td>';
    });
    if (showSum) {
      var sum = 0, count = 0;
      var majorComps = ['Nitrogen','Carbon Monoxide','Carbon Dioxide','Methane','Ethylene','Propylene','All Butenes','All Pentenes','1,3-Butadiene','Hydrogen Sulfide','Ethane','Propane','Isobutane','n-Butane','Isopentane','n-Pentane','Hexane+','Hydrogen'];
      majorComps.forEach(function(c){
        var v = parseFloat(r[c]);
        if (!isNaN(v) && v > 0) { sum += v; count++; }
      });
      var isValid = !isNaN(sum) && sum >= 99 && sum <= 104;
      var clr = isValid ? '#059669' : '#dc2626';
      var bg = isValid ? '#ecfdf5' : '#fef2f2';
      html += '<td style="color:'+clr+';background:'+bg+';font-weight:700">' + (isNaN(sum) ? 'N/A' : sum.toFixed(3)+'%') + '</td>';
    }
    html += '</tr>';
  });
  
  html += '</tbody></table>';
  table.innerHTML = html;
}

function renderDAStats() {
  var ys = getYCols();
  if (!ys.length) {
    document.getElementById('daStats').innerHTML = '<div class="da-empty">Select curve fields.</div>';
    return;
  }
  
  var rows = daState.filtered.length ? daState.filtered : daState.rows;
  var statsHtml = '';
  
  ys.forEach(function(y) {
    var nums = rows.map(function(r){return parseFloat(r[y])}).filter(function(n){return !isNaN(n)});
    if (!nums.length) return;
    
    var n = nums.length;
    var sum = nums.reduce(function(a,b){return a+b},0);
    var avg = sum / n;
    var min = Math.min.apply(null, nums);
    var max = Math.max.apply(null, nums);
    var sd = Math.sqrt(nums.reduce(function(a,b){return a+(b-avg)*(b-avg)},0)/n);
    var cv = n > 0 ? sd / Math.abs(avg) * 100 : 0;
    
    statsHtml += '<div class="da-statcard"><h3>'+escHtml(y)+'</h3>';
    statsHtml += '<div class="da-statline"><span>Count</span><b>'+escHtml(n)+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Average</span><b>'+avg.toFixed(4)+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Std Dev</span><b>'+sd.toFixed(4)+'</b></div>';
    statsHtml += '<div class="da-statline"><span>CV%</span><b>'+cv.toFixed(2)+'%</b></div>';
    statsHtml += '<div class="da-statline"><span>Min</span><b>'+min.toFixed(4)+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Max</span><b>'+max.toFixed(4)+'</b></div>';
    statsHtml += '</div>';
  });
  
  var showSum = document.getElementById('daEnableSumCheck').checked;
  if (showSum) {
    var sums = rows.map(function(r){
      var s = 0, c = 0;
      var comps = ['Nitrogen','Carbon Monoxide','Carbon Dioxide','Methane','Ethylene','Propylene','All Butenes','All Pentenes','1,3-Butadiene','Hydrogen Sulfide','Ethane','Propane','Isobutane','n-Butane','Isopentane','n-Pentane','Hexane+','Hydrogen'];
      comps.forEach(function(comp){var v=parseFloat(r[comp]);if(!isNaN(v)&&v>0){s+=v;c++}});
      return c>0?s:NaN;
    }).filter(function(n){return !isNaN(n)});
    
    var normal = sums.filter(function(s){return s>=99&&s<=104}).length;
    var abnormal = sums.length - normal;
    var normalPct = sums.length ? (normal/sums.length*100).toFixed(1) : 0;
    
    statsHtml += '<div class="da-statcard" style="border:2px solid #2563eb;background:#eff6ff"><h3>Component Sum Stats</h3>';
    statsHtml += '<div class="da-statline"><span>Total Rows</span><b>'+rows.length+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Valid Sums</span><b>'+sums.length+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Normal(99-104%)</span><b>'+normal+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Abnormal</span><b>'+abnormal+'</b></div>';
    statsHtml += '<div class="da-statline"><span>Normal Rate</span><b>'+normalPct+'%</b></div>';
    statsHtml += '</div>';
  }
  
  document.getElementById('daStats').innerHTML = statsHtml;
}

function renderDASchema() {
  if (!daState.hdrs.length) {
    document.getElementById('daSchema').innerHTML = '<div class="da-empty">No fields</div>';
    return;
  }
  
  var html = '';
  daState.hdrs.forEach(function(h) {
    var sample = daState.rows.slice(0,3).map(function(r){return r[h]}).filter(Boolean).join(' / ');
    var type = daState.numCols.indexOf(h)>=0?'Numeric':(daState.dateCols.indexOf(h)>=0?'Date':'Text');
    var empty = daState.rows.filter(function(r){return r[h]===''||r[h]===null||r[h]===undefined}).length;
    
    html += '<div class="da-statcard"><h3>'+h+'</h3>';
    html += '<div class="da-pillbox"><span class="da-pill" style="background:#e6f7ff;border-color:#91d5ff;color:#1890ff">'+type+'</span><span class="da-pill" style="background:#f5f5f5;border-color:#d9d9d9;color:#666">Empty: '+empty+'</span></div>';
    html += '<div style="font-size:11px;color:#999;margin-top:8px">Sample: '+sample+'</div>';
    html += '</div>';
  });
  
  document.getElementById('daSchema').innerHTML = html;
}

function exportDA_CSV() {
  if (!daState.filtered.length) {
    alert('No data to export.');
    return;
  }
  
  var csv = '\ufeff' + daState.hdrs.join(',') + '\n';
  daState.filtered.forEach(function(r) {
    csv += daState.hdrs.map(function(h){return '"'+(r[h]||'')+'"'}).join(',') + '\n';
  });
  
  var blob = new Blob([csv], {type: 'text/csv;charset=utf-8'});
  var a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = 'data_analysis_export.csv';
  a.click();
  URL.revokeObjectURL(a.href);
}


