var _i18nIdx = null;
var _i18nNodes = [];
function _i18nNorm(s) { return String(s).replace(/\s+/g, ' ').trim(); }
function _i18nBuildIndex() {
  var idx = { en: {}, zh: {}, mixed: {} };
  var cjk = /[\u4e00-\u9fff]/, lat = /[A-Za-z]/;
  I18N_PAIRS.forEach(function(p) {
    var e = _i18nNorm(p[0]), z = _i18nNorm(p[1]);
    if (!idx.en[e]) idx.en[e] = p;
    if (!idx.zh[z]) idx.zh[z] = p;
    (p[2] || []).forEach(function(a) {
      var k = _i18nNorm(a);
      var bucket = (cjk.test(k) && lat.test(k)) ? idx.mixed : (cjk.test(k) ? idx.zh : idx.en);
      if (!bucket[k]) bucket[k] = p;
    });
  });
  return idx;
}
function _i18nLookup(raw) {
  var key = _i18nNorm(raw);
  if (!key) return null;
  var p = _i18nIdx.mixed[key];
  if (p) return { en: p[0], zh: p[1] };
  p = _i18nIdx.en[key];
  if (p) return { en: key, zh: p[1] };      // 原文是英文：英文保持原样，中文取译文
  p = _i18nIdx.zh[key];
  if (p) return { en: p[0], zh: key };      // 原文是中文：中文保持原样，英文取译文
  return null;
}
function _i18nSnapshot() {
  if (_i18nIdx) return;
  _i18nIdx = _i18nBuildIndex();
  var skipTag = { SCRIPT: 1, STYLE: 1, TEXTAREA: 1, NOSCRIPT: 1 };
  function skipped(el) {
    for (var n = el; n && n.nodeType === 1; n = n.parentNode) {
      if (n.hasAttribute('data-i18n') || n.hasAttribute('data-ai-i18n') || n.hasAttribute('data-no-i18n')) return true;
    }
    return false;
  }
  var walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT, null, false);
  var node;
  while ((node = walker.nextNode())) {
    var par = node.parentNode;
    if (!par || skipTag[par.nodeName] || skipped(par)) continue;
    // 没有 value 属性的 <option>，其文字本身就是取值（如 #sopType），不能改
    if (par.nodeName === 'OPTION' && !par.hasAttribute('value')) continue;
    var hit = _i18nLookup(node.nodeValue);
    if (!hit) continue;
    var ws = /^(\s*)[\s\S]*?(\s*)$/.exec(node.nodeValue);
    _i18nNodes.push({ node: node, lead: ws[1], trail: ws[2], en: hit.en, zh: hit.zh });
  }
  document.querySelectorAll('[placeholder],[title]').forEach(function(el) {
    if (skipped(el)) return;
    ['placeholder', 'title'].forEach(function(a) {
      if (!el.hasAttribute(a)) return;
      var hit = _i18nLookup(el.getAttribute(a));
      if (hit) _i18nNodes.push({ el: el, attr: a, en: hit.en, zh: hit.zh });
    });
  });
}
function _i18nApply(lang) {
  if (!_i18nIdx) return;
  var zh = (lang === 'zh');
  _i18nNodes.forEach(function(r) {
    var txt = zh ? r.zh : r.en;
    if (r.attr) { r.el.setAttribute(r.attr, txt); return; }
    if (!r.node.parentNode) return;          // 节点已被页面脚本替换/移除
    var lead = /^\s/.test(txt) ? '' : r.lead;
    var trail = /\s$/.test(txt) ? '' : r.trail;
    r.node.nodeValue = lead + txt + trail;
  });
}
// 切换语言后，当前页里由 JS 生成的表格/提示需要按新语言重画
function _i18nRerenderDynamic() {
  try {
    if (typeof aimsRenderSession === 'function') aimsRenderSession();
    var ap = document.querySelector('.page.active');
    if (!ap || !aimsTokens().access) return;
    if (ap.id === 'page-ext') {
      loadExtSources();
      var at = document.querySelector('#page-ext .tc.active');
      if (at && at.id === 'ext-db') loadExtDatabases();
      if (at && at.id === 'ext-gap') loadExtGaps();
    } else if (ap.id === 'page-tpl') {
      tplLoadCategories(); tplLoad();
    } else if (ap.id === 'page-data') {
      if (typeof dmLoadCloud === 'function') dmLoadCloud();
      if (typeof dmLoadImports === 'function') dmLoadImports();
    }
  } catch (e) {}
}

