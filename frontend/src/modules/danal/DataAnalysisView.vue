<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import MultiTrendChart, { type ChartSeries } from '@/modules/data/MultiTrendChart.vue';

/**
 * 数据分析模块（阶段 D 第三期）。
 * 旧页面（frontend_src/html/pages/danal.html + js/18-data-analysis/*.js）的本地文件分析
 * 实际上不解析文件：handleDAFile 直接 generateDADemoData() 生成随机演示数据
 * （22 列组分 × 100 行）。Vue 版不造演示数据（与二期口径一致），改为真实解析 CSV：
 * 表头/数值列/日期列识别、X 字段、曲线字段多选（Major/Other 分组、搜索、全选/清除）、
 * 处理选项（过滤空行、按 X 排序、平滑、起止时间、最大点数）、曲线图（MultiTrendChart）、
 * 预览表（含组分和校验列 99–104%）、统计卡（Count/Average/Std Dev/CV%/Min/Max + 组分和统计）、
 * Schema 卡（类型/空值数/样例）、导出 CSV。Excel(.xlsx) 本地解析需第三方库，本期不引入：
 * xlsx 文件请走下方「批量导入到服务器」（后端解析），或另存为 CSV 后本地分析。
 * 服务器部分与旧页面同一批 API：
 *   - 批量导入：POST /analysis/import（analysis.write，FormData 带 device_id）→ DatasetOut，
 *     模板 GET /analysis/import/template；
 *   - AI 解读：POST /ai/analysis/read（ai.run），数据源可选当前表格（已选曲线，inline series，
 *     采样到 ≤5000 点、≤40 条，与旧 daAiRead 一致）或服务器数据（device_id + hours）。
 * 旧页面未实现的控件本期处理：Download Chart 旧版只弹 alert，本期实现 SVG→PNG 真下载；
 * Smooth 旧版勾选无实际平滑，本期实现 3 点滑动平均；Type Filter 旧版选项从未填充且
 * 过滤逻辑恒假，未迁移；Worksheet 旧版恒为 Sheet1（CSV 无多表），未迁移；
 * Show major components only 旧版勾选不影响列表，本期使其真实过滤曲线字段列表。
 */

interface DeviceLite {
  id: number;
  device_code: string;
  name: string;
}

interface DatasetOut {
  id: number;
  name: string;
  source_import_id?: number | null;
  x_field?: string | null;
  y_fields?: string[] | null;
  created_at?: string | null;
}

interface Finding {
  severity: string;
  code: string;
  series?: string | null;
  zh: string;
  en: string;
}

interface AnalysisReadResult {
  source: string;
  device_id?: number | null;
  hours?: number | null;
  series: Array<Record<string, unknown>>;
  findings: Finding[];
  correlations: Array<Record<string, unknown>>;
  narrative: string;
  generated_by: string;
  notes: string[];
}

// 旧 renderYChecks 的 Major 分组与组分和校验的组分清单（原样沿用）
const MAJOR_COLS = ['Nitrogen', 'Carbon Monoxide', 'Carbon Dioxide', 'Methane', 'Ethylene', 'Propylene', 'All Butenes', 'All Pentenes', '1,3-Butadiene'];
const SUM_COMPS = [...MAJOR_COLS, 'Hydrogen Sulfide', 'Ethane', 'Propane', 'Isobutane', 'n-Butane', 'Isopentane', 'n-Pentane', 'Hexane+', 'Hydrogen'];

// ---------- 本地 CSV 解析（真实解析，替代旧版的演示数据生成） ----------
const fileName = ref('');
const headers = ref<string[]>([]);
const rows = ref<Array<Record<string, string>>>([]);
const parseError = ref('');
const fileInput = ref<HTMLInputElement | null>(null);

