// ===== Demo Data =====
var OPEN_WORK_ORDERS = null;   // 真实工单数（来自 /dashboard/stats）
var devices = [];
var deviceCounter = 0;

function loadDemoData() {
  devices = [];
  deviceCounter = 0;
  var models = ['GC-2000', 'MS-3000', 'IR-1500', 'UV-800', 'FT-2500'];
  var protocols = ['Modbus TCP', 'OPC UA', 'MQTT', 'REST API', 'HART'];
  var statuses = ['online', 'online', 'online', 'online', 'offline', 'warning', 'fault'];
  for (var i = 0; i < 25; i++) {
    deviceCounter++;
    var status = statuses[Math.floor(Math.random() * statuses.length)];
    var health = status === 'online' ? Math.floor(Math.random()*30)+70 : status === 'warning' ? Math.floor(Math.random()*30)+40 : Math.floor(Math.random()*30)+10;
    devices.push({
      id: 'DEV-' + String(deviceCounter).padStart(3,'0'),
      name: 'Analyzer-' + String(i+1).padStart(3,'0'),
      model: models[Math.floor(Math.random()*models.length)],
      protocol: protocols[Math.floor(Math.random()*protocols.length)],
      status: status,
      health: health
    });
  }
  updateStats();
  renderDevices();
  initHealthChart();
  var db = document.getElementById('demoBanner');
  if (db) db.style.display = 'block';
  loadFromDatabase();
}

// Pull real rows from the FastAPI + DB backend and, if reachable, replace the
// local demo arrays with the DB's own devices + dashboard KPIs.
function loadFromDatabase() {
  // 未登录时不发受保护请求：既避免首屏一串 401 控制台噪声，也让"未登录禁止访问
  // 受保护接口"在前端行为上成立（页面照常显示，标注为演示数据）。
  if (!aimsTokens().access) {
    var unauth = document.getElementById('demoBanner');
    if (unauth) unauth.style.display = 'block';
    return;
  }
  aimsFetch('/devices?limit=200').then(function(rows) {
    if (!Array.isArray(rows) || rows.length === 0) return;
    devices = rows.map(function(d) {
      return {
        id: d.device_code || ('DEV-' + d.id),
        name: d.name,
        model: d.model_id ? ('Model #' + d.model_id) : '-',
        protocol: d.protocol || '-',
        status: d.status || 'offline',
        health: Math.round(d.health_score != null ? d.health_score : 0),
        dbId: d.id, location: d.location || null,
        components: (d.components || []).map(function(c) { return c.component_name; })
      };
    });
    renderDevices();
    aiBindDeviceSelects();
    var dbn = document.getElementById('demoBanner');
    if (dbn) dbn.style.display = 'none';
  }).catch(function() { /* backend unreachable — keep demo devices */ });

  aimsFetch('/dashboard/stats').then(function(s) {
    document.getElementById('stat1').textContent = s.total_devices;
    document.getElementById('stat2').textContent = s.online_devices;
    document.getElementById('stat3').textContent = s.warning_devices;
    document.getElementById('stat4').textContent = s.fault_devices;
    if (typeof s.open_work_orders === 'number') OPEN_WORK_ORDERS = s.open_work_orders;
    document.getElementById('stat5').textContent = s.open_work_orders;
  }).catch(function() { /* backend unreachable — keep demo KPIs */ });
}

function updateStats() {
  var online = devices.filter(function(d){return d.status==='online'}).length;
  var alarms = devices.filter(function(d){return d.status==='warning'}).length;
  var faults = devices.filter(function(d){return d.status==='fault'}).length;
  document.getElementById('stat1').textContent = devices.length;
  document.getElementById('stat2').textContent = online;
  document.getElementById('stat3').textContent = alarms;
  document.getElementById('stat4').textContent = faults;
  // 工单数只能来自数据库；未连后端时如实显示"—"，不编造
  var s5 = document.getElementById('stat5');
  if (s5) s5.textContent = (typeof OPEN_WORK_ORDERS === 'number') ? OPEN_WORK_ORDERS : '—';
}

