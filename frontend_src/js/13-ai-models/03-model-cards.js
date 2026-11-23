var AI_KIND_BADGES = {
  ai: {label: 'AI Core (rule/config)', style: 'background:#f0f0f0;color:#666'},
  data: {label: 'Data Analysis', style: 'background:#e6f7ff;color:#1890ff'},
  llm: {label: 'Real Local LLM', style: 'background:#fff1e6;color:#d4622a'},
  embedding: {label: 'Real Embedding Model', style: 'background:#f0ebff;color:#6b3fd4'}
};

function fmtBytes(n) {
  if (!n) return '?';
  if (n > 1e9) return (n/1e9).toFixed(2) + ' GB';
  if (n > 1e6) return (n/1e6).toFixed(1) + ' MB';
  if (n > 1e3) return (n/1e3).toFixed(1) + ' KB';
  return n + ' B';
}

function renderAiModelCards(cores, backendAvailable) {
  var list = document.getElementById('aiModelsList');
  list.innerHTML = '';
  cores.forEach(function(p) {
    var kindInfo = AI_KIND_BADGES[p.kind] || AI_KIND_BADGES.ai;
    var badge = '<span class="tag" style="font-size:11px;' + kindInfo.style + '">' + kindInfo.label + '</span>';
    var dbBadge = p.in_db
      ? '<span class="tag tg" style="font-size:11px">' + (p.kind==='llm'||p.kind==='embedding' ? 'Downloaded' : 'In DB') + '</span>'
      : '<span class="tag to" style="font-size:11px">Not downloaded</span>';
    var activeBadge = p.active ? '<span class="tag" style="font-size:11px;background:#e6ffed;color:#1a8a3d;font-weight:600">● Active</span>' : '';
    var isModel = p.kind === 'llm' || p.kind === 'embedding';
    var specLine = isModel ? [p.params, p.quant, p.engine].filter(Boolean).map(escHtml).join(' · ') : '';
    var meta = p.in_db
      ? ('File: ' + escHtml(p.filename) + ' · ' + fmtBytes(p.size_bytes) + ' · ' + escHtml(p.license || '') + ' · saved ' + (p.downloaded_at ? new Date(p.downloaded_at).toLocaleString() : ''))
      : ('File: ' + escHtml(p.filename) + ' · ~' + fmtBytes(p.size_bytes) + ' to download · ' + escHtml(p.license || ''));
    var card = document.createElement('div');
    card.style.cssText = 'background:#fafafa;border:1px solid #e8e8e8;border-radius:8px;padding:14px;display:flex;flex-direction:column;gap:8px';
    card.innerHTML =
      '<div style="display:flex;justify-content:space-between;align-items:flex-start;gap:6px">' +
        '<strong style="font-size:14px;color:#333">' + escHtml(p.name) + '</strong>' +
        '<span style="display:flex;gap:4px;flex-wrap:wrap;justify-content:flex-end">' + badge + dbBadge + activeBadge + '</span>' +
      '</div>' +
      (specLine ? '<div style="font-size:11px;color:#d4622a;font-weight:600">' + specLine + '</div>' : '') +
      '<div style="font-size:12px;color:#666;flex:1">' + escHtml((p.purpose||'')) + '</div>' +
      '<div style="font-size:11px;color:#999">' + meta + '</div>' +
      '<div style="display:flex;gap:8px;margin-top:4px">' +
        '<button class="btn btn-primary" id="dlbtn-' + escHtml(p.id) + '" style="flex:1;padding:6px 10px;font-size:12px" onclick="downloadAiCore(\'' + jsSq(p.id) + '\', ' + !!backendAvailable + ', ' + !!isModel + ')">' + escHtml((backendAvailable ? (p.in_db ? 'Re-download' : 'Download to DB') : 'Download')) + '</button>' +
        (isModel && p.in_db && !p.active ? '<button class="btn" style="padding:6px 10px;font-size:12px;background:#fff;border:1px solid #1890ff;color:#1890ff" onclick="setActiveAiModel(\'' + jsSq(p.kind) + '\',\'' + jsSq(p.id) + '\')">Set Active</button>' : '') +
        (p.homepage ? '<button class="btn" style="padding:6px 10px;font-size:12px;background:#fff;border:1px solid #d9d9d9" onclick="window.open(\'' + jsSq(p.homepage) + '\',\'_blank\')">' + (isModel ? 'HF Page' : 'CDN') + '</button>' : '') +
      '</div>';
    list.appendChild(card);
  });
}

function setActiveAiModel(kind, id) {
  var status = document.getElementById('aiModelsStatus');
  if (status) status.textContent = 'Switching active ' + kind + ' model...';
  aimsFetch('/ai/models/active', {method: 'POST', body: JSON.stringify({kind: kind, core_id: id}), timeout: 15000})
    .then(function() { refreshAiModels(); })
    .catch(function(err) { if (status) status.textContent = 'Switch failed: ' + err.message; });
}

function downloadAiCore(id, backendAvailable, isModel) {
  var status = document.getElementById('aiModelsStatus');
  if (backendAvailable) {
    var btn = document.getElementById('dlbtn-' + id);
    if (btn) { btn.disabled = true; btn.textContent = 'Downloading…'; }
    if (status) status.textContent = isModel
      ? ('Downloading ' + id + ' — this is a real model file and can take several minutes depending on your connection. Please keep this tab open...')
      : ('Downloading ' + id + ' into the database...');
    // Real LLM/embedding files are large; give the request room to actually finish
    // instead of the default 4s UI timeout.
    aimsFetch('/ai/cores/' + encodeURIComponent(id) + '/download', { method: 'POST', timeout: isModel ? 1800000 : 15000 }).then(function(row) {
      if (status) status.textContent = 'Saved: ' + row.filename + ' (' + fmtBytes(row.size_bytes) + ') at ' + new Date(row.downloaded_at).toLocaleString();
      refreshAiModels();
    }).catch(function(err) {
      if (status) status.textContent = 'Download failed: ' + err.message;
      if (btn) { btn.disabled = false; btn.textContent = 'Download to DB'; }
    });
    return;
  }
  // Offline fallback: no backend reachable, just hand the sample JSON to the browser.
  var pack = AI_CORE_PACKS.find(function(p){ return p.id === id; });
  if (!pack) return;
  if (pack.sample) {
    var blob = new Blob([JSON.stringify(pack.sample, null, 2)], {type: 'application/json'});
    var a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = pack.filename;
    a.click();
    URL.revokeObjectURL(a.href);
    if (status) status.textContent = 'Downloaded: ' + pack.filename + ' (sample pack content, offline mode)';
  } else if (pack.homepage) {
    window.open(pack.homepage, '_blank');
    if (status) status.textContent = 'Opened CDN for ' + pack.filename + ' — backend unreachable, could not save to database.';
  }
}