function parseCsv(text: string): { hdrs: string[]; data: Array<Record<string, string>> } {
  const src = text.replace(/^\ufeff/, '');
  const lines: string[][] = [];
  let field = '';
  let row: string[] = [];
  let inQuotes = false;
  for (let i = 0; i < src.length; i++) {
    const ch = src[i];
    if (inQuotes) {
      if (ch === '"') {
        if (src[i + 1] === '"') {
          field += '"';
          i++;
        } else {
          inQuotes = false;
        }
      } else {
        field += ch;
      }
    } else if (ch === '"') {
      inQuotes = true;
    } else if (ch === ',') {
      row.push(field);
      field = '';
    } else if (ch === '\n' || ch === '\r') {
      if (ch === '\r' && src[i + 1] === '\n') i++;
      row.push(field);
      field = '';
      if (row.length > 1 || row[0] !== '') lines.push(row);
      row = [];
    } else {
      field += ch;
    }
  }
  row.push(field);
  if (row.length > 1 || row[0] !== '') lines.push(row);
  if (!lines.length) return { hdrs: [], data: [] };
  const hdrs = lines[0].map((h, i) => h.trim() || `col${i + 1}`);
  const data = lines.slice(1).map((cells) => {
    const obj: Record<string, string> = {};
    hdrs.forEach((h, i) => {
      obj[h] = (cells[i] ?? '').trim();
    });
    return obj;
  });
  return { hdrs, data };
}

const numCols = computed(() =>
  headers.value.filter((h) => {
    const vals = rows.value.map((r) => r[h]).filter((v) => v !== '');
    if (!vals.length) return false;
    return vals.filter((v) => !Number.isNaN(Number(v))).length / vals.length >= 0.8;
  }),
);

const dateCols = computed(() =>
  headers.value.filter((h) => {
    if (numCols.value.includes(h)) return false;
    const vals = rows.value.map((r) => r[h]).filter((v) => v !== '');
    if (!vals.length) return false;
    return vals.filter((v) => !Number.isNaN(Date.parse(v))).length / vals.length >= 0.8;
  }),
);

async function handleFile(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  parseError.value = '';
  if (!/\.csv$/i.test(file.name)) {
    parseError.value = '本地分析仅支持 CSV；Excel 文件请用下方「批量导入到服务器」，或另存为 CSV 后再选。';
    return;
  }
  try {
    const text = await file.text();
    const parsed = parseCsv(text);
    if (!parsed.hdrs.length || !parsed.data.length) {
      parseError.value = '文件没有可解析的数据行';
      return;
    }
    fileName.value = file.name;
    headers.value = parsed.hdrs;
    rows.value = parsed.data;
    xField.value = dateCols.value[0] ?? parsed.hdrs[0];
    selectedY.value = numCols.value.slice(0, 5);
    const xs = parsed.data.map((r) => r[xField.value]).filter(Boolean);
    if (xs.length && dateCols.value.includes(xField.value)) {
      startTime.value = new Date(xs[0]).toISOString().slice(0, 16);
      endTime.value = new Date(xs[xs.length - 1]).toISOString().slice(0, 16);
    }
  } catch (e) {
    parseError.value = e instanceof Error ? e.message : '文件读取失败';
  }
}

// ---------- 字段与处理选项 ----------
const xField = ref('');
const selectedY = ref<string[]>([]);
const colSearch = ref('');
const dropEmpty = ref(true);
const sortX = ref(true);
const smooth = ref(false);
const startTime = ref('');
const endTime = ref('');
const maxPoints = ref(3000);
const enableSumCheck = ref(true);
const showMajorOnly = ref(true);

const visibleNumCols = computed(() => {
  const q = colSearch.value.trim().toLowerCase();
  let cols = numCols.value.filter((h) => !q || h.toLowerCase().includes(q));
  if (showMajorOnly.value) {
    const major = cols.filter((h) => MAJOR_COLS.includes(h));
    // 无 Major 命中的文件（非组分数据）不硬过滤，避免列表变空
    if (major.length) cols = major;
  }
  return cols;
});

const majorVisible = computed(() => visibleNumCols.value.filter((h) => MAJOR_COLS.includes(h)));
const otherVisible = computed(() => visibleNumCols.value.filter((h) => !MAJOR_COLS.includes(h)));

function selectAllNumeric(): void {
  selectedY.value = [...numCols.value];
}

function clearSelection(): void {
  selectedY.value = [];
}

function xValue(r: Record<string, string>, idx: number): number {
  const raw = r[xField.value];
  const t = Date.parse(raw);
  return Number.isNaN(t) ? idx : t;
}

