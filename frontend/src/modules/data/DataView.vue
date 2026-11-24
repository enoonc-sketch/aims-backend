<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { RouterLink, useRoute } from 'vue-router';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import MultiTrendChart, { type ChartSeries } from './MultiTrendChart.vue';

/**
 * 数据模块（阶段 D 第三期）。
 * 旧页面（frontend_src/html/pages/data.html + js/09-data/*.js）四个页签，Vue 版一一对应：
 *   1. 导入：目标设备下拉（GET /devices?limit=200）+ 模板下载（/analysis/import/template，
 *      旧页数据导入用的也是这个模板）+ 上传 POST /measurements/import（measurement.import，
 *      FormData 带 device_id）→ 结果（读取行数/入库点数/格式/时间列/识别列/警告）；
 *      导入记录 GET /measurements/imports?limit=50&source=（本地/云统一列表），
 *      删除批次 DELETE /measurements/imports/{id}（data.delete，旧页按 admin 角色显隐，
 *      Vue 按权限码），「查看数据」跳历史页签并按 import_id 过滤。
 *   2. 趋势图：设备 → 组分多选（GET /measurements/components?device_id=，默认勾前两个）
 *      + Hours（默认 168）→ GET /measurements/trend（components 重复参数），多序列 SVG
 *      （MultiTrendChart 复刻旧 dmTrendSvg）。
 *   3. 历史：设备/组分/来源/起止时间过滤 → GET /measurements/history（limit=50 服务端分页，
 *      上一页/下一页），导出本页 CSV（前端拼，含 BOM，与旧 dmExportHistory 一致）；
 *      支持 import_id / external_database_id 批次过滤（从导入/云页签跳入，带筛选标签可清除）。
 *   4. 云数据同步：GET /external/databases?limit=200 + GET /measurements/imports?source=cloud
 *      汇总已存点数；「立即同步」POST /external/databases/{id}/refresh（180s 超时，与旧一致）。
 *      注意：external 路由在后端是超管专属（router.py _admin 依赖），无权限码可挂，
 *      按钮按 is_superuser 显隐，非超管打开此页签会看到后端 403 提示。
 * 旧页面的程序化跳转（dmOpenHistory/dmOpenTrend，供云数据页等跨页调用）属跨模块联动，
 * 本期只做本页内的页签跳转；ext 模块迁移时再回接。
 */

interface DeviceLite {
  id: number;
  device_code: string;
  name: string;
}

interface ImportResult {
  import_id: number;
  file_name: string;
  device_id: number;
  row_count: number;
  rows_inserted: number;
  columns_detected: string[];
  time_column: string;
  format: string;
  status: string;
  warnings: string[];
}

interface ImportBatchOut {
  id: number;
  file_name: string;
  device_id?: number | null;
  device_code?: string | null;
  row_count: number;
  column_count: number;
  status: string;
  source: string;
  external_database_id?: number | null;
  external_database_name?: string | null;
  rows_stored: number;
  created_at?: string | null;
}

interface HistoryRow {
  time: string;
  device_id: number;
  device_code?: string | null;
  component_name: string;
  value: number;
  quality: string;
  source: string;
  import_id?: number | null;
  source_name?: string | null;
}

interface HistoryPage {
  total: number;
  limit: number;
  offset: number;
  items: HistoryRow[];
}

interface ExternalDatabaseOut {
  id: number;
  name: string;
  last_synced_at?: string | null;
  last_status: string;
  last_error?: string | null;
  last_rows_imported: number;
  auto_refresh_enabled: boolean;
  refresh_interval_minutes?: number | null;
}

interface ExternalSyncResult {
  rows_downloaded: number;
  rows_imported: number;
  gaps_found: number;
  status: string;
  error_message?: string | null;
}

const auth = useAuthStore();
const route = useRoute();
const tab = ref<'import' | 'trend' | 'history' | 'cloud'>('import');

function fmtTime(t?: string | null): string {
  return t ? t.replace('T', ' ').slice(0, 19) : '-';
}

function srcLabel(src: string): string {
  return src === 'cloud' ? '☁ 云数据' : '本地';
}

function srcClass(src: string): string {
  return src === 'cloud' ? 'tag-g' : 'tag-o';
}

// ---------- 设备下拉（四个页签共用，旧 dmLoadDevices） ----------
const devices = ref<DeviceLite[]>([]);
const devicesError = ref('');

