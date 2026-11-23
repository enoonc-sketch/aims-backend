// ===== AI Studio: AI SOP + ROI, AI reading of Data Analysis, knowledge Q&A, Lab comparison + AI certification =====
// (AI-STUDIO BEGIN)
// All figures come from the backend (computed from platform data); the AI only phrases them. The UI always
// shows who wrote the text (AI model vs data template), the sources used, data gaps, and — for certification —
// the criteria and a disclaimer that this is not a metrological accreditation.
(function() {
  var add = {
    en: {
      studioNeedReal: 'Pick a real (database) device — local demo devices have no server data.',
      sopGen: 'AI Generate SOP', sopAnyComp: '(any component)', sopDraft: 'DRAFT — needs human review and approval',
      sopSave: 'Save as SOP draft', sopSaved: 'Saved as SOP #{id} (version AI-draft)', sopSaveNoModel: 'This device has no device model, so the SOP is saved without one.',
      sources: 'Sources', srcSop: 'Vetted SOP', srcKb: 'Knowledge', srcDiag: 'Diagnosis', srcCorr: 'Lab correlation',
      genBy: 'Text by', byLlm: 'AI model', byTemplate: 'data template (no model, or model output rejected)', byExtractive: 'quoted from the knowledge base (no model)',
      ctxUsed: 'Context used', ctxAlarms: 'active alarms', ctxWos: 'open work orders', ctxParts: 'spare parts', ctxKb: 'knowledge hits', ctxVetted: 'vetted SOP found',
      roiGen: 'AI ROI', roiBenefitPh: 'Annual benefit (optional)', roiMetrics: 'Computed from platform data', roiFlags: 'Flags', roiGaps: 'Data gaps',
      roiAssump: 'Assumptions & formulas', roiNote: 'ROI % and payback need your benefit estimate; without it only cost-side indicators are shown.',
      daAiTab: 'AI Reading', daAiRead: 'AI Read', daSrcSheet: 'Current sheet (selected curves)', daSrcServer: 'Server data (device chosen above, all TAGs)',
      daHours: 'Hours', daSum: 'Component-sum check', daNoSeries: 'Select curve fields first.', daNeedDev: 'Pick a device under "批量导入到服务器" first.',
      findings: 'Findings', seriesStats: 'Series', corrTop: 'Strongest correlations', thName: 'Series', thCount: 'Count', thMin: 'Min', thMax: 'Max', thMean: 'Mean', thStd: 'Std', thTrend: 'Trend',
      kbScope: 'Also use live data of the device selected in AI Center:', kbCitations: 'Citations', kbNotGrounded: 'Not found in the knowledge base', kbOpen: 'open in search',
      refsTitle: 'Knowledge references',
      labHint: 'The online value is NOT typed in: for each lab sample it is taken from the analyzer\'s own measurement data (Data Analysis) within ±window minutes of the sampling time.',
      labWindow: 'Window ± min', labCompare: 'Compare (analysis data)', labCertify: 'AI Certify', labCriteria: 'Acceptance criteria (optional — blank = default)',
      crMinPairs: 'Min pairs', crMinR2: 'Min R²', crMaxMape: 'Max MAPE %', crMaxBias: 'Max |bias| %', crValid: 'Valid days',
      labPairs: 'Paired', labUnmatched: 'Without online data', stPairs: 'Pairs', stBias: 'Bias', stBiasPct: 'Bias %', stMape: 'MAPE %', stRmse: 'RMSE', stSlope: 'Slope', stIntercept: 'Intercept', stLoa: '95% limits of agreement',
      thSample: 'Sample', thWhen: 'Sampled', thLab: 'Lab', thOnline: 'Online', thPts: 'Points', thDelta: 'Δ min', thDiff: 'Diff', thDiffPct: 'Diff %',
      certified: 'Certified', conditional: 'Conditional', failed: 'Not certified', insufficient: 'Insufficient data',
      validUntil: 'Valid until', expired: 'expired', required: 'required', criteriaPassed: 'criteria passed',
      no_data_in_window: 'no online data in window', no_lab_value: 'no lab value', no_time: 'no sampling time',
      labOverview: 'Latest certification per device and component', refresh: 'Refresh', detail: 'Details', recert: 'Re-certify', noCert: 'No certifications yet.',
      thDevice: 'Device', thComp: 'Component', thStatus: 'Status', thR2: 'R²', thValid: 'Valid until', notes: 'Notes',
      certWo: 'Create work order'
    },
    zh: {
      studioNeedReal: '请选择数据库中的真实设备 —— 本地演示设备没有服务器数据。',
      sopGen: 'AI 生成 SOP', sopAnyComp: '（不限组分）', sopDraft: '草稿 —— 需人工审核并批准',
      sopSave: '保存为 SOP 草稿', sopSaved: '已保存为 SOP #{id}（版本 AI-draft）', sopSaveNoModel: '该设备没有设备型号，SOP 将不关联型号保存。',
      sources: '依据来源', srcSop: '已有 SOP', srcKb: '知识库', srcDiag: '诊断', srcCorr: '化验比对',
      genBy: '文字由', byLlm: 'AI 模型', byTemplate: '数据模板（未启用模型，或模型输出被拒绝）', byExtractive: '直接引用知识库原文（未启用模型）',
      ctxUsed: '使用的上下文', ctxAlarms: '条活动报警', ctxWos: '个未关闭工单', ctxParts: '个备件', ctxKb: '条知识库命中', ctxVetted: '已找到规范 SOP',
      roiGen: 'AI 生成 ROI', roiBenefitPh: '年化收益（可选）', roiMetrics: '由平台数据计算', roiFlags: '提示', roiGaps: '数据缺口',
      roiAssump: '假设与公式', roiNote: 'ROI% 与回收期需要你提供收益估计；不提供时只显示成本侧指标。',
      daAiTab: 'AI 解读', daAiRead: 'AI 解读', daSrcSheet: '当前表格（已选曲线）', daSrcServer: '服务器数据（上方所选设备，全部 TAG）',
      daHours: '小时', daSum: '成分总和检查', daNoSeries: '请先选择曲线字段。', daNeedDev: '请先在“批量导入到服务器”里选择设备。',
      findings: '发现', seriesStats: '各序列', corrTop: '最强相关', thName: '序列', thCount: '数量', thMin: '最小', thMax: '最大', thMean: '均值', thStd: '标准差', thTrend: '趋势',
      kbScope: '同时使用 AI 中心所选设备的实时数据：', kbCitations: '引用', kbNotGrounded: '知识库中没有找到', kbOpen: '在搜索中打开',
      refsTitle: '相关知识库资料',
      labHint: '在线值不是手填的：每个化验样本的在线值取自分析仪自己的测量数据（数据分析），范围是采样时刻前后 ±窗口 分钟。',
      labWindow: '窗口 ± 分钟', labCompare: '比对（数据分析数据）', labCertify: 'AI 认证', labCriteria: '验收判据（可选，留空 = 默认）',
      crMinPairs: '最少配对数', crMinR2: '最低 R²', crMaxMape: '最大 MAPE %', crMaxBias: '最大 |偏差| %', crValid: '有效天数',
      labPairs: '已配对', labUnmatched: '无在线数据', stPairs: '配对数', stBias: '偏差', stBiasPct: '偏差 %', stMape: 'MAPE %', stRmse: 'RMSE', stSlope: '斜率', stIntercept: '截距', stLoa: '95% 一致性界限',
      thSample: '样品', thWhen: '采样时间', thLab: '化验值', thOnline: '在线值', thPts: '点数', thDelta: 'Δ 分钟', thDiff: '差值', thDiffPct: '差值 %',
      certified: '通过（认证）', conditional: '有条件通过', failed: '未通过', insufficient: '数据不足',
      validUntil: '有效期至', expired: '已过期', required: '必过', criteriaPassed: '项判据通过',
      no_data_in_window: '窗口内无在线数据', no_lab_value: '无化验值', no_time: '无采样时间',
      labOverview: '各设备各组分的最新认证结果', refresh: '刷新', detail: '详情', recert: '重新认证', noCert: '暂无认证记录。',
      thDevice: '设备', thComp: '组分', thStatus: '状态', thR2: 'R²', thValid: '有效期至', notes: '说明',
      certWo: '创建工单'
    }
  };
  ['en', 'zh'].forEach(function(l) { for (var k in add[l]) { AI_T[l][k] = add[l][k]; } });
})();

