<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { errMsg, fmtNum, fmtTime } from '@/modules/shared/format';

/**
 * 云数据（外部数据源）模块（阶段 D 第五期）。
 * 后端 /external 路由在 router.py 以超级管理员依赖整体挂载（无权限码），
 * 非超管打开本页只显示提示（旧页面会逐个接口 403 报错，Vue 版提前说明）。
 * 三个页签与旧页面（js/16-cloud-data/*）一一对应：
 * - 数据源：新建表单（名称/base_url/login_url/账号/密码/四个 CSS 选择器，密码
 *   加密存储不回显）+ 列表 + 测试登录（POST /sources/{id}/test-login，90s）+ 删除；
 *   本期按后端 PUT 补齐编辑（密码留空不改）。
 * - 数据库：新建表单（所属数据源/名称/list_url/下载选择器/格式/期望间隔/
 *   设备列与默认编号/组分列与默认组分/时间列/数值列/自动刷新间隔/下载前步骤 JSON）
 *   + 列表（逐库拉 /health 显示成功率/连续失败/未处理断点）+ 刷新同步
 *   （POST /databases/{id}/refresh，180s）+ 抓取日志 + 删除；本期补编辑（PUT）。
 * - 数据连续性：覆盖率查询（GET /external/coverage + /lab/data-coverage 化验挂钩）
 *   + 断点列表（GET /external/gaps，可按设备/只看未处理）+ 标记已处理。
 * 顶部横幅跳数据管理云同步/历史（Vue 数据页支持 ?tab= 与 ?external_database_id=）。
 */

const auth = useAuthStore();
const router = useRouter();
const isSuper = () => Boolean(auth.user?.is_superuser);

const tab = ref<'src' | 'db' | 'gap'>('src');

function extTagClass(st: string): string {
  const map: Record<string, string> = {
    ok: 'tag-g', success: 'tag-g', untested: 'tag-w', never_run: 'tag-w',
    running: 'tag-w', login_failed: 'tag-r', error: 'tag-r', failed: 'tag-r',
  };
  return map[st] || 'tag-w';
}

// ---------- 数据源 ----------
interface ExternalSourceOut {
  id: number;
  name: string;
  base_url: string;
  login_url: string;
  username: string;
  username_selector: string;
  password_selector: string;
  submit_selector: string;
  login_success_selector?: string | null;
  is_enabled: boolean;
  status: string;
  last_login_at?: string | null;
  last_error?: string | null;
}

const sources = ref<ExternalSourceOut[]>([]);
const srcError = ref('');
const srcForm = ref({
  name: '', base_url: '', login_url: '', username: '', password: '',
  username_selector: "input[name='username']", password_selector: "input[name='password']",
  submit_selector: "button[type='submit']", login_success_selector: '',
});
const srcEditingId = ref<number | null>(null);
const srcMsg = ref('');
const testingId = ref<number | null>(null);

async function loadSources(): Promise<void> {
  srcError.value = '';
  try {
    const rows = (await http.get('/external/sources', { params: { limit: 100 } })) as ExternalSourceOut[];
    sources.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    srcError.value = errMsg(e, '数据源加载失败');
  }
}

function editSource(s: ExternalSourceOut): void {
  srcEditingId.value = s.id;
  srcForm.value = {
    name: s.name, base_url: s.base_url, login_url: s.login_url, username: s.username, password: '',
    username_selector: s.username_selector, password_selector: s.password_selector,
    submit_selector: s.submit_selector, login_success_selector: s.login_success_selector ?? '',
  };
  srcMsg.value = '正在编辑（密码留空表示不修改）';
}

async function saveSource(): Promise<void> {
  srcMsg.value = '';
  const f = srcForm.value;
  if (!f.name.trim() || !f.login_url.trim() || !f.username.trim() || (srcEditingId.value === null && !f.password)) {
    srcMsg.value = '名称、登录页、账号、密码必填';
    return;
  }
  try {
    if (srcEditingId.value === null) {
      await http.post('/external/sources', {
        name: f.name.trim(), base_url: f.base_url.trim() || f.login_url.trim(), login_url: f.login_url.trim(),
        username: f.username.trim(), password: f.password,
        username_selector: f.username_selector, password_selector: f.password_selector,
        submit_selector: f.submit_selector, login_success_selector: f.login_success_selector.trim() || null,
      });
    } else {
      await http.put(`/external/sources/${srcEditingId.value}`, {
        name: f.name.trim(), base_url: f.base_url.trim() || f.login_url.trim(), login_url: f.login_url.trim(),
        username: f.username.trim(), password: f.password || null,
        username_selector: f.username_selector, password_selector: f.password_selector,
        submit_selector: f.submit_selector, login_success_selector: f.login_success_selector.trim() || null,
      });
    }
    srcMsg.value = '已保存';
    srcForm.value.password = '';
    srcEditingId.value = null;
    await loadSources();
  } catch (e) {
    srcMsg.value = `保存失败：${errMsg(e)}`;
  }
}