async function loadDevices(): Promise<void> {
  try {
    const rows = (await http.get('/devices', { params: { limit: 200 } })) as DeviceLite[];
    devices.value = Array.isArray(rows) ? rows : [];
    if (!impDevice.value && devices.value.length) impDevice.value = String(devices.value[0].id);
    if (!trendDevice.value && devices.value.length) {
      trendDevice.value = String(devices.value[0].id);
      await loadComponents();
    }
  } catch (e) {
    devicesError.value = e instanceof Error ? e.message : '设备加载失败';
  }
}

// ---------- 页签 1：导入 ----------
const impDevice = ref('');
const impFileInput = ref<HTMLInputElement | null>(null);
const impStatus = ref('');
const impResult = ref<ImportResult | null>(null);
const impSourceFilter = ref('');
const imports = ref<ImportBatchOut[]>([]);
const importsError = ref('');

async function uploadMeasurements(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  if (!impDevice.value) {
    impStatus.value = '请先选择目标设备（没有设备请先到「设备」添加）';
    return;
  }
  impStatus.value = '导入中…';
  impResult.value = null;
  try {
    const fd = new FormData();
    fd.append('file', file);
    fd.append('device_id', impDevice.value);
    const r = (await http.post('/measurements/import', fd)) as ImportResult;
    impResult.value = r;
    impStatus.value = '';
    await loadImports();
  } catch (e) {
    impStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  }
}

async function loadImports(): Promise<void> {
  importsError.value = '';
  try {
    const params: Record<string, unknown> = { limit: 50 };
    if (impSourceFilter.value) params.source = impSourceFilter.value;
    const rows = (await http.get('/measurements/imports', { params })) as ImportBatchOut[];
    imports.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    importsError.value = e instanceof Error ? e.message : '导入记录加载失败';
  }
}

async function deleteImport(id: number): Promise<void> {
  if (!window.confirm('删除这个导入批次及其全部测量行？删除后无法恢复。')) return;
  try {
    await http.delete(`/measurements/imports/${id}`);
    await loadImports();
  } catch (e) {
    importsError.value = e instanceof Error ? e.message : '删除失败';
  }
}

function downloadTemplate(path: string): void {
  window.open(`/api/v1${path}`, '_blank');
}

// ---------- 页签 2：趋势图 ----------
const trendDevice = ref('');
const trendHours = ref(168);
const componentList = ref<string[]>([]);
const selectedComponents = ref<string[]>([]);
const trendMsg = ref('');
const trendSeries = ref<ChartSeries[]>([]);

async function loadComponents(): Promise<void> {
  componentList.value = [];
  selectedComponents.value = [];
  if (!trendDevice.value) return;
  try {
    const list = (await http.get('/measurements/components', { params: { device_id: trendDevice.value } })) as string[];
    componentList.value = Array.isArray(list) ? list : [];
    // 旧 dmLoadComponents：无既有勾选时默认勾前两个
    selectedComponents.value = componentList.value.slice(0, 2);
  } catch (e) {
    trendMsg.value = e instanceof Error ? e.message : '组分加载失败';
  }
}

async function renderTrend(): Promise<void> {
  if (!trendDevice.value) {
    trendMsg.value = '请选择设备';
    return;
  }
  if (!selectedComponents.value.length) {
    trendMsg.value = '请至少勾选一个曲线字段';
    return;
  }
  trendMsg.value = '加载中…';
  try {
    const params = new URLSearchParams();
    params.set('device_id', trendDevice.value);
    params.set('hours', String(trendHours.value || 168));
    selectedComponents.value.forEach((c) => params.append('components', c));
    const series = (await http.get(`/measurements/trend?${params.toString()}`, { timeout: 20000 })) as Array<{
      component_name: string;
      points: Array<{ time: string; value: number }>;
    }>;
    trendSeries.value = series.map((s) => ({
      name: s.component_name,
      points: s.points.map((p) => ({ x: new Date(p.time).getTime(), y: p.value })),
    }));
    const n = trendSeries.value.reduce((a, s) => a + s.points.length, 0);
    trendMsg.value = n ? `共 ${n} 个数据点` : '所选时间窗口内没有数据（可加大 Hours）';
  } catch (e) {
    trendSeries.value = [];
    trendMsg.value = e instanceof Error ? e.message : '趋势加载失败';
  }
}

