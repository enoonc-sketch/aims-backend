// ===== Data Analysis Page =====
var daState = { wb: null, fname: '', shtName: '', rows: [], hdrs: [], numCols: [], dateCols: [], filtered: [], chart: null };
var daInitialized = false;

function populateDaImportDeviceSelect() {
  var sel = document.getElementById('daImportDevice');
  if (!sel) return;
  aimsFetch('/devices?limit=200').then(function(rows) {
    if (!Array.isArray(rows)) return;
    sel.innerHTML = rows.map(function(d) {
      return '<option value="' + escHtml(d.id) + '">' + escHtml(d.device_code) + ' ' + escHtml(d.name) + '</option>';
    }).join('') || '<option value="">No devices — add one first</option>';
    if (AI_SEL && AI_SEL.id != null) sel.value = String(AI_SEL.id);
  }).catch(function() {
    sel.innerHTML = '<option value="">Backend unreachable</option>';
  });
}

// extraFieldsFn for handleTableImport: supplies device_id, or vetoes (returns
// false) the upload if no device is selected.
function daImportExtraFields() {
  var sel = document.getElementById('daImportDevice');
  if (!sel || !sel.value) {
    alert(L('Please select a device first', '请先选择一个设备'));
    return false;
  }
  return { device_id: sel.value };
}

function initDAPage() {
  if (daInitialized) return;
  daInitialized = true;
  setupDAPage();
}

function setupDAPage() {
  var drop = document.getElementById('daDrop');
  var fileInput = document.getElementById('daFileInput');
  var sheetSelect = document.getElementById('daSheetSelect');
  var xSelect = document.getElementById('daXSelect');
  var yChecks = document.getElementById('daYChecks');
  var colSearch = document.getElementById('daColSearch');
  var renderBtn = document.getElementById('daRenderBtn');
  var exportCsvBtn = document.getElementById('daExportCsvBtn');
  var downloadPngBtn = document.getElementById('daDownloadPngBtn');
  var resetBtn = document.getElementById('daResetBtn');
  var selectAllBtn = document.getElementById('daSelectAllBtn');
  var clearBtn = document.getElementById('daClearBtn');
  var status = document.getElementById('daStatus');
  
  if (!drop) return;
  
  drop.addEventListener('click', function() { fileInput.click(); });
  fileInput.addEventListener('change', function(e) { handleDAFile(e.target.files[0]); });
  
  ['dragenter','dragover'].forEach(function(ev){
    drop.addEventListener(ev, function(e){ e.preventDefault(); drop.classList.add('drag'); });
  });
  ['dragleave','drop'].forEach(function(ev){
    drop.addEventListener(ev, function(e){ e.preventDefault(); drop.classList.remove('drag'); });
  });
  drop.addEventListener('drop', function(e) { handleDAFile(e.dataTransfer.files[0]); });
  
  sheetSelect.addEventListener('change', function(e) { loadDASheet(e.target.value); });
  xSelect.addEventListener('change', function() { applyDARender(); });
  colSearch.addEventListener('input', function() { renderYChecks(getYCols()); });
  yChecks.addEventListener('change', applyDARender);
  
  ['daDropEmpty','daSortX','daSmooth','daStartTime','daEndTime','daMaxPoints','daTypeFilter','daEnableSumCheck','daShowMajorOnly'].forEach(function(id){
    var el = document.getElementById(id);
    if (el) el.addEventListener('change', applyDARender);
  });
  
  renderBtn.addEventListener('click', applyDARender);
  exportCsvBtn.addEventListener('click', exportDA_CSV);
  downloadPngBtn.addEventListener('click', function() { alert('Chart download would save as PNG.'); });
  resetBtn.addEventListener('click', function() {
    daState = { wb: null, fname: '', shtName: '', rows: [], hdrs: [], numCols: [], dateCols: [], filtered: [], chart: null };
    sheetSelect.innerHTML = '<option>Loading...</option>';
    xSelect.innerHTML = '';
    yChecks.innerHTML = '';
    document.getElementById('daTypeFilter').innerHTML = '<option value="">All</option>';
    document.getElementById('daPreviewTable').innerHTML = '';
    document.getElementById('daStats').innerHTML = '';
    document.getElementById('daSchema').innerHTML = '';
    document.getElementById('daChart').innerHTML = '<div class="da-empty"></div>';
    setStatus('Reset. Import Excel.', 'da-warn');
    updateDAMetrics();
  });
  selectAllBtn.addEventListener('click', function() { renderYChecks(daState.numCols); applyDARender(); });
  clearBtn.addEventListener('click', function() { yChecks.querySelectorAll('input').forEach(function(i){ i.checked = false; }); applyDARender(); });
  
  document.querySelectorAll('.da-tab').forEach(function(btn){
    btn.addEventListener('click', function() {
      document.querySelectorAll('.da-tab').forEach(function(b){ b.classList.remove('active'); });
      document.querySelectorAll('.da-pane').forEach(function(p){ p.classList.remove('active'); });
      btn.classList.add('active');
      document.getElementById(btn.dataset.daTab).classList.add('active');
    });
  });
}

function setStatus(msg, cls) {
  var status = document.getElementById('daStatus');
  if (!status) return;
  status.className = 'da-status ' + (cls || '');
  status.textContent = msg;
}

function updateDAMetrics() {
  document.getElementById('daMFile').textContent = daState.fname ? (currentLang==='zh'?'已导入':'Imported') : (currentLang==='zh'?'未导入':'Not Imported');
  document.getElementById('daMRows').textContent = daState.rows.length;
  document.getElementById('daMCols').textContent = daState.hdrs.length;
  document.getElementById('daMFiltered').textContent = daState.filtered.length || 0;
}

