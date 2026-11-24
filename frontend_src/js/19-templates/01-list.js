// ==================== Template Center 模板中心（计划书第十二章） ====================
var tplState = {templates: [], categories: [], currentCategory: '', currentId: null, editingId: null, lastPreview: null};

// 分类名是服务端的中文常量（接口与数据库里存的就是它，也是后端判断“怎么应用”的键），
// 所以只在显示时翻译，传给后端、写进 data-cat / option value 的永远是原值。
var TPL_CAT_EN = {
  '仪表管理': 'Instrument Management', '在线分析仪': 'Online Analyzers', '气相色谱仪': 'Gas Chromatographs',
  '设备台账': 'Equipment Ledger', 'TAG 点位': 'TAG Points', '通信配置': 'Communication Config',
  '报警配置': 'Alarm Config', '维护管理': 'Maintenance', '资产管理': 'Asset Management',
  '实验室数据': 'Lab Data', '数据导入': 'Data Import', '数据导出': 'Data Export',
  '报表': 'Reports', '图表': 'Charts', 'AI 分析': 'AI Analysis', 'RAG 知识库': 'RAG Knowledge Base',
  '设备诊断': 'Device Diagnosis', '数据库查询': 'Database Queries', '工作流程': 'Workflows',
  '系统配置': 'System Config'
};
function tplCatLabel(c) { return tplEsc((currentLang === 'en' && TPL_CAT_EN[c]) ? TPL_CAT_EN[c] : c); }
function tplCatOption(c, selected) {
  return '<option value="' + tplEsc(c) + '"' + (selected ? ' selected' : '') + '>' + tplCatLabel(c) + '</option>';
}

function tplOnEnter() { tplLoadCategories(); tplLoad(); }

function tplSwitchTab(tab, btn) {
  document.querySelectorAll('#page-tpl .tc').forEach(function(el){ el.classList.remove('active'); });
  document.querySelectorAll('#page-tpl .tab-btn').forEach(function(b){ b.classList.remove('active'); });
  document.getElementById('tpl-' + tab).classList.add('active');
  if (btn) btn.classList.add('active');
  if (tab === 'logs') tplLoadLogs();
  if (tab === 'list') tplLoad();
}

function tplLoadCategories() {
  var box = document.getElementById('tplCategories');
  aimsFetch('/templates/categories').then(function(d){
    tplState.categories = d.categories || [];
    var html = '<div style="border:1px solid #eee;border-radius:8px;overflow:hidden">';
    html += '<div class="tpl-cat' + (tplState.currentCategory ? '' : ' tpl-cat-active') + '" data-cat="" onclick="tplPickCategory(\'\')">' + L('All Templates', '全部模板') + '</div>';
    tplState.categories.forEach(function(c){
      html += '<div class="tpl-cat' + (c === tplState.currentCategory ? ' tpl-cat-active' : '') + '" data-cat="' + tplEsc(c) + '" onclick="tplPickCategory(\'' + jsSq(c) + '\')">' + tplCatLabel(c) + '</div>';
    });
    html += '</div>';
    if (box) box.innerHTML = html;
  }).catch(function(e){
    // 401 由 aimsFetch 统一弹重新登录提示；这里只渲染分类栏自身的错误
    if (box && e.httpStatus !== 401) box.innerHTML = '<div style="color:#f5222d;font-size:12px">' + L('Failed to load categories: ', '加载分类失败：') + tplEsc(e.message) + '</div>';
  });
}

function tplPickCategory(cat) {
  tplState.currentCategory = cat;
  document.querySelectorAll('.tpl-cat').forEach(function(el){
    el.classList.toggle('tpl-cat-active', el.getAttribute('data-cat') === cat);
  });
  tplLoad();
}