// ---------- 页签 3：历史数据 ----------
const hisDevice = ref('');
const hisComponent = ref('');
const hisSource = ref('');
const hisStart = ref('');
const hisEnd = ref('');
const hisLimit = 50;
const hisOffset = ref(0);
const hisTotal = ref(0);
const hisRows = ref<HistoryRow[]>([]);
const hisError = ref('');
const hisLoading = ref(false);
// 批次过滤（从导入/云页签跳入时设置，与旧 dmHis.external_database_id/import_id 一致）
const hisImportId = ref<number | null>(null);
const hisExternalDbId = ref<number | null>(null);
const hisFilterLabel = computed(() => {
  if (hisExternalDbId.value != null) return `云数据库 #${hisExternalDbId.value}`;
  if (hisImportId.value != null) return `导入批次 #${hisImportId.value}`;
  return '';
});

const hisPageInfo = computed(() => {
  const from = hisTotal.value ? hisOffset.value + 1 : 0;
  const to = Math.min(hisOffset.value + hisLimit, hisTotal.value);
  return `第 ${from}–${to} 条 / 共 ${hisTotal.value} 条`;
});

async function loadHistory(offset: number): Promise<void> {
  hisLoading.value = true;
  hisError.value = '';
  try {
    const params: Record<string, unknown> = { limit: hisLimit, offset: Math.max(0, offset) };
    if (hisDevice.value) params.device_id = hisDevice.value;
    if (hisComponent.value.trim()) params.component_name = hisComponent.value.trim();
    if (hisSource.value) params.source = hisSource.value;
    if (hisExternalDbId.value != null) params.external_database_id = hisExternalDbId.value;
    if (hisImportId.value != null) params.import_id = hisImportId.value;
    if (hisStart.value) params.start = new Date(hisStart.value).toISOString();
    if (hisEnd.value) params.end = new Date(hisEnd.value).toISOString();
    const page = (await http.get('/measurements/history', { params, timeout: 20000 })) as HistoryPage;
    hisOffset.value = page.offset;
    hisTotal.value = page.total;
    hisRows.value = page.items;
  } catch (e) {
    hisError.value = e instanceof Error ? e.message : '历史数据加载失败';
  } finally {
    hisLoading.value = false;
  }
}

function clearHisFilter(): void {
  hisImportId.value = null;
  hisExternalDbId.value = null;
  void loadHistory(0);
}

function openHistoryForImport(r: ImportBatchOut): void {
  hisImportId.value = r.id;
  hisExternalDbId.value = null;
  hisDevice.value = r.device_id != null ? String(r.device_id) : '';
  hisSource.value = '';
  tab.value = 'history';
  void loadHistory(0);
}

function openHistoryForCloud(db: ExternalDatabaseOut): void {
  hisExternalDbId.value = db.id;
  hisImportId.value = null;
  hisSource.value = 'cloud';
  tab.value = 'history';
  void loadHistory(0);
}

function openTrendForDevice(deviceId: number): void {
  trendDevice.value = String(deviceId);
  tab.value = 'trend';
  void loadComponents().then(renderTrend);
}

// 旧 dmExportHistory：导出当前页为 CSV（带 BOM）
function exportHistory(): void {
  if (!hisRows.value.length) {
    hisError.value = '当前页没有数据';
    return;
  }
  const lines = ['time,device,component,value,quality,source,source_name'].concat(
    hisRows.value.map((r) =>
      [r.time, r.device_code || r.device_id, r.component_name, r.value, r.quality, r.source, r.source_name || '']
        .map((v) => `"${String(v).replace(/"/g, '""')}"`)
        .join(','),
    ),
  );
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([`\ufeff${lines.join('\n')}`], { type: 'text/csv;charset=utf-8' }));
  a.download = 'history_data.csv';
  a.click();
  URL.revokeObjectURL(a.href);
}

// ---------- 页签 4：云数据同步 ----------
const cloudDbs = ref<ExternalDatabaseOut[]>([]);
const cloudStored = ref<Map<number, number>>(new Map());
const cloudError = ref('');
const cloudMsg = ref('');
const syncingId = ref<number | null>(null);

function cloudStatusClass(s: string): string {
  return s === 'success' ? 'tag-g' : s === 'failed' || s === 'error' ? 'tag-r' : 'tag-w';
}