const filtered = computed(() => {
  let out = rows.value.slice();
  const x = xField.value;
  if (startTime.value || endTime.value) {
    const st = startTime.value ? new Date(startTime.value).getTime() : null;
    const et = endTime.value ? new Date(endTime.value).getTime() : null;
    out = out.filter((r) => {
      const t = Date.parse(r[x]);
      if (Number.isNaN(t)) return true;
      return (st == null || t >= st) && (et == null || t <= et);
    });
  }
  if (dropEmpty.value && selectedY.value.length) {
    out = out.filter((r) => selectedY.value.some((y) => !Number.isNaN(Number(r[y]))));
  }
  if (sortX.value) {
    out = out
      .map((r, i) => ({ r, i }))
      .sort((a, b) => xValue(a.r, a.i) - xValue(b.r, b.i))
      .map((o) => o.r);
  }
  return out;
});

function smooth3(vals: Array<number | null>): Array<number | null> {
  return vals.map((v, i) => {
    if (v == null) return null;
    const around = [vals[i - 1], v, vals[i + 1]].filter((n): n is number => n != null);
    return around.reduce((a, b) => a + b, 0) / around.length;
  });
}

const chartSeries = computed<ChartSeries[]>(() => {
  const data = filtered.value;
  const cap = Math.max(100, maxPoints.value || 3000);
  const step = Math.max(1, Math.ceil(data.length / cap));
  return selectedY.value.map((y) => {
    const raw: Array<number | null> = data.map((r) => {
      const n = Number(r[y]);
      return Number.isNaN(n) ? null : n;
    });
    const vals = smooth.value ? smooth3(raw) : raw;
    const points: Array<{ x: number; y: number }> = [];
    for (let i = 0; i < data.length; i += step) {
      const v = vals[i];
      if (v != null) points.push({ x: xValue(data[i], i), y: v });
    }
    return { name: y, points };
  });
});

const xIsTime = computed(() => dateCols.value.includes(xField.value));

// ---------- 预览 / 统计 / Schema ----------
function rowSum(r: Record<string, string>): number | null {
  let s = 0;
  let c = 0;
  SUM_COMPS.forEach((comp) => {
    const v = Number(r[comp]);
    if (!Number.isNaN(v) && v > 0) {
      s += v;
      c++;
    }
  });
  return c > 0 ? s : null;
}

interface ColStat {
  name: string;
  count: number;
  avg: number;
  std: number;
  cv: number;
  min: number;
  max: number;
}

const colStats = computed<ColStat[]>(() =>
  selectedY.value
    .map((y) => {
      const nums = filtered.value.map((r) => Number(r[y])).filter((n) => !Number.isNaN(n));
      if (!nums.length) return null;
      const n = nums.length;
      const avg = nums.reduce((a, b) => a + b, 0) / n;
      const std = Math.sqrt(nums.reduce((a, b) => a + (b - avg) * (b - avg), 0) / n);
      return {
        name: y,
        count: n,
        avg,
        std,
        cv: avg !== 0 ? (std / Math.abs(avg)) * 100 : 0,
        min: Math.min(...nums),
        max: Math.max(...nums),
      };
    })
    .filter((s): s is ColStat => s !== null),
);

const sumStats = computed(() => {
  const sums = filtered.value.map(rowSum).filter((s): s is number => s !== null);
  const normal = sums.filter((s) => s >= 99 && s <= 104).length;
  return {
    total: filtered.value.length,
    valid: sums.length,
    normal,
    abnormal: sums.length - normal,
    rate: sums.length ? ((normal / sums.length) * 100).toFixed(1) : '0',
  };
});

const schemaCards = computed(() =>
  headers.value.map((h) => ({
    name: h,
    type: numCols.value.includes(h) ? 'Numeric' : dateCols.value.includes(h) ? 'Date' : 'Text',
    empty: rows.value.filter((r) => r[h] === '').length,
    sample: rows.value.slice(0, 3).map((r) => r[h]).filter(Boolean).join(' / '),
  })),
);

// ---------- 导出 ----------
function exportCsv(): void {
  if (!filtered.value.length) return;
  const lines = [headers.value.join(',')].concat(
    filtered.value.map((r) => headers.value.map((h) => `"${(r[h] || '').replace(/"/g, '""')}"`).join(',')),
  );
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([`\ufeff${lines.join('\n')}`], { type: 'text/csv;charset=utf-8' }));
  a.download = 'data_analysis_export.csv';
  a.click();
  URL.revokeObjectURL(a.href);
}