async function testLogin(s: ExternalSourceOut): Promise<void> {
  testingId.value = s.id;
  try {
    const r = (await http.post(`/external/sources/${s.id}/test-login`, null, { timeout: 90000 })) as { message?: string };
    window.alert(r.message || '登录成功');
  } catch (e) {
    window.alert(`登录失败：${errMsg(e)}`);
  } finally {
    testingId.value = null;
    await loadSources();
  }
}

async function deleteSource(s: ExternalSourceOut): Promise<void> {
  if (!window.confirm('确定删除？关联的数据库配置也会一并删除（已导入的测量数据不受影响）。')) return;
  try {
    await http.delete(`/external/sources/${s.id}`);
    await loadSources();
    await loadDatabases();
  } catch (e) {
    window.alert(`删除失败：${errMsg(e)}`);
  }
}

// ---------- 数据库 ----------
interface ExternalDatabaseOut {
  id: number;
  source_id: number;
  name: string;
  list_url: string;
  download_selector: string;
  pre_download_steps?: Record<string, unknown>[] | null;
  data_format: string;
  device_code_column?: string | null;
  component_column?: string | null;
  time_column?: string | null;
  value_column?: string | null;
  default_device_code?: string | null;
  default_component_name?: string | null;
  auto_refresh_enabled: boolean;
  refresh_interval_minutes?: number | null;
  expected_interval_minutes: number;
  last_synced_at?: string | null;
  last_status: string;
  last_error?: string | null;
  last_rows_imported?: number | null;
}

interface DbHealth {
  success_rate_pct?: number | null;
  consecutive_failures: number;
  unresolved_gaps: number;
}

interface SyncLog {
  id: number;
  started_at?: string | null;
  triggered_by: string;
  status: string;
  file_name?: string | null;
  rows_downloaded: number;
  rows_imported: number;
  gaps_found: number;
  error_message?: string | null;
}

const databases = ref<ExternalDatabaseOut[]>([]);
const health = ref<Map<number, DbHealth | null>>(new Map());
const dbError = ref('');
const dbForm = ref({
  source_id: '', name: '', list_url: '', download_selector: 'text=下载', data_format: 'csv',
  expected_interval_minutes: '60', device_code_column: '', default_device_code: '',
  component_column: '', default_component_name: '', time_column: '', value_column: '',
  refresh_interval_minutes: '', pre_download_steps: '',
});
const dbEditingId = ref<number | null>(null);
const dbMsg = ref('');
const refreshMsg = ref('');
const syncingId = ref<number | null>(null);
const logsFor = ref<number | null>(null);
const logs = ref<SyncLog[]>([]);

async function loadDatabases(): Promise<void> {
  dbError.value = '';
  try {
    const rows = (await http.get('/external/databases', { params: { limit: 200 } })) as ExternalDatabaseOut[];
    databases.value = Array.isArray(rows) ? rows : [];
    const entries = await Promise.all(
      databases.value.map(async (r) => {
        try {
          return [r.id, (await http.get(`/external/databases/${r.id}/health`)) as DbHealth] as const;
        } catch {
          return [r.id, null] as const;
        }
      }),
    );
    health.value = new Map(entries);
  } catch (e) {
    dbError.value = errMsg(e, '数据库加载失败');
  }
}