async function loadCloud(): Promise<void> {
  cloudError.value = '';
  try {
    const [dbs, batches] = await Promise.all([
      http.get('/external/databases', { params: { limit: 200 } }) as Promise<ExternalDatabaseOut[]>,
      (http.get('/measurements/imports', { params: { source: 'cloud', limit: 200 } }) as Promise<ImportBatchOut[]>).catch(
        () => [] as ImportBatchOut[],
      ),
    ]);
    cloudDbs.value = Array.isArray(dbs) ? dbs : [];
    const stored = new Map<number, number>();
    (batches || []).forEach((b) => {
      if (b.external_database_id != null) stored.set(b.external_database_id, (stored.get(b.external_database_id) || 0) + b.rows_stored);
    });
    cloudStored.value = stored;
  } catch (e) {
    cloudError.value = e instanceof Error ? e.message : '云数据库加载失败';
  }
}

async function cloudSync(db: ExternalDatabaseOut): Promise<void> {
  syncingId.value = db.id;
  cloudMsg.value = '正在登录并下载，站点较慢时可能需要一分钟左右…';
  try {
    const r = (await http.post(`/external/databases/${db.id}/refresh`, null, { timeout: 180000 })) as ExternalSyncResult;
    cloudMsg.value =
      r.status === 'success'
        ? `完成：下载 ${r.rows_downloaded} 行，新增 ${r.rows_imported} 行，发现断点 ${r.gaps_found} 个${r.error_message ? `（${r.error_message}）` : ''} — 数据已进入「数据管理」`
        : `失败：${r.error_message || '未知错误'}`;
    await loadCloud();
    await loadImports();
  } catch (e) {
    cloudMsg.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    syncingId.value = null;
  }
}

function switchTab(t: typeof tab.value): void {
  tab.value = t;
  if (t === 'import') void loadImports();
  if (t === 'trend') void loadComponents();
  if (t === 'history') void loadHistory(0);
  if (t === 'cloud') void loadCloud();
}