var STUDIO = {sop: null, roi: null, read: null, lab: null, certs: {}, certForWO: null};

function studioDev(code) { return devices.filter(function(d) { return d.id === code; })[0] || null; }
function studioLang() { return currentLang === 'zh' ? 'zh' : 'en'; }
function studioBad(o) { return '<div class="alert-item alert-critical">' + escHtml(tt('failed')) + ': ' + escHtml(o && o.message ? o.message : o) + '</div>'; }
function studioNum(v, nd) { return v == null ? '-' : Number(v).toLocaleString(undefined, {maximumFractionDigits: nd == null ? 2 : nd}); }
function studioBy(by) {
  return '<span class="ai-pill' + (by === 'llm' ? ' q' : '') + '">' + escHtml(tt('genBy')) + ': ' + escHtml(tt(by === 'llm' ? 'byLlm' : by === 'extractive' ? 'byExtractive' : 'byTemplate')) + '</span>';
}
function studioNotes(notes) {
  return (notes && notes.length) ? '<div class="alert-item alert-warning" style="margin-top:8px">' + notes.map(escHtml).join('<br>') + '</div>' : '';
}
function studioMsgs(list, cls) {
  var k = studioLang();
  return (list || []).map(function(m) { return '<div class="alert-item alert-' + (cls || (m.severity === 'warning' ? 'warning' : 'normal')) + '">' + escHtml(m[k]) + '</div>'; }).join('');
}
function studioRefsHtml(refs) {
  if (!refs || !refs.length) return '';
  return '<div class="ai-meta" style="margin-top:8px"><b>' + escHtml(tt('refsTitle')) + '</b>' + refs.map(function(r) {
    return '<div>• <a href="#" class="ai-link" data-t="' + escHtml(r.document_title) + '" onclick="kbOpenSource(this.getAttribute(\'data-t\'));return false">' + escHtml(r.document_title) + '</a> — ' + escHtml(r.excerpt) + '</div>';
  }).join('') + '</div>';
}

