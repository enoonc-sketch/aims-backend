// ===== Knowledge Base =====
function switchKbTab(tab, btn) {
  document.querySelectorAll('#page-know .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-know .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('kb-'+tab).classList.add('active');
}


// Pull real knowledge documents (e.g. just imported) so the Upload tab shows
// what's actually in the DB, not just the import status message.
function loadKnowledgeDocsFromDatabase() {
  var el = document.getElementById('kbDocList');
  if (!el) return;
  aimsFetch('/knowledge/documents?limit=50').then(function(rows) {
    if (!Array.isArray(rows)) return;
    el.innerHTML = '<div style="font-size:13px;color:#999;margin-bottom:8px">' + L('Imported documents (', '已导入文档（共') + escHtml(rows.length) + L('):', '篇）：') + '</div>'
      + rows.map(function(d) {
          return '<div class="knowledge-item"><h4>' + escHtml(d.title) + '</h4><p style="color:#999;font-size:12px">' + escHtml((d.doc_type || '-')) + ' · ' + escHtml((d.status || '')) + '</p></div>';
        }).join('');
  }).catch(function() { /* backend unreachable */ });
}

// ===== Maintenance =====
function switchMaintTab(tab, btn) {
  document.querySelectorAll('#page-maint .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-maint .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('maint-'+tab).classList.add('active');
  if (tab === 'mwin') mwLoad();
}

function handleFaultPdf(input) {
  var file = input.files[0];
  if (!file) return;
  var box = document.getElementById('pdfAnalysis');
  box.innerHTML = '<div class="ai-muted">' + L('Parsing PDF… (', '正在解析 PDF…（') + escHtml(file.name) + L(')', '）') + '</div>';
  aimsUpload('/maintenance/fault-pdf/analyze', file).then(function(r) {
    var html = '';
    html += '<div class="alert-item alert-normal"><strong>' + escHtml(r.filename) + '</strong> — ' + L('', '共 ') + r.pages + L(' pages, ', ' 页，提取文本 ') + r.chars + L(' characters extracted', ' 字符')
      + (r.tags && r.tags.length ? L(' · Tags: ', ' · 位号: ') + r.tags.map(escHtml).join(', ') : '') + '</div>';
    if (r.patterns && r.patterns.length) {
      html += '<div class="table-wrap" style="margin-top:12px"><table><thead><tr><th>' + L('Matched Line', '命中行') + '</th><th>' + L('Keyword', '关键词') + '</th><th>' + L('Alarm Code', '报警码') + '</th><th>' + L('Measured Value', '测量值') + '</th></tr></thead><tbody>'
        + r.patterns.map(function(p) {
            return '<tr><td style="max-width:380px;word-break:break-all">' + escHtml(p.line) + '</td>'
              + '<td>' + (p.keywords || []).map(function(k){return '<span class="tag tw">' + escHtml(k) + '</span>';}).join(' ') + '</td>'
              + '<td>' + escHtml((p.codes || []).join(', ') || '-') + '</td>'
              + '<td>' + escHtml((p.values || []).join(', ') || '-') + '</td></tr>';
          }).join('') + '</tbody></table></div>';
    } else {
      html += '<div class="alert-item alert-warning" style="margin-top:12px">' + L('No fault keywords matched (text was extracted, but this may not be a fault report)', '未在文本中匹配到故障关键词（文本已提取，但可能不是故障报告）') + '</div>';
    }
    if (r.diagnosis_suggestions && r.diagnosis_suggestions.length) {
      html += '<h4 style="margin:16px 0 8px">' + L('Candidate diagnoses (rule-pack suggestions, for reference only)', '候选诊断（规则包建议，仅供参考）') + '</h4>';
      html += r.diagnosis_suggestions.map(function(d) {
        var rule = d.rule || {};
        var txt = rule.diagnosis || rule.summary || rule.advice || JSON.stringify(rule).slice(0, 300);
        return '<div class="alert-item alert-normal"><strong>' + escHtml(d.trigger) + '</strong>: ' + escHtml(txt) + '</div>';
      }).join('');
    }
    if (r.warnings && r.warnings.length) {
      html += '<div style="font-size:12px;color:#c07a00;margin-top:8px">' + r.warnings.map(escHtml).join('<br>') + '</div>';
    }
    html += '<div style="font-size:12px;color:#999;margin-top:10px">' + escHtml(r.note || '') + '</div>';
    if (r.text_excerpt) {
      html += '<details style="margin-top:10px"><summary style="cursor:pointer;font-size:12px;color:#666">' + L('View extracted text (first 4000 characters)', '查看提取的文本（前 4000 字符）') + '</summary>'
        + '<pre style="white-space:pre-wrap;font-size:12px;background:#fafafa;padding:10px;border-radius:6px;max-height:320px;overflow:auto">' + escHtml(r.text_excerpt) + '</pre></details>';
    }
    box.innerHTML = html;
  }).catch(function(e) {
    box.innerHTML = '<div class="alert-item alert-critical">' + L('Parsing failed: ', '解析失败：') + escHtml(e.message || e) + '</div>';
  });
}

// Pull real work orders (e.g. just imported, or auto-created by an alarm)
// into the 批量导入 tab's table.
function loadWorkOrdersFromDatabase() {
  var tbody = document.getElementById('woBody');
  if (!tbody) return;
  aimsFetch('/maintenance/work-orders?limit=100').then(function(rows) {
    if (!Array.isArray(rows)) return;
    tbody.innerHTML = rows.map(function(w) {
      return '<tr><td>#' + escHtml(w.id) + '</td><td>' + escHtml(w.title) + '</td><td>' + escHtml(w.order_type) + '</td><td>' + escHtml(w.priority) + '</td><td>' + escHtml(w.status) + '</td><td>' + escHtml((w.due_date || '-')) + '</td><td>' + aiDevLink(w.device_id) + '</td></tr>';
    }).join('') || '<tr><td colspan="7" style="text-align:center;color:#999">No work orders yet</td></tr>';
  }).catch(function() { /* backend unreachable */ });
}

// ===== Assets =====
var assets = [
  {id:'AST-001',name:'GC-2000 Chromatograph',type:'Gas Chromatograph',location:'Plant A',status:'Active',installDate:'2023-01-15'},
  {id:'AST-002',name:'MS-3000 Mass Spec',type:'Mass Spectrometer',location:'Plant B',status:'Active',installDate:'2023-03-20'},
  {id:'AST-003',name:'IR-1500 IR Analyzer',type:'Infrared Analyzer',location:'Plant A',status:'Maintenance',installDate:'2022-11-10'}
];

function renderAssets() {
  var tbody = document.getElementById('assetBody');
  tbody.innerHTML = '';
  assets.forEach(function(a) {
    var sc = (a.status==='Active'||a.status==='in_use')?'tg':'tw';
    tbody.innerHTML += '<tr><td>'+escHtml(a.id)+'</td><td>'+escHtml(a.name)+'</td><td>'+escHtml(a.type)+'</td><td>'+(a.deviceId != null ? aiDevLink(a.deviceId) : escHtml(a.location))+'</td><td><span class="tag '+sc+'">'+escHtml(a.status)+'</span></td><td>'+escHtml(a.installDate)+'</td></tr>';
  });
}

// Pull real asset rows (e.g. just imported) and replace the local demo array.
function loadAssetsFromDatabase() {
  aimsFetch('/assets?limit=200').then(function(rows) {
    if (!Array.isArray(rows) || rows.length === 0) return;
    assets = rows.map(function(a) {
      return {
        id: a.asset_code,
        name: a.name,
        type: a.category || '-',
        location: a.device_id ? ('Device #' + a.device_id) : '-',
        deviceId: a.device_id || null,
        status: a.status || 'in_use',
        installDate: a.purchase_date || '-'
      };
    });
    renderAssets();
  }).catch(function() { /* backend unreachable — keep demo assets */ });
}

// ===== Lab =====
function switchLabTab(tab, btn) {
  document.querySelectorAll('#page-lab .tab-btn').forEach(function(b){b.classList.remove('active')});
  document.querySelectorAll('#page-lab .tc').forEach(function(c){c.classList.remove('active')});
  btn.classList.add('active');
  document.getElementById('lab-'+tab).classList.add('active');
}

// Pull real lab samples (e.g. just imported) into the 批量导入 tab's table.
function loadLabSamplesFromDatabase() {
  var tbody = document.getElementById('labSampleBody');
  if (!tbody) return;
  aimsFetch('/lab/samples?limit=100').then(function(rows) {
    if (!Array.isArray(rows)) return;
    tbody.innerHTML = rows.map(function(s) {
      return '<tr><td>' + aiDevLink(s.device_id) + '</td><td>' + escHtml((s.component_name || '-'))
        + '</td><td>' + escHtml((s.lab_value != null ? s.lab_value : '-')) + '</td><td>' + escHtml((s.online_value != null ? s.online_value : '-'))
        + '</td><td>' + escHtml((s.sampled_at || '-')) + '</td></tr>';
    }).join('') || '<tr><td colspan="5" style="text-align:center;color:#999">No samples yet</td></tr>';
  }).catch(function() { /* backend unreachable */ });
}