const chartWrap = ref<HTMLElement | null>(null);

function downloadPng(): void {
  const svg = chartWrap.value?.querySelector('svg');
  if (!svg) return;
  const xml = new XMLSerializer().serializeToString(svg);
  const img = new Image();
  img.onload = () => {
    const canvas = document.createElement('canvas');
    canvas.width = img.width || 900;
    canvas.height = img.height || 340;
    const ctx = canvas.getContext('2d');
    if (!ctx) return;
    ctx.fillStyle = '#fff';
    ctx.fillRect(0, 0, canvas.width, canvas.height);
    ctx.drawImage(img, 0, 0);
    const a = document.createElement('a');
    a.href = canvas.toDataURL('image/png');
    a.download = 'data_analysis_chart.png';
    a.click();
  };
  img.src = `data:image/svg+xml;charset=utf-8,${encodeURIComponent(xml)}`;
}

function resetAll(): void {
  fileName.value = '';
  headers.value = [];
  rows.value = [];
  xField.value = '';
  selectedY.value = [];
  startTime.value = '';
  endTime.value = '';
  parseError.value = '';
  aiResult.value = null;
  aiError.value = '';
}

// ---------- 批量导入到服务器（旧 daImport，POST /analysis/import） ----------
const devices = ref<DeviceLite[]>([]);
const importDevice = ref('');
const importFileInput = ref<HTMLInputElement | null>(null);
const importStatus = ref('');
const importResult = ref<DatasetOut | null>(null);

async function loadDevices(): Promise<void> {
  try {
    const rowsData = (await http.get('/devices', { params: { limit: 200 } })) as DeviceLite[];
    devices.value = Array.isArray(rowsData) ? rowsData : [];
    if (!importDevice.value && devices.value.length) importDevice.value = String(devices.value[0].id);
  } catch {
    devices.value = [];
  }
}

async function uploadToServer(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  if (!importDevice.value) {
    importStatus.value = '请先选择一个设备';
    return;
  }
  importStatus.value = '导入中…';
  importResult.value = null;
  try {
    const fd = new FormData();
    fd.append('file', file);
    fd.append('device_id', importDevice.value);
    const r = (await http.post('/analysis/import', fd)) as DatasetOut;
    importResult.value = r;
    importStatus.value = '';
  } catch (e) {
    importStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  }
}

function downloadTemplate(path: string): void {
  window.open(`/api/v1${path}`, '_blank');
}

// ---------- AI 解读（旧 daAiRead，POST /ai/analysis/read，ai.run） ----------
const pane = ref<'chart' | 'preview' | 'stats' | 'schema' | 'ai'>('chart');
const aiSource = ref<'sheet' | 'server'>('sheet');
const aiHours = ref(24);
const aiSum = ref(false);
const aiLoading = ref(false);
const aiError = ref('');
const aiResult = ref<AnalysisReadResult | null>(null);

async function aiRead(): Promise<void> {
  aiError.value = '';
  aiResult.value = null;
  const body: Record<string, unknown> = { check_sum: aiSum.value, lang: 'zh' };
  if (aiSource.value === 'server') {
    const id = parseInt(importDevice.value, 10);
    if (Number.isNaN(id)) {
      aiError.value = '请先在左侧选择设备';
      return;
    }
    body.device_id = id;
    body.hours = Math.max(1, Math.min(2160, aiHours.value || 24));
  } else {
    if (!selectedY.value.length) {
      aiError.value = '请先勾选曲线字段';
      return;
    }
    const data = filtered.value.length ? filtered.value : rows.value;
    const step = Math.max(1, Math.ceil(data.length / 5000));
    const series: Record<string, Array<number | null>> = {};
    selectedY.value.slice(0, 40).forEach((y) => {
      const v: Array<number | null> = [];
      for (let i = 0; i < data.length; i += step) {
        const n = Number(data[i][y]);
        v.push(Number.isNaN(n) ? null : n);
      }
      series[y] = v;
    });
    body.series = series;
  }
  aiLoading.value = true;
  try {
    aiResult.value = (await http.post('/ai/analysis/read', body, { timeout: 180000 })) as AnalysisReadResult;
  } catch (e) {
    aiError.value = e instanceof Error ? e.message : 'AI 解读失败';
  } finally {
    aiLoading.value = false;
  }
}