function editDatabase(d: ExternalDatabaseOut): void {
  dbEditingId.value = d.id;
  dbForm.value = {
    source_id: String(d.source_id), name: d.name, list_url: d.list_url,
    download_selector: d.download_selector, data_format: d.data_format,
    expected_interval_minutes: String(d.expected_interval_minutes),
    device_code_column: d.device_code_column ?? '', default_device_code: d.default_device_code ?? '',
    component_column: d.component_column ?? '', default_component_name: d.default_component_name ?? '',
    time_column: d.time_column ?? '', value_column: d.value_column ?? '',
    refresh_interval_minutes: d.refresh_interval_minutes != null ? String(d.refresh_interval_minutes) : '',
    pre_download_steps: d.pre_download_steps ? JSON.stringify(d.pre_download_steps) : '',
  };
  dbMsg.value = '正在编辑';
}

async function saveDatabase(): Promise<void> {
  dbMsg.value = '';
  const f = dbForm.value;
  let steps: Record<string, unknown>[] | null = null;
  if (f.pre_download_steps.trim()) {
    try {
      steps = JSON.parse(f.pre_download_steps) as Record<string, unknown>[];
    } catch {
      dbMsg.value = '下载前步骤不是合法 JSON';
      return;
    }
  }
  if (!f.source_id || !f.name.trim() || !f.list_url.trim()) {
    dbMsg.value = '请先建数据源，并填写名称和数据页地址';
    return;
  }
  const interval = f.refresh_interval_minutes ? parseInt(f.refresh_interval_minutes, 10) : null;
  const body = {
    name: f.name.trim(), list_url: f.list_url.trim(), download_selector: f.download_selector || 'text=下载',
    pre_download_steps: steps, data_format: f.data_format,
    device_code_column: f.device_code_column.trim() || null, default_device_code: f.default_device_code.trim() || null,
    component_column: f.component_column.trim() || null, default_component_name: f.default_component_name.trim() || null,
    time_column: f.time_column.trim() || null, value_column: f.value_column.trim() || null,
    expected_interval_minutes: parseInt(f.expected_interval_minutes, 10) || 60,
    auto_refresh_enabled: !!interval, refresh_interval_minutes: interval,
  };
  try {
    if (dbEditingId.value === null) {
      await http.post('/external/databases', { source_id: parseInt(f.source_id, 10), ...body });
    } else {
      await http.put(`/external/databases/${dbEditingId.value}`, body);
    }
    dbMsg.value = '已保存';
    dbEditingId.value = null;
    await loadDatabases();
  } catch (e) {
    dbMsg.value = `保存失败：${errMsg(e)}`;
  }
}

async function refreshDb(d: ExternalDatabaseOut): Promise<void> {
  syncingId.value = d.id;
  refreshMsg.value = '正在登录并下载，站点较慢时可能需要一分钟左右…';
  try {
    const r = (await http.post(`/external/databases/${d.id}/refresh`, null, { timeout: 180000 })) as {
      status: string; rows_downloaded: number; rows_imported: number; gaps_found: number; error_message?: string | null;
    };
    refreshMsg.value =
      r.status === 'success'
        ? `同步完成：下载 ${r.rows_downloaded} 行，导入 ${r.rows_imported} 行，发现断点 ${r.gaps_found}${r.error_message ? `（${r.error_message}）` : ''}`
        : `同步失败：${r.error_message || '未知错误'}`;
  } catch (e) {
    refreshMsg.value = `请求失败：${errMsg(e)}`;
  } finally {
    syncingId.value = null;
    await loadDatabases();
  }
}

async function showLogs(d: ExternalDatabaseOut): Promise<void> {
  logsFor.value = d.id;
  logs.value = [];
  try {
    const rows = (await http.get(`/external/databases/${d.id}/logs`, { params: { limit: 20 } })) as SyncLog[];
    logs.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    dbError.value = errMsg(e, '日志加载失败');
  }
}

async function deleteDatabase(d: ExternalDatabaseOut): Promise<void> {
  if (!window.confirm('确定删除？关联的数据库配置也会一并删除（已导入的测量数据不受影响）。')) return;
  try {
    await http.delete(`/external/databases/${d.id}`);
    await loadDatabases();
  } catch (e) {
    window.alert(`删除失败：${errMsg(e)}`);
  }
}

// ---------- 数据连续性 ----------
interface Coverage {
  window_hours: number;
  expected_points: number;
  actual_points: number;
  coverage_pct: number;
  gap_count: number;
  longest_gap_minutes: number;
  last_data_at?: string | null;
  currently_stale: boolean;
}

