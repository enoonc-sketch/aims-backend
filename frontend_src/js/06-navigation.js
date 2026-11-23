// ===== Page Navigation =====
function showPage(id, btn) {
  if (aimsMustChangePassword() && id !== 'sys') {   // 默认口令未改：先去改密码
    aimsGoToChangePassword();
    return;
  }
  if (id !== 'sys' && aimsPageLocked(id)) {   // 未登录：受保护页面原地锁定，不跳走
    aimsShowPageLock(id);
    return;
  }
  if (aimsPageDenied(id)) {                   // 已登录但角色没有这个页面的权限
    alert(tf('pageDenied', ((translations[currentLang] || {})['pageTitle_' + id]) || id));
    return;
  }
  if (typeof aimsHidePageLock === 'function') aimsHidePageLock();  // showPage: 通过所有守卫后统一隐藏锁定层
  document.querySelectorAll('.page').forEach(function(p) { p.classList.remove('active'); });
  document.querySelectorAll('.nav-btn').forEach(function(b) { b.classList.remove('active'); });
  var page = document.getElementById('page-' + id);
  if (page) page.classList.add('active');
  if (btn) btn.classList.add('active');
  var titles = {dash:'Dashboard',dev:'Devices',comm:'Comm',alarm:'Alarms',data:'Data',danal:'Data Analysis',ai:'AI Center',know:'Knowledge',tpl:'Templates',maint:'Maintenance',asset:'Assets',lab:'Lab',calib:'Calibration',ext:'Cloud Data',sys:'System'};
  var _zh = (typeof translations !== 'undefined' && translations[currentLang]) ? translations[currentLang]['pageTitle_' + id] : null;
  document.getElementById('pageTitle').textContent = _zh || titles[id] || id.toUpperCase();
  if (id === 'dash') initHealthChart();
  if (id === 'danal') { initDAPage(); populateDaImportDeviceSelect(); }
  if (id === 'know') loadKnowledgeDocsFromDatabase();
  if (id === 'tpl') tplOnEnter();
  if (id === 'alarm') { loadAlarms(); loadAlarmRules(); }
  if (id === 'comm') syncLoad();
  if (id === 'maint') loadWorkOrdersFromDatabase();
  if (id === 'asset') loadAssetsFromDatabase();
  if (id === 'lab') loadLabSamplesFromDatabase();
  if (id === 'calib') loadCalibrationPage();
  if (id === 'data') { if (dmNav) dmNav = false; else dmOnEnter(); }
  if (id === 'ext') extOnEnter();
  if (id === 'ai') aiOnEnter();
  if (id === 'maint' || id === 'lab') aiBindDeviceSelects();
  aimsRefreshLocks();
}