onMounted(async () => {
  await loadDevices();
  await loadImports();
  // 阶段 D 第五期：支持从云数据页深链跳入（?tab=cloud|history&external_database_id=&import_id=&source=），
  // 与旧 dmShowTab('cloud') / dmOpenHistory({external_database_id}) 语义一致
  const q = route.query;
  const tabParam = typeof q.tab === 'string' ? q.tab : '';
  if (tabParam === 'import' || tabParam === 'trend' || tabParam === 'history' || tabParam === 'cloud') {
    if (typeof q.external_database_id === 'string' && q.external_database_id) {
      hisExternalDbId.value = Number(q.external_database_id);
      hisSource.value = 'cloud';
    }
    if (typeof q.import_id === 'string' && q.import_id) {
      hisImportId.value = Number(q.import_id);
    }
    if (typeof q.source === 'string' && q.source) {
      hisSource.value = q.source;
    }
    switchTab(tabParam);
  }
});
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>数据管理</h2>
    </div>
    <p v-if="devicesError" class="form-error">{{ devicesError }}</p>

    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'import' }" @click="switchTab('import')">导入</button>
      <button class="tab-btn" :class="{ active: tab === 'trend' }" @click="switchTab('trend')">趋势图</button>
      <button class="tab-btn" :class="{ active: tab === 'history' }" @click="switchTab('history')">历史数据</button>
      <button class="tab-btn" :class="{ active: tab === 'cloud' }" @click="switchTab('cloud')">云数据同步</button>
    </div>

    <!-- 导入 -->
    <div v-if="tab === 'import'">
      <div class="toolbar">
        <label>目标设备
          <select v-model="impDevice" class="input">
            <option value="">请选择设备</option>
            <option v-for="d in devices" :key="d.id" :value="String(d.id)">{{ d.device_code }} {{ d.name }}</option>
          </select>
        </label>
        <button v-permission="'measurement.import'" class="btn btn-primary" @click="impFileInput?.click()">选择文件导入</button>
        <button class="btn btn-link" @click="downloadTemplate('/analysis/import/template')">下载模板</button>
        <input ref="impFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadMeasurements" />
        <span class="muted">支持 CSV、Excel 格式</span>
      </div>
      <p v-if="impStatus" class="muted">{{ impStatus }}</p>
      <div v-if="impResult" class="panel">
        <strong>{{ impResult.file_name }}</strong>：读取 {{ impResult.row_count }} 行，入库 {{ impResult.rows_inserted }} 个数据点
        <div class="muted">格式：{{ impResult.format }}，时间列：{{ impResult.time_column }}，识别列：{{ impResult.columns_detected.join(', ') }}</div>
        <div v-if="impResult.warnings?.length" class="warn-text">{{ impResult.warnings.slice(0, 8).join('；') }}</div>
        <div class="panel-actions">
          <button class="btn" @click="openHistoryForImport({ id: impResult.import_id, device_id: impResult.device_id } as ImportBatchOut)">在历史数据中查看</button>
          <button class="btn" @click="openTrendForDevice(impResult.device_id)">看趋势图</button>
        </div>
      </div>

      <div class="toolbar" style="margin-top: 20px">
        <h3 style="margin: 0">导入记录</h3>
        <select v-model="impSourceFilter" class="input" @change="loadImports">
          <option value="">全部来源</option>
          <option value="local">本地导入</option>
          <option value="cloud">云数据同步</option>
        </select>
        <button class="btn" @click="loadImports">刷新</button>
        <span class="muted">云数据同步下来的数据会自动登记在这里，与手动导入统一管理</span>
      </div>
      <p v-if="importsError" class="form-error">{{ importsError }}</p>
      <table class="table">
        <thead><tr><th>ID</th><th>来源</th><th>文件 / 云数据库</th><th>设备</th><th>读取行数</th><th>入库点数</th><th>状态</th><th>时间</th><th>操作</th></tr></thead>
        <tbody>
          <tr v-for="r in imports" :key="r.id">
            <td>{{ r.id }}</td>
            <td><span class="tag" :class="srcClass(r.source)">{{ srcLabel(r.source) }}</span></td>
            <td>
              <template v-if="r.source === 'cloud'">☁ {{ r.external_database_name || `数据库#${r.external_database_id}` }}<div class="muted">{{ r.file_name }}</div></template>
              <template v-else>{{ r.file_name }}</template>
            </td>
            <td>{{ r.device_code || '-' }}</td>
            <td>{{ r.row_count }}</td>
            <td>{{ r.rows_stored }}</td>
            <td><span class="tag" :class="r.status === 'done' ? 'tag-g' : r.status === 'failed' ? 'tag-r' : 'tag-w'">{{ r.status }}</span></td>
            <td>{{ fmtTime(r.created_at) }}</td>
            <td class="row-actions">
              <button class="btn btn-small" @click="openHistoryForImport(r)">查看数据</button>
              <button v-permission="'data.delete'" class="btn btn-small btn-danger" @click="deleteImport(r.id)">删除</button>
            </td>
          </tr>
          <tr v-if="imports.length === 0"><td colspan="9" class="muted">暂无导入记录</td></tr>
        </tbody>
      </table>
    </div>

    <!-- 趋势图 -->
    <div v-if="tab === 'trend'">
      <div class="toolbar">
        <label>设备
          <select v-model="trendDevice" class="input" @change="loadComponents">
            <option value="">请选择设备</option>
            <option v-for="d in devices" :key="d.id" :value="String(d.id)">{{ d.device_code }} {{ d.name }}</option>
          </select>
        </label>
        <label>Hours <input v-model.number="trendHours" class="input" type="number" min="1" max="87600" style="width: 90px" /></label>
        <button class="btn btn-primary" @click="renderTrend">生成图表</button>
        <span class="muted">{{ trendMsg }}</span>
      </div>
      <div class="toolbar">
        <span class="muted">曲线字段（可多选；数据包含本地导入与云数据同步）：</span>
        <span v-if="!trendDevice" class="muted">请先选择设备</span>
        <span v-else-if="componentList.length === 0" class="muted">该设备暂无数据 — 先导入文件，或在「云数据」里同步</span>
        <label v-for="c in componentList" :key="c" class="check-label">
          <input v-model="selectedComponents" type="checkbox" :value="c" /> {{ c }}
        </label>
      </div>
      <MultiTrendChart :series="trendSeries" />
    </div>

    <!-- 历史数据 -->
    <div v-if="tab === 'history'">
      <div class="toolbar">
        <select v-model="hisDevice" class="input">
          <option value="">全部设备</option>
          <option v-for="d in devices" :key="d.id" :value="String(d.id)">{{ d.device_code }} {{ d.name }}</option>
        </select>
        <input v-model="hisComponent" class="input" placeholder="组分，如 O2（留空=全部）" style="width: 180px" />
        <select v-model="hisSource" class="input">
          <option value="">全部来源</option>
          <option value="local">本地导入</option>
          <option value="cloud">云数据同步</option>
        </select>
        <label class="muted">从 <input v-model="hisStart" class="input" type="datetime-local" /></label>
        <label class="muted">到 <input v-model="hisEnd" class="input" type="datetime-local" /></label>
        <button class="btn btn-primary" @click="loadHistory(0)">查询</button>
        <button class="btn" @click="exportHistory">导出本页CSV</button>
      </div>
      <div v-if="hisFilterLabel" style="margin-bottom: 8px">
        <span class="tag tag-g">筛选：{{ hisFilterLabel }}</span>
        <button class="btn btn-link" @click="clearHisFilter">清除</button>
      </div>
      <p v-if="hisError" class="form-error">{{ hisError }}</p>
      <p v-if="hisLoading" class="muted">加载中…</p>
      <table v-else class="table">
        <thead><tr><th>时间</th><th>设备</th><th>组分</th><th>数值</th><th>质量</th><th>来源</th><th>文件 / 云数据库</th></tr></thead>
        <tbody>
          <tr v-for="(r, i) in hisRows" :key="i">
            <td>{{ fmtTime(r.time) }}</td>
            <td>{{ r.device_code || `#${r.device_id}` }}</td>
            <td>{{ r.component_name }}</td>
            <td>{{ r.value }}</td>
            <td>{{ r.quality }}</td>
            <td><span class="tag" :class="srcClass(r.source)">{{ srcLabel(r.source) }}</span></td>
            <td>{{ r.source_name || '-' }}</td>
          </tr>
          <tr v-if="hisRows.length === 0"><td colspan="7" class="muted">没有符合条件的数据</td></tr>
        </tbody>
      </table>
      <div class="pager">
        <button class="btn btn-small" :disabled="hisOffset <= 0" @click="loadHistory(hisOffset - hisLimit)">上一页</button>
        <button class="btn btn-small" :disabled="hisOffset + hisLimit >= hisTotal" @click="loadHistory(hisOffset + hisLimit)">下一页</button>
        <span class="muted">{{ hisPageInfo }}</span>
      </div>
    </div>

    <!-- 云数据同步 -->
    <div v-if="tab === 'cloud'">
      <div class="toolbar">
        <span class="muted" style="flex: 1">这里是「云数据」里已配置的厂商云平台数据库。同步成功后，数据自动写入本页的历史数据 / 趋势图，并进入 TAG→报警→维护 流程。</span>
        <button class="btn" @click="loadCloud">刷新</button>
        <RouterLink class="btn btn-primary" to="/ext">配置云数据源 ↗</RouterLink>
      </div>
      <p v-if="cloudMsg" class="muted">{{ cloudMsg }}</p>
      <p v-if="cloudError" class="form-error">{{ cloudError }}</p>
      <table v-else class="table">
        <thead><tr><th>ID</th><th>云数据库</th><th>状态</th><th>最近同步</th><th>本次入库</th><th>已存点数</th><th>自动刷新</th><th>操作</th></tr></thead>
        <tbody>
          <tr v-for="r in cloudDbs" :key="r.id">
            <td>{{ r.id }}</td>
            <td>{{ r.name }}</td>
            <td>
              <span class="tag" :class="cloudStatusClass(r.last_status)">{{ r.last_status }}</span>
              <div v-if="r.last_error" class="muted cell-msg">{{ r.last_error.slice(0, 140) }}</div>
            </td>
            <td>{{ fmtTime(r.last_synced_at) }}</td>
            <td>{{ r.last_rows_imported }}</td>
            <td>{{ cloudStored.get(r.id) || 0 }}</td>
            <td>{{ r.auto_refresh_enabled && r.refresh_interval_minutes ? `每 ${r.refresh_interval_minutes} 分钟` : '仅手动' }}</td>
            <td class="row-actions">
              <!-- external 路由后端为超管专属，无权限码；按 is_superuser 显隐 -->
              <button v-if="auth.user?.is_superuser" class="btn btn-small btn-primary" :disabled="syncingId === r.id" @click="cloudSync(r)">
                {{ syncingId === r.id ? '同步中…' : '立即同步' }}
              </button>
              <button class="btn btn-small" @click="openHistoryForCloud(r)">查看数据</button>
            </td>
          </tr>
          <tr v-if="cloudDbs.length === 0"><td colspan="8" class="muted">尚未配置云数据库 — 点右上角「配置云数据源」</td></tr>
        </tbody>
      </table>
    </div>
  </section>
</template>