interface LabCoverage {
  window_minutes: number;
  sample_count: number;
  covered_count: number;
  covered_pct?: number | null;
  items: { sample_id: number; sample_no?: string | null; sampled_at?: string | null; covered: boolean; explained_by_gap_id?: number | null }[];
}

interface GapOut {
  id: number;
  device_id: number;
  component_name: string;
  gap_start: string;
  gap_end: string;
  gap_minutes: number;
  severity: string;
  alarm_id?: number | null;
  resolved: boolean;
}

const gapDeviceId = ref<number | null>(null);
const gapComponent = ref('');
const gapHours = ref(168);
const gapExpected = ref(60);
const coverage = ref<Coverage | null>(null);
const labCoverage = ref<LabCoverage | null>(null);
const covError = ref('');
const gaps = ref<GapOut[]>([]);
const onlyUnresolved = ref(true);
const gapError = ref('');

async function loadCoverage(): Promise<void> {
  covError.value = '';
  coverage.value = null;
  labCoverage.value = null;
  if (gapDeviceId.value == null || !gapComponent.value.trim()) {
    covError.value = '请选择具体设备并填写组分名';
    return;
  }
  try {
    const [c, l] = await Promise.all([
      http.get('/external/coverage', {
        params: {
          device_id: gapDeviceId.value, component_name: gapComponent.value.trim(),
          hours: gapHours.value || 168, expected_interval_minutes: gapExpected.value || 60,
        },
      }) as Promise<Coverage>,
      http.get('/lab/data-coverage', {
        params: { device_id: gapDeviceId.value, component_name: gapComponent.value.trim() },
      }) as Promise<LabCoverage>,
    ]);
    coverage.value = c;
    labCoverage.value = l;
  } catch (e) {
    covError.value = errMsg(e, '覆盖率查询失败');
  }
}

async function loadGaps(): Promise<void> {
  gapError.value = '';
  try {
    const params: Record<string, unknown> = { limit: 200 };
    if (gapDeviceId.value != null) params.device_id = gapDeviceId.value;
    if (onlyUnresolved.value) params.resolved = false;
    const rows = (await http.get('/external/gaps', { params })) as GapOut[];
    gaps.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    gapError.value = errMsg(e, '断点加载失败');
  }
}

async function resolveGap(g: GapOut): Promise<void> {
  try {
    await http.post(`/external/gaps/${g.id}/resolve`);
    await loadGaps();
  } catch (e) {
    window.alert(errMsg(e));
  }
}

function switchTab(t: typeof tab.value): void {
  tab.value = t;
  if (t === 'db') void loadDatabases();
  if (t === 'gap') void loadGaps();
}

onMounted(() => {
  if (!isSuper()) return;
  void loadSources();
  void loadDatabases();
  void loadGaps();
});
</script>