// 启动时恢复上次选择的语言（默认英文，与首次安装一致）
(function() {
  var saved = null;
  try { saved = localStorage.getItem('aims_lang'); } catch (e) {}
  if (saved && translations[saved]) currentLang = saved;
  document.addEventListener('DOMContentLoaded', function() {
    _i18nSnapshot();   // 必须赶在任何翻译发生之前拍快照，才能记住每个节点的原文
    if (currentLang !== 'en') changeLang(currentLang);
    else {
      var sel = document.getElementById('langSelect'); if (sel) sel.value = 'en';
      _i18nApply('en');   // 页面里写死中文的部分（如云数据页）在英文界面下也要变成英文
    }
  });
})();

function updateAllUIText(dict) {
  // 侧栏按钮的文字由 data-i18n（pageTitle_*）逐个驱动，不再按位置映射：
  // 以前这里用一个写死的 id 数组按序号对应，新增/漏写一项就会整体错位（侧栏出现
  // 重复的英文 Cloud Data / System 就是这么来的）。
  
  var statLabels = document.querySelectorAll('.stat-card .label');
  if (statLabels[0] && dict.totalDevices) statLabels[0].textContent = dict.totalDevices;
  if (statLabels[1] && dict.onlineLabel) statLabels[1].textContent = dict.onlineLabel;
  if (statLabels[2] && dict.alarmsToday) statLabels[2].textContent = dict.alarmsToday;
  if (statLabels[3] && dict.faults) statLabels[3].textContent = dict.faults;
  if (statLabels[4] && dict.workOrders) statLabels[4].textContent = dict.workOrders;
  
  var loadDemoBtn = document.querySelector('.btn-primary[onclick="loadDemoData()"]');
  if (loadDemoBtn && dict.loadDemo) loadDemoBtn.textContent = dict.loadDemo;
  
  var refreshBtn = document.querySelector('.btn-success[onclick="refreshData()"]');
  if (refreshBtn && dict.refresh) refreshBtn.textContent = dict.refresh;
  
  var exportBtn = document.querySelector('.btn-gray[onclick="exportDevices()"]');
  if (exportBtn && dict.exportCSV) exportBtn.textContent = dict.exportCSV;
  
  var devSearch = document.getElementById('devSearch');
  if (devSearch && dict.searchDevices) devSearch.placeholder = dict.searchDevices;
  
  var devFilter = document.getElementById('devFilter');
  if (devFilter) {
    var options = devFilter.options;
    if (options[0] && dict.allStatus) options[0].textContent = dict.allStatus;
    if (options[1] && dict.online) options[1].textContent = dict.online;
    if (options[2] && dict.offline) options[2].textContent = dict.offline;
    if (options[3] && dict.warning) options[3].textContent = dict.warning;
    if (options[4] && dict.fault) options[4].textContent = dict.fault;
  }
  
  var addDeviceBtn = document.querySelector('#page-dev .btn-primary');
  if (addDeviceBtn && dict.addDevice) addDeviceBtn.textContent = dict.addDevice;
  
  var commAddBtn = document.querySelector('#page-comm .btn-primary');
  if (commAddBtn && dict.addGateway) commAddBtn.textContent = dict.addGateway;
  
  var dataTabs = document.querySelectorAll('#page-data .tab-btn');
  if (dataTabs[0] && dict.import) dataTabs[0].textContent = dict.import;
  if (dataTabs[1] && dict.trendChart) dataTabs[1].textContent = dict.trendChart;
  if (dataTabs[2] && dict.history) dataTabs[2].textContent = dict.history;
  if (dataTabs[3] && dict.cloudSync) dataTabs[3].textContent = dict.cloudSync;
  
  // AI 中心的标签页文字由 data-ai-i18n（tabDiag/tabPred/tabHealth/tabSel/tabApply/tabModels/tabEngine）驱动。
// 以前这里按序号映射，加了“选型”标签后整体错位，导致“LLM 对话”被命名成“模型下载”。

  
  var kbTabs = document.querySelectorAll('#page-know .tab-btn');
  if (kbTabs[0]) kbTabs[0].textContent = (dict === translations.zh) ? '搜索' : 'Search';  // 旧代码误用了 searchKB（占位符长句）
  if (kbTabs[1] && dict.upload) kbTabs[1].textContent = dict.upload;
  if (kbTabs[2] && dict.ragChat) kbTabs[2].textContent = dict.ragChat;
  
  var maintTabs = document.querySelectorAll('#page-maint .tab-btn');
  if (maintTabs[0] && dict.sop) maintTabs[0].textContent = dict.sop;
  if (maintTabs[1] && dict.pdfImport) maintTabs[1].textContent = dict.pdfImport;
  if (maintTabs[2] && dict.roiCalc) maintTabs[2].textContent = dict.roiCalc;
  
  var labTabs = document.querySelectorAll('#page-lab .tab-btn');
  if (labTabs[0] && dict.correlation) labTabs[0].textContent = dict.correlation;
  if (labTabs[1] && dict.comparison) labTabs[1].textContent = dict.comparison;
  
  var sysTabs = document.querySelectorAll('#page-sys .tab-btn');
  if (sysTabs[0] && dict.sysTabLogin) sysTabs[0].textContent = dict.sysTabLogin;
  if (sysTabs[1] && dict.sysTabRoles) sysTabs[1].textContent = dict.sysTabRoles;
  if (sysTabs[2] && dict.sysTabSettings) sysTabs[2].textContent = dict.sysTabSettings;
  if (sysTabs[3] && dict.sysTabUsers) sysTabs[3].textContent = dict.sysTabUsers;
  if (sysTabs[4] && dict.sysTabAudit) sysTabs[4].textContent = dict.sysTabAudit;
  if (sysTabs[5] && dict.sysTabComponents) sysTabs[5].textContent = dict.sysTabComponents;
  if (sysTabs[6] && dict.sysTabAdvanced) sysTabs[6].textContent = dict.sysTabAdvanced;
  if (sysTabs[7] && dict.sysTabSelftest) sysTabs[7].textContent = dict.sysTabSelftest;
  if (sysTabs[8] && dict.sysTabNetwork) sysTabs[8].textContent = dict.sysTabNetwork;
  if (sysTabs[9] && dict.sysTabSecurity) sysTabs[9].textContent = dict.sysTabSecurity;

  var loginUser = document.getElementById('loginUser');
  if (loginUser && dict.placeholderUser) loginUser.placeholder = dict.placeholderUser;
  var loginPass = document.getElementById('loginPass');
  if (loginPass && dict.placeholderPass) loginPass.placeholder = dict.placeholderPass;
  
  var loginTitle = document.querySelector('.login-form h2');
  if (loginTitle && dict.systemLogin) loginTitle.textContent = dict.systemLogin;
  
  var usernameLabel = document.getElementById('loginUserLabel');
  if (usernameLabel && dict.username) usernameLabel.textContent = dict.username;
  
  var passwordLabel = document.getElementById('loginPassLabel');
  if (passwordLabel && dict.password) passwordLabel.textContent = dict.password;
  
  var loginBtn = document.querySelector('#sys-login .btn-primary');
  if (loginBtn && dict.loginBtn) loginBtn.textContent = dict.loginBtn;
  
  var settingsTitle = document.querySelector('#sys-settings h3');
  if (settingsTitle && dict.settings) settingsTitle.textContent = dict.settings;
  
  var apiLabel = document.querySelector('#sys-settings .form-group:first-child label');
  if (apiLabel && dict.apiEndpoint) apiLabel.textContent = dict.apiEndpoint;
  
  var refreshLabel = document.querySelector('#sys-settings .form-group:last-of-type label');
  if (refreshLabel && dict.autoRefresh) refreshLabel.textContent = dict.autoRefresh;
  
  var saveBtn = document.querySelector('#sys-settings .btn-primary');
  if (saveBtn && dict.saveSettings) saveBtn.textContent = dict.saveSettings;
  
  // 数据分析页的静态文字由 I18N_PAIRS 双向覆盖（此处原有的“只会翻成中文、切回英文不还原”的
  // 按序号硬编码已删除）。
}

function updateClock() {
  var now = new Date();
  var opts = { year: 'numeric', month: '2-digit', day: '2-digit', hour: '2-digit', minute: '2-digit', second: '2-digit', hour12: false };
  document.getElementById('clock').textContent = now.toLocaleString(currentLang === 'zh' ? 'zh-CN' : 'en-US', opts);
}
setInterval(updateClock, 1000);
updateClock();