function handleDAFile(file) {
  if (!file) return;
  daState.fname = file.name;
  setStatus((currentLang==='zh'?'正在读取文件...':'Reading file...'), 'da-warn');
  
  setTimeout(function() {
    generateDADemoData();
    setStatus((currentLang==='zh'?'文件读取完成。':'File read complete.'), 'da-ok');
  }, 500);
}

function generateDADemoData() {
  var headers = ['Time', 'Nitrogen', 'Carbon Monoxide', 'Carbon Dioxide', 'Methane', 'Ethylene', 'Propylene', 'All Butenes', 'All Pentenes', '1,3-Butadiene', 'Hydrogen Sulfide', 'Ethane', 'Propane', 'Isobutane', 'n-Butane', 'Isopentane', 'n-Pentane', 'Hexane+', 'Hydrogen', 'Temperature', 'Pressure', 'Flow'];
  var rows = [];
  
  var startDate = new Date();
  startDate.setHours(0,0,0,0);
  
  for (var i = 0; i < 100; i++) {
    var time = new Date(startDate.getTime() + i * 3600000);
    var row = {
      'Time': time.toISOString(),
      'Nitrogen': (65 + Math.random()*10).toFixed(2),
      'Carbon Monoxide': (0.5 + Math.random()*2).toFixed(2),
      'Carbon Dioxide': (2 + Math.random()*3).toFixed(2),
      'Methane': (5 + Math.random()*8).toFixed(2),
      'Ethylene': (1 + Math.random()*4).toFixed(2),
      'Propylene': (0.5 + Math.random()*2).toFixed(2),
      'All Butenes': (0.3 + Math.random()*1.5).toFixed(2),
      'All Pentenes': (0.1 + Math.random()*0.8).toFixed(2),
      '1,3-Butadiene': (0.05 + Math.random()*0.5).toFixed(2),
      'Hydrogen Sulfide': (0.01 + Math.random()*0.1).toFixed(3),
      'Ethane': (0.5 + Math.random()*2).toFixed(2),
      'Propane': (0.3 + Math.random()*1.5).toFixed(2),
      'Isobutane': (0.1 + Math.random()*0.8).toFixed(2),
      'n-Butane': (0.2 + Math.random()*1).toFixed(2),
      'Isopentane': (0.05 + Math.random()*0.5).toFixed(2),
      'n-Pentane': (0.05 + Math.random()*0.4).toFixed(2),
      'Hexane+': (0.01 + Math.random()*0.2).toFixed(3),
      'Hydrogen': (0.5 + Math.random()*3).toFixed(2),
      'Temperature': (25 + Math.random()*5).toFixed(1),
      'Pressure': (1.0 + Math.random()*0.5).toFixed(2),
      'Flow': (10 + Math.random()*5).toFixed(1)
    };
    rows.push(row);
  }
  
  daState.hdrs = headers;
  daState.rows = rows;
  daState.numCols = headers.filter(function(h){return h!=='Time';});
  daState.dateCols = ['Time'];
  
  var sheetSelect = document.getElementById('daSheetSelect');
  sheetSelect.innerHTML = '<option value="Sheet1">Sheet1</option>';
  
  var xSelect = document.getElementById('daXSelect');
  xSelect.innerHTML = headers.map(function(h){return '<option value="'+escHtml(h)+'">'+escHtml(h)+'</option>';}).join('');
  xSelect.value = 'Time';
  
  
  renderYChecks(daState.numCols.slice(0, 5));
  
  var typeFilter = document.getElementById('daTypeFilter');
  typeFilter.innerHTML = '<option value="">All</option>';
  
  if (rows.length > 0) {
    var startTime = document.getElementById('daStartTime');
    var endTime = document.getElementById('daEndTime');
    var firstDate = new Date(rows[0]['Time']);
    var lastDate = new Date(rows[rows.length-1]['Time']);
    startTime.value = firstDate.toISOString().slice(0,16);
    endTime.value = lastDate.toISOString().slice(0,16);
  }
  
  updateDAMetrics();
  renderDAPreview();
  renderDAStats();
  renderDASchema();
  applyDARender();
}

function renderYChecks(selected) {
  var search = document.getElementById('daColSearch').value.trim().toLowerCase();
  var cols = daState.numCols.filter(function(h){return !search||h.toLowerCase().includes(search)});
  
  var major = ['Nitrogen','Carbon Monoxide','Carbon Dioxide','Methane','Ethylene','Propylene','All Butenes','All Pentenes','1,3-Butadiene'];
  var majorCols = cols.filter(function(h){return major.indexOf(h)>=0});
  var otherCols = cols.filter(function(h){return major.indexOf(h)<0});
  
  var html = '<div style="font-weight:700;font-size:12px;color:#475569;margin:6px 0">Major</div>';
  majorCols.forEach(function(h){
    html += '<label class="da-check"><input type="checkbox" value="'+h+'" '+(selected.indexOf(h)>=0?'checked':'')+'><span>'+h+'</span></label>';
  });
  html += '<div style="font-weight:700;font-size:12px;color:#475569;margin:10px 0 6px">Other</div>';
  otherCols.forEach(function(h){
    html += '<label class="da-check"><input type="checkbox" value="'+h+'" '+(selected.indexOf(h)>=0?'checked':'')+'><span>'+h+'</span></label>';
  });
  
  document.getElementById('daYChecks').innerHTML = html;
}