<template>
  <section class="page">
    <h2>云数据</h2>
    <div v-if="!isSuper()" class="alert-item alert-warning">
      云数据源配置仅限超级管理员（后端 /external 路由整体要求超级管理员）。如需查看已同步的数据，请到「数据」页的历史数据中按云数据库筛选。
    </div>
    <template v-else>
      <div class="alert-item alert-normal" style="display: flex; gap: 10px; align-items: center; flex-wrap: wrap">
        <span style="flex: 1; min-width: 280px">
          云数据同步下来的数据会自动进入「数据」页：在历史数据里可按云数据库筛选，在趋势图里可直接出曲线，并同步触发 TAG→报警→维护。
        </span>
        <button class="btn btn-primary" @click="router.push({ path: '/data', query: { tab: 'cloud' } })">数据管理 · 云数据同步 ↗</button>
        <button class="btn" @click="router.push({ path: '/data', query: { tab: 'history' } })">查看已同步的数据 ↗</button>
      </div>

      <div class="tabs">
        <button class="tab-btn" :class="{ active: tab === 'src' }" @click="switchTab('src')">数据源（站点登录）</button>
        <button class="tab-btn" :class="{ active: tab === 'db' }" @click="switchTab('db')">数据库（下载/刷新）</button>
        <button class="tab-btn" :class="{ active: tab === 'gap' }" @click="switchTab('gap')">数据连续性</button>
      </div>

      <div v-if="tab === 'src'">
        <p class="muted">填写厂商云平台的登录信息与 CSS 选择器（用浏览器 F12 检查登录页元素获得）。保存后点“测试登录”验证；密码加密存储，不会再显示。</p>
        <div class="panel" style="margin-top: 0">
          <div class="form-grid">
            <label>名称<input v-model="srcForm.name" class="input" placeholder="如：XX分析仪云平台" /></label>
            <label>站点地址 base_url<input v-model="srcForm.base_url" class="input" placeholder="https://vendor.example.com" /></label>
            <label>登录页 login_url<input v-model="srcForm.login_url" class="input" placeholder="https://vendor.example.com/login" /></label>
            <label>账号<input v-model="srcForm.username" class="input" /></label>
            <label>密码<input v-model="srcForm.password" class="input" type="password" autocomplete="new-password" /></label>
            <label>账号框选择器<input v-model="srcForm.username_selector" class="input" /></label>
            <label>密码框选择器<input v-model="srcForm.password_selector" class="input" /></label>
            <label>登录按钮选择器<input v-model="srcForm.submit_selector" class="input" /></label>
            <label>登录成功标志选择器（建议填）<input v-model="srcForm.login_success_selector" class="input" placeholder="#nav-username" /></label>
          </div>
          <div class="panel-actions">
            <button class="btn btn-primary" @click="saveSource">{{ srcEditingId === null ? '保存数据源' : '保存修改' }}</button>
            <button v-if="srcEditingId !== null" class="btn" @click="srcEditingId = null; srcMsg = ''">取消编辑</button>
            <span v-if="srcMsg" class="muted">{{ srcMsg }}</span>
          </div>
        </div>
        <p v-if="srcError" class="form-error">{{ srcError }}</p>
        <table class="table">
          <thead><tr><th>ID</th><th>名称</th><th>登录页</th><th>账号</th><th>状态</th><th>最近登录</th><th>操作</th></tr></thead>
          <tbody>
            <tr v-for="s in sources" :key="s.id">
              <td>{{ s.id }}</td><td>{{ s.name }}</td><td class="cell-msg">{{ s.login_url }}</td><td>{{ s.username }}</td>
              <td>
                <span class="tag" :class="extTagClass(s.status)">{{ s.status }}</span>
                <div v-if="s.last_error" class="muted cell-msg">{{ s.last_error.slice(0, 160) }}</div>
              </td>
              <td>{{ fmtTime(s.last_login_at) }}</td>
              <td class="row-actions">
                <button class="btn btn-small" :disabled="testingId === s.id" @click="testLogin(s)">{{ testingId === s.id ? '登录中…' : '测试登录' }}</button>
                <button class="btn btn-small" @click="editSource(s)">编辑</button>
                <button class="btn btn-small btn-danger" @click="deleteSource(s)">删除</button>
              </td>
            </tr>
            <tr v-if="sources.length === 0"><td colspan="7" class="muted">尚未配置数据源</td></tr>
          </tbody>
        </table>
      </div>

      <div v-else-if="tab === 'db'">
        <div class="panel" style="margin-top: 0">
          <div class="form-grid">
            <label>所属数据源
              <select v-model="dbForm.source_id" class="input">
                <option value="" disabled>选择数据源</option>
                <option v-for="s in sources" :key="s.id" :value="String(s.id)">{{ s.name }}</option>
              </select>
            </label>
            <label>数据库名称<input v-model="dbForm.name" class="input" placeholder="如：1号分析仪在线数据" /></label>
            <label>数据页地址 list_url<input v-model="dbForm.list_url" class="input" /></label>
            <label>下载按钮选择器<input v-model="dbForm.download_selector" class="input" /></label>
            <label>文件格式
              <select v-model="dbForm.data_format" class="input"><option>csv</option><option>xlsx</option><option>json</option></select>
            </label>
            <label>期望采样间隔（分钟）<input v-model="dbForm.expected_interval_minutes" class="input" type="number" min="1" /></label>
            <label>设备编号列<input v-model="dbForm.device_code_column" class="input" placeholder="列名" /></label>
            <label>默认设备编号<input v-model="dbForm.default_device_code" class="input" placeholder="默认编号" /></label>
            <label>组分列<input v-model="dbForm.component_column" class="input" placeholder="列名" /></label>
            <label>默认组分<input v-model="dbForm.default_component_name" class="input" placeholder="默认组分" /></label>
            <label>时间列<input v-model="dbForm.time_column" class="input" placeholder="留空自动识别" /></label>
            <label>数值列<input v-model="dbForm.value_column" class="input" placeholder="留空自动识别" /></label>
            <label>自动刷新间隔（分钟，留空=仅手动）<input v-model="dbForm.refresh_interval_minutes" class="input" type="number" min="1" /></label>
            <label>下载前步骤（JSON，可选）<input v-model="dbForm.pre_download_steps" class="input" placeholder='[{"action":"click","selector":"#query"}]' /></label>
          </div>
          <div class="panel-actions">
            <button class="btn btn-primary" @click="saveDatabase">{{ dbEditingId === null ? '保存数据库' : '保存修改' }}</button>
            <button v-if="dbEditingId !== null" class="btn" @click="dbEditingId = null; dbMsg = ''">取消编辑</button>
            <span v-if="dbMsg" class="muted">{{ dbMsg }}</span>
          </div>
        </div>
        <div class="toolbar">
          <button class="btn" @click="loadDatabases">刷新列表</button>
          <span v-if="refreshMsg" class="muted">{{ refreshMsg }}</span>
        </div>
        <p v-if="dbError" class="form-error">{{ dbError }}</p>
        <table class="table">
          <thead><tr><th>ID</th><th>名称</th><th>状态</th><th>最近同步</th><th>导入行数</th><th>自动刷新</th><th>成功率/连续失败</th><th>操作</th></tr></thead>
          <tbody>
            <tr v-for="d in databases" :key="d.id">
              <td>{{ d.id }}</td><td>{{ d.name }}</td>
              <td>
                <span class="tag" :class="extTagClass(d.last_status)">{{ d.last_status }}</span>
                <div v-if="d.last_error" class="muted cell-msg">{{ d.last_error.slice(0, 140) }}</div>
              </td>
              <td>{{ fmtTime(d.last_synced_at) }}</td>
              <td>{{ d.last_rows_imported ?? '-' }}</td>
              <td>{{ d.auto_refresh_enabled && d.refresh_interval_minutes ? `每 ${d.refresh_interval_minutes} 分钟` : '仅手动' }}</td>
              <td>
                <template v-if="health.get(d.id)">
                  {{ health.get(d.id)!.success_rate_pct != null ? `${health.get(d.id)!.success_rate_pct}%` : '-' }} / {{ health.get(d.id)!.consecutive_failures }}
                  <span v-if="health.get(d.id)!.unresolved_gaps" class="tag tag-w">{{ health.get(d.id)!.unresolved_gaps }} 个断点</span>
                </template>
                <span v-else>-</span>
              </td>
              <td class="row-actions">
                <button class="btn btn-small" :disabled="syncingId === d.id" @click="refreshDb(d)">{{ syncingId === d.id ? '同步中…' : '刷新' }}</button>
                <button class="btn btn-small" @click="showLogs(d)">日志</button>
                <button class="btn btn-small" @click="editDatabase(d)">编辑</button>
                <button class="btn btn-small" @click="router.push({ path: '/data', query: { tab: 'history', external_database_id: String(d.id) } })">在数据管理中查看</button>
                <button class="btn btn-small btn-danger" @click="deleteDatabase(d)">删除</button>
              </td>
            </tr>
            <tr v-if="databases.length === 0"><td colspan="8" class="muted">尚未配置数据库</td></tr>
          </tbody>
        </table>
        <div v-if="logsFor !== null" style="margin-top: 16px">
          <h3>数据库 #{{ logsFor }} 最近抓取记录</h3>
          <table class="table">
            <thead><tr><th>开始</th><th>触发</th><th>状态</th><th>文件</th><th>下载/导入</th><th>断点</th><th>信息</th></tr></thead>
            <tbody>
              <tr v-for="l in logs" :key="l.id">
                <td>{{ fmtTime(l.started_at) }}</td><td>{{ l.triggered_by }}</td>
                <td><span class="tag" :class="extTagClass(l.status)">{{ l.status }}</span></td>
                <td class="cell-msg">{{ l.file_name || '-' }}</td>
                <td>{{ l.rows_downloaded }} / {{ l.rows_imported }}</td>
                <td>{{ l.gaps_found }}</td>
                <td class="cell-msg">{{ (l.error_message || '').slice(0, 200) }}</td>
              </tr>
              <tr v-if="logs.length === 0"><td colspan="7" class="muted">暂无记录</td></tr>
            </tbody>
          </table>
        </div>
      </div>

      <div v-else>
        <div class="toolbar">
          <DeviceSelect v-model="gapDeviceId" :show-component="false" device-allow-all />
          <input v-model="gapComponent" class="input" placeholder="组分名，如 O2" />
          <label class="check-label">窗口（小时）<input v-model.number="gapHours" class="input" type="number" style="width: 80px" /></label>
          <label class="check-label">期望间隔（分钟）<input v-model.number="gapExpected" class="input" type="number" style="width: 80px" /></label>
          <button class="btn btn-primary" @click="loadCoverage">查询覆盖率 + 化验挂钩</button>
        </div>
        <p v-if="covError" class="form-error">{{ covError }}</p>
        <div v-if="coverage" class="panel" style="margin-top: 0">
          <div class="muted">最近 {{ coverage.window_hours }} 小时数据覆盖率（期望 {{ coverage.expected_points }} 点，实际 {{ coverage.actual_points }} 点）</div>
          <div style="font-size: 26px; font-weight: 700">{{ coverage.coverage_pct }}%</div>
          <div class="pb" style="width: 100%; margin: 8px 0">
            <div :class="coverage.coverage_pct >= 95 ? 'pf-g' : coverage.coverage_pct >= 70 ? 'pf-y' : 'pf-r'" :style="{ width: `${coverage.coverage_pct}%` }"></div>
          </div>
          <div class="muted">
            断点 {{ coverage.gap_count }} 个，最长 {{ fmtNum(coverage.longest_gap_minutes, 0) }} 分钟；最后数据 {{ fmtTime(coverage.last_data_at) }}
            <span v-if="coverage.currently_stale" class="tag tag-r">已停更</span>
          </div>
          <div v-if="labCoverage" style="margin-top: 12px">
            <div class="muted">化验样品在线数据挂钩（窗口 ±{{ labCoverage.window_minutes }} 分钟）</div>
            <div style="font-size: 18px; font-weight: 600">
              {{ labCoverage.covered_pct != null ? `${labCoverage.covered_count} / ${labCoverage.sample_count}（${labCoverage.covered_pct}%）` : '暂无化验样品' }}
            </div>
            <div v-if="labCoverage.items.some((i) => !i.covered)" class="muted">
              无在线数据的样品：
              {{ labCoverage.items.filter((i) => !i.covered).map((i) => `${i.sample_no || `#${i.sample_id}`}（${fmtTime(i.sampled_at)}${i.explained_by_gap_id ? `，断点 #${i.explained_by_gap_id}` : ''}）`).join('、') }}
            </div>
          </div>
        </div>
        <div class="toolbar">
          <button class="btn" @click="loadGaps">刷新断点列表</button>
          <label class="check-label"><input v-model="onlyUnresolved" type="checkbox" @change="loadGaps" /> 只看未处理</label>
        </div>
        <p v-if="gapError" class="form-error">{{ gapError }}</p>
        <table class="table">
          <thead><tr><th>设备</th><th>组分</th><th>断点开始</th><th>断点结束</th><th>时长（分）</th><th>级别</th><th>报警</th><th>操作</th></tr></thead>
          <tbody>
            <tr v-for="g in gaps" :key="g.id">
              <td>#{{ g.device_id }}</td>
              <td>{{ g.component_name }}</td>
              <td>{{ fmtTime(g.gap_start) }}</td>
              <td>{{ fmtTime(g.gap_end) }}</td>
              <td>{{ Math.round(g.gap_minutes) }}</td>
              <td><span class="tag" :class="g.severity === 'critical' ? 'tag-r' : g.severity === 'warning' ? 'tag-w' : 'tag-o'">{{ g.severity }}</span></td>
              <td>{{ g.alarm_id ? `#${g.alarm_id}` : '-' }}</td>
              <td class="row-actions">
                <span v-if="g.resolved" class="muted">已处理</span>
                <button v-else class="btn btn-small" @click="resolveGap(g)">标记已处理</button>
              </td>
            </tr>
            <tr v-if="gaps.length === 0"><td colspan="8" class="muted">没有断点记录</td></tr>
          </tbody>
        </table>
      </div>
    </template>
  </section>
</template>