function renderDevices() {
  var tbody = document.getElementById('devBody');
  var html = '';
  devices.forEach(function(d, i) {
    var sc = d.status==='online'?'tg':d.status==='offline'?'to':d.status==='warning'?'tw':'tr';
    var sn = d.status.charAt(0).toUpperCase()+d.status.slice(1);
    var hc = d.health>=80?'pfg':d.health>=50?'pfy':'pfr';
    html += '<tr><td>'+escHtml(d.id)+'</td><td>'+escHtml(d.name)+'</td><td>'+escHtml(d.model)+'</td><td>'+escHtml(d.protocol)+'</td><td><span class="tag '+sc+'">'+escHtml(sn)+'</span></td><td><div class="pb"><div class="'+hc+'" style="width:'+d.health+'%"></div></div> '+d.health+'%</td><td><button class="ai-mini" title="' + L('Ask AI', '问 AI') + '" onclick="aiOpenForIdx('+i+')">\uD83E\uDD16</button></td></tr>';
  });
  tbody.innerHTML = html;
}

function filterDevices() {
  var search = document.getElementById('devSearch').value.toLowerCase();
  var filter = document.getElementById('devFilter').value;
  var rows = document.getElementById('devBody').querySelectorAll('tr');
  rows.forEach(function(row) {
    var text = row.textContent.toLowerCase();
    var match = true;
    if (search && text.indexOf(search) === -1) match = false;
    if (filter) {
      var tag = row.querySelector('.tag');
      if (tag && tag.textContent.toLowerCase().indexOf(filter) === -1) match = false;
    }
    row.style.display = match ? '' : 'none';
  });
}

function openAddDevice() {
  alert('Add Device dialog would open here.');
}

function refreshData() {
  // 先按后端真实数据刷新；后端不可达时才回退到演示数据（并明确标注为演示）
  loadFromDatabase();
  loadGatewaysFromDatabase();
  setTimeout(function() {
    if (devices.length === 0) loadDemoData();
  }, 1500);
}

function exportDevices() {
  var csv = 'ID,Name,Model,Protocol,Status,Health\n';
  devices.forEach(function(d) {
    csv += d.id+','+d.name+','+d.model+','+d.protocol+','+d.status+','+d.health+'\n';
  });
  var blob = new Blob([csv], {type: 'text/csv'});
  var a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = 'devices_export.csv';
  a.click();
}

// ===== Health Chart =====
var healthChartInstance = null;

function initHealthChart() {
  var chartDom = document.getElementById('healthChart');
  if (!chartDom) return;
  
  var canvas = document.createElement('canvas');
  canvas.width = chartDom.clientWidth || 600;
  canvas.height = 300;
  chartDom.innerHTML = '';
  chartDom.appendChild(canvas);
  var ctx = canvas.getContext('2d');
  
  var healthy = devices.filter(function(d){return d.status==='online'}).length;
  var warning = devices.filter(function(d){return d.status==='warning'}).length;
  var fault = devices.filter(function(d){return d.status==='fault'}).length;
  var offline = devices.filter(function(d){return d.status==='offline'}).length;
  
  var data = [{value:healthy,color:'#52c41a',label:'Online'},{value:warning,color:'#faad14',label:'Warning'},{value:fault,color:'#f5222d',label:'Fault'},{value:offline,color:'#888',label:'Offline'}];
  var total = data.reduce(function(s,d){return s+d.value},0)||1;
  
  var cx = canvas.width/2, cy = 120, r = 80;
  var startAngle = -Math.PI/2;
  data.forEach(function(d) {
    var sliceAngle = (d.value/total)*Math.PI*2;
    ctx.beginPath();
    ctx.moveTo(cx,cy);
    ctx.arc(cx,cy,r,startAngle,startAngle+sliceAngle);
    ctx.fillStyle = d.color;
    ctx.fill();
    startAngle += sliceAngle;
  });
  
  var ly = 240;
  data.forEach(function(d,i) {
    var lx = 50 + i*130;
    ctx.fillStyle = d.color;
    ctx.fillRect(lx, ly, 12, 12);
    ctx.fillStyle = '#333';
    ctx.font = '12px sans-serif';
    ctx.fillText(d.label+': '+d.value, lx+16, ly+10);
  });
}