function sevClass(sev: string): string {
  return sev === 'critical' ? 'tag-r' : sev === 'warning' ? 'tag-w' : 'tag-g';
}

onMounted(loadDevices);
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>数据分析</h2>
    </div>

    <div class="da-layout">
      <aside class="da-left">
        <div class="da-section">
          <button class="btn btn-primary" style="width: 100%" @click="fileInput?.click()">选择 CSV 文件本地分析</button>
          <input ref="fileInput" type="file" accept=".csv" style="display: none" @change="handleFile" />
          <p v-if="fileName" class="muted">{{ fileName }}</p>
          <p v-if="parseError" class="form-error">{{ parseError }}</p>
        </div>

        <div class="da-section">
          <label class="da-label">批量导入到服务器（保存为数据集+实时数据）</label>
          <select v-model="importDevice" class="input" style="width: 100%">
            <option value="">请选择设备</option>
            <option v-for="d in devices" :key="d.id" :value="String(d.id)">{{ d.device_code }} {{ d.name }}</option>
          </select>
          <div style="margin-top: 8px; display: flex; gap: 8px; flex-wrap: wrap">
            <button v-permission="'analysis.write'" class="btn" @click="importFileInput?.click()">选择文件并导入</button>
            <button class="btn btn-link" @click="downloadTemplate('/analysis/import/template')">下载模板</button>
          </div>
          <input ref="importFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadToServer" />
          <p v-if="importStatus" class="muted">{{ importStatus }}</p>
          <p v-if="importResult" class="muted">
            已保存数据集「{{ importResult.name }}」（#{{ importResult.id }}，X 字段 {{ importResult.x_field || '-' }}，
            曲线字段 {{ (importResult.y_fields || []).join(', ') || '-' }}）
          </p>
        </div>

        <div class="da-section">
          <label class="da-label">X 轴字段</label>
          <select v-model="xField" class="input" style="width: 100%">
            <option v-for="h in headers" :key="h" :value="h">{{ h }}</option>
          </select>
        </div>

        <div class="da-section">
          <label class="da-label">曲线字段（多选）</label>
          <input v-model="colSearch" class="input" style="width: 100%" type="text" placeholder="搜索指标…" />
          <div class="da-ychecks">
            <div v-if="majorVisible.length" class="da-group">Major</div>
            <label v-for="h in majorVisible" :key="h" class="check-label">
              <input v-model="selectedY" type="checkbox" :value="h" /> {{ h }}
            </label>
            <div v-if="otherVisible.length" class="da-group">Other</div>
            <label v-for="h in otherVisible" :key="h" class="check-label">
              <input v-model="selectedY" type="checkbox" :value="h" /> {{ h }}
            </label>
            <p v-if="headers.length && !visibleNumCols.length" class="muted">无数值列</p>
          </div>
          <div style="margin-top: 8px; display: flex; gap: 8px">
            <button class="btn btn-small" @click="selectAllNumeric">全选数值列</button>
            <button class="btn btn-small" @click="clearSelection">清除</button>
          </div>
        </div>

        <div class="da-section">
          <label class="da-label">数据处理</label>
          <label class="check-label"><input v-model="dropEmpty" type="checkbox" /> 过滤空曲线行</label>
          <label class="check-label"><input v-model="sortX" type="checkbox" /> 按 X 轴排序</label>
          <label class="check-label"><input v-model="smooth" type="checkbox" /> 平滑曲线（3 点滑动平均）</label>
          <div style="display: flex; gap: 8px; margin-top: 8px">
            <label style="flex: 1">开始时间 <input v-model="startTime" class="input" style="width: 100%" type="datetime-local" /></label>
            <label style="flex: 1">结束时间 <input v-model="endTime" class="input" style="width: 100%" type="datetime-local" /></label>
          </div>
          <label style="display: block; margin-top: 8px">最大点数 <input v-model.number="maxPoints" class="input" style="width: 100%" type="number" min="100" step="100" /></label>
        </div>

        <div class="da-section">
          <label class="da-label">组分校验</label>
          <label class="check-label"><input v-model="enableSumCheck" type="checkbox" /> 启用组分和校验</label>
          <label class="check-label"><input v-model="showMajorOnly" type="checkbox" /> 只显示主要组分</label>
        </div>

        <div class="da-section" style="display: flex; gap: 8px; flex-wrap: wrap">
          <button class="btn btn-primary" @click="pane = 'chart'">生成曲线</button>
          <button class="btn" :disabled="!filtered.length" @click="exportCsv">导出 CSV</button>
          <button class="btn" :disabled="!selectedY.length" @click="downloadPng">下载图表</button>
          <button class="btn" @click="resetAll">重置</button>
        </div>
      </aside>

      <section class="da-main">
        <div class="kpi-grid">
          <div class="kpi"><span>文件</span><strong style="font-size: 16px">{{ fileName ? '已导入' : '未导入' }}</strong></div>
          <div class="kpi"><span>原始行数</span><strong>{{ rows.length }}</strong></div>
          <div class="kpi"><span>字段数</span><strong>{{ headers.length }}</strong></div>
          <div class="kpi"><span>处理后</span><strong>{{ filtered.length }}</strong></div>
        </div>

        <div class="tabs" style="margin-top: 16px">
          <button class="tab-btn" :class="{ active: pane === 'chart' }" @click="pane = 'chart'">曲线</button>
          <button class="tab-btn" :class="{ active: pane === 'preview' }" @click="pane = 'preview'">预览</button>
          <button class="tab-btn" :class="{ active: pane === 'stats' }" @click="pane = 'stats'">统计</button>
          <button class="tab-btn" :class="{ active: pane === 'schema' }" @click="pane = 'schema'">Schema</button>
          <button class="tab-btn" :class="{ active: pane === 'ai' }" @click="pane = 'ai'">AI 解读</button>
        </div>

        <div v-if="pane === 'chart'" ref="chartWrap">
          <p v-if="!headers.length" class="muted">请先选择 CSV 文件</p>
          <p v-else-if="!selectedY.length" class="muted">请选择曲线字段</p>
          <MultiTrendChart v-else :series="chartSeries" :x-is-time="xIsTime" />
        </div>

        <div v-if="pane === 'preview'">
          <p v-if="!headers.length" class="muted">暂无数据</p>
          <template v-else>
            <p v-if="filtered.length > 300" class="muted">仅预览前 300 行（共 {{ filtered.length }} 行）</p>
            <div style="overflow-x: auto">
              <table class="table">
                <thead>
                  <tr>
                    <th v-for="h in headers" :key="h">{{ h }}</th>
                    <th v-if="enableSumCheck">组分和</th>
                  </tr>
                </thead>
                <tbody>
                  <tr v-for="(r, i) in filtered.slice(0, 300)" :key="i">
                    <td v-for="h in headers" :key="h">{{ r[h] }}</td>
                    <td
                      v-if="enableSumCheck"
                      :style="{
                        color: rowSum(r) != null && rowSum(r)! >= 99 && rowSum(r)! <= 104 ? '#059669' : '#dc2626',
                        background: rowSum(r) != null && rowSum(r)! >= 99 && rowSum(r)! <= 104 ? '#ecfdf5' : '#fef2f2',
                        fontWeight: '700',
                      }"
                    >{{ rowSum(r) == null ? 'N/A' : `${rowSum(r)!.toFixed(3)}%` }}</td>
                  </tr>
                </tbody>
              </table>
            </div>
          </template>
        </div>

        <div v-if="pane === 'stats'">
          <p v-if="!colStats.length" class="muted">请选择曲线字段</p>
          <div v-else class="da-statsgrid">
            <div v-for="s in colStats" :key="s.name" class="da-statcard">
              <h3>{{ s.name }}</h3>
              <div class="da-statline"><span>Count</span><b>{{ s.count }}</b></div>
              <div class="da-statline"><span>Average</span><b>{{ s.avg.toFixed(4) }}</b></div>
              <div class="da-statline"><span>Std Dev</span><b>{{ s.std.toFixed(4) }}</b></div>
              <div class="da-statline"><span>CV%</span><b>{{ s.cv.toFixed(2) }}%</b></div>
              <div class="da-statline"><span>Min</span><b>{{ s.min.toFixed(4) }}</b></div>
              <div class="da-statline"><span>Max</span><b>{{ s.max.toFixed(4) }}</b></div>
            </div>
            <div v-if="enableSumCheck" class="da-statcard" style="border: 2px solid #2563eb; background: #eff6ff">
              <h3>组分和统计</h3>
              <div class="da-statline"><span>总行数</span><b>{{ sumStats.total }}</b></div>
              <div class="da-statline"><span>有效和</span><b>{{ sumStats.valid }}</b></div>
              <div class="da-statline"><span>正常(99-104%)</span><b>{{ sumStats.normal }}</b></div>
              <div class="da-statline"><span>异常</span><b>{{ sumStats.abnormal }}</b></div>
              <div class="da-statline"><span>正常率</span><b>{{ sumStats.rate }}%</b></div>
            </div>
          </div>
        </div>

        <div v-if="pane === 'schema'">
          <p v-if="!schemaCards.length" class="muted">暂无字段</p>
          <div v-else class="da-statsgrid">
            <div v-for="c in schemaCards" :key="c.name" class="da-statcard">
              <h3>{{ c.name }}</h3>
              <div>
                <span class="tag" :class="c.type === 'Numeric' ? 'tag-g' : 'tag-o'">{{ c.type }}</span>
                <span class="tag tag-o">空值: {{ c.empty }}</span>
              </div>
              <div class="muted" style="font-size: 11px; margin-top: 8px">样例: {{ c.sample }}</div>
            </div>
          </div>
        </div>

        <div v-if="pane === 'ai'">
          <div class="toolbar">
            <select v-model="aiSource" class="input" style="min-width: 240px">
              <option value="sheet">当前表格（已选曲线）</option>
              <option value="server">服务器数据（上方所选设备，全部 TAG）</option>
            </select>
            <label class="muted">小时 <input v-model.number="aiHours" class="input" type="number" min="1" max="2160" style="width: 80px" /></label>
            <label class="check-label"><input v-model="aiSum" type="checkbox" /> 组分和校验</label>
            <button v-permission="'ai.run'" class="btn btn-primary" :disabled="aiLoading" @click="aiRead">{{ aiLoading ? '解读中…' : 'AI 解读' }}</button>
          </div>
          <p v-if="aiError" class="form-error">{{ aiError }}</p>
          <div v-if="aiResult">
            <p class="muted">生成方式：{{ aiResult.generated_by }} · 数据源：{{ aiResult.source === 'server' ? '服务器数据' : '当前表格' }}</p>
            <div style="white-space: pre-wrap; margin: 8px 0; font-size: 13px">{{ aiResult.narrative }}</div>
            <p v-for="(n, i) in aiResult.notes" :key="i" class="muted">{{ n }}</p>
            <h3>发现</h3>
            <div v-for="(f, i) in aiResult.findings" :key="i" style="margin-bottom: 6px">
              <span class="tag" :class="sevClass(f.severity)">{{ f.severity }}</span> {{ f.zh }}
            </div>
            <h3>序列统计</h3>
            <table class="table">
              <thead><tr><th>名称</th><th>点数</th><th>最小</th><th>最大</th><th>均值</th><th>标准差</th><th>趋势</th></tr></thead>
              <tbody>
                <tr v-for="(s, i) in aiResult.series" :key="i">
                  <td>{{ s.name }}</td><td>{{ s.count }}</td><td>{{ s.min }}</td><td>{{ s.max }}</td>
                  <td>{{ s.mean }}</td><td>{{ s.std }}</td><td>{{ s.trend || '-' }}</td>
                </tr>
              </tbody>
            </table>
            <p v-if="aiResult.correlations?.length" class="muted" style="margin-top: 8px">
              相关性 Top：{{ aiResult.correlations.slice(0, 3).map((c) => `${c.a} ↔ ${c.b}: r=${c.r}`).join(' · ') }}
            </p>
          </div>
        </div>
      </section>
    </div>
  </section>
</template>