function tplLoad() {
  var box = document.getElementById('tplCards');
  var params = [];
  if (tplState.currentCategory) params.push('category=' + encodeURIComponent(tplState.currentCategory));
  var q = (document.getElementById('tplSearch') || {}).value || '';
  if (q) params.push('q=' + encodeURIComponent(q));
  var src = (document.getElementById('tplSourceFilter') || {}).value || '';
  if (src) params.push('source=' + src);
  var url = '/templates' + (params.length ? '?' + params.join('&') : '');
  aimsFetch(url).then(function(list){
    tplState.templates = list || [];
    if (!tplState.templates.length) {
      box.innerHTML = '<div style="color:#999;padding:24px;text-align:center">' + L('No templates match this filter. Click “Import Templates” or “New Template” to get started.', '该筛选条件下暂无模板。点「导入模板」或「新建模板」开始。') + '</div>';
      return;
    }
    box.innerHTML = tplState.templates.map(function(t){
      var srcBadge = t.source === 'system' ? '<span style="background:#e6f7ff;color:#1890ff;border-radius:4px;padding:1px 6px;font-size:11px">' + L('System', '系统') + '</span>'
        : t.source === 'imported' ? '<span style="background:#fff7e6;color:#fa8c16;border-radius:4px;padding:1px 6px;font-size:11px">' + L('Imported', '导入') + '</span>'
        : '<span style="background:#f6ffed;color:#52c41a;border-radius:4px;padding:1px 6px;font-size:11px">' + L('Mine', '我的') + '</span>';
      return '<div class="card" style="cursor:pointer" onclick="tplShowDetail(' + Number(t.id) + ')">' +
        '<div style="display:flex;justify-content:space-between;align-items:center">' +
        '<b style="font-size:14px">' + tplEsc(t.name) + '</b>' + srcBadge + '</div>' +
        '<div style="color:#888;font-size:12px;margin:6px 0">' + tplCatLabel(t.category) + ' · v' + escHtml(t.current_version) +
        (t.is_default ? ' · <span style="color:#fa8c16">' + L('Default', '默认') + '</span>' : '') +
        (t.is_favorite ? ' · <span style="color:#faad14">★</span>' : '') + '</div>' +
        '<div style="font-size:12px;color:#666;height:32px;overflow:hidden">' + tplEsc(t.description || '') + '</div>' +
        '<div style="font-size:11px;color:#aaa;margin-top:6px">' + L('Author: ', '作者：') + tplEsc(t.author || '-') + '</div>' +
        '</div>';
    }).join('');
  }).catch(function(e){
    if (e && e.httpStatus === 401) {
      // 登录失效/未登录：给出明确的重新认证入口，而不是一句英文报错
      box.innerHTML = '<div style="padding:16px;color:#a8071a;background:#fff2f0;border:1px solid #ffa39e;border-radius:8px">' +
        '<b>' + L('Your session has expired; templates cannot be loaded.', '登录已失效，无法加载模板。') + '</b><br><span style="font-size:12px">' + L('Please sign in again and retry (signing in does not affect saved templates or data).', '请重新登录后重试（登录不会影响已保存的模板与数据）。') + '</span><br>' +
        '<button class="btn btn-primary" style="margin-top:8px" onclick="aimsGoToLogin()">' + L('Sign in', '去登录') + '</button> ' +
        '<button class="btn btn-gray" style="margin-top:8px" onclick="tplLoad()">' + L('Retry', '重试') + '</button></div>';
      return;
    }
    box.innerHTML = '<div style="color:#f5222d;padding:16px">' + L('Load failed: ', '加载失败：') + tplEsc(e && e.message) + '</div>';
  });
}

function tplEsc(x) { return String(x == null ? '' : x).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;'); }

function tplShowDetail(id) {
  tplState.currentId = id;
  aimsFetch('/templates/' + id).then(function(t){
    var d = document.getElementById('tplDetail');
    d.style.display = 'block';
    var catBtns = '';
    d.innerHTML =
      '<div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:10px">' +
      '<b style="font-size:16px">' + tplEsc(t.name) + '</b>' +
      '<div>' +
      '<button class="btn btn-primary" onclick="tplApply(' + Number(t.id) + ')">' + L('Apply Template', '应用模板') + '</button> ' +
      '<button class="btn btn-success" onclick="tplEdit(' + Number(t.id) + ')">' + L('Edit', '编辑') + '</button> ' +
      '<button class="btn btn-gray" onclick="tplDuplicate(' + Number(t.id) + ')">' + L('Duplicate', '复制') + '</button> ' +
      '<button class="btn btn-gray" onclick="tplDownload(' + Number(t.id) + ')">' + L('Export .aimstpl', '导出 .aimstpl') + '</button> ' +
      '<button class="btn btn-warning" onclick="tplToggleFav(' + Number(t.id) + ')">' + L('Favorite', '收藏') + '</button> ' +
      '<button class="btn btn-danger" onclick="tplDelete(' + Number(t.id) + ')">' + L('Delete', '删除') + '</button>' +
      '</div></div>' +
      '<div style="font-size:12px;color:#666;margin-bottom:8px">' + L('Category: ', '分类：') + tplCatLabel(t.category) + L(' · Version: v', ' · 版本：v') + escHtml(t.current_version) +
      L(' · Source: ', ' · 来源：') + escHtml(t.source) + L(' · Author: ', ' · 作者：') + tplEsc(t.author || '-') + ' · UID: <code>' + tplEsc(t.template_uid) + '</code></div>' +
      '<div style="font-size:13px;margin-bottom:8px">' + tplEsc(t.description || L('(no description)', '（无描述）')) + '</div>' +
      '<details style="margin:10px 0"><summary style="cursor:pointer;font-weight:bold">' + L('Version history (click to expand / roll back)', '版本历史（点击展开/回退）') + '</summary><div id="tplVersions" style="margin-top:8px">' + L('Loading…', '加载中…') + '</div></details>' +
      '<details open><summary style="cursor:pointer;font-weight:bold">' + L('Template body (template.json, current version)', '模板正文（template.json，当前版本）') + '</summary>' +
      '<pre style="background:#fff;border:1px solid #eee;border-radius:6px;padding:12px;font-size:11px;overflow:auto;max-height:300px">' + tplEsc(JSON.stringify(t.content, null, 2)) + '</pre></details>';
    tplLoadVersions(id);
  }).catch(function(e){ alert(L('Failed to load template details: ', '加载模板详情失败：') + e.message); });
}

