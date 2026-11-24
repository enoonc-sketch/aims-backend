<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import TrendChart, { type TrendPoint } from './TrendChart.vue';

/**
 * 设备模块（阶段 D 第二期；第四期回接 AI 入口）。
 * 旧页面（frontend_src/html/pages/dev.html + js/08-dashboard.js renderDevices）实际行为：
 *   - GET /devices?limit=200 全量拉取，前端按搜索文本 + 状态标签做客户端过滤；
 *   - 列：ID(device_code)/Name/Model("Model #id")/Protocol/Status 标签/Health 进度条/AI 按钮；
 *   - 「Add Device」按钮在旧页面只是 alert 占位（openAddDevice 未实现），无详情/编辑/删除 UI；
 *   - 另有批量导入（POST /devices/import）、模板下载、TAG 导入（POST /devices/tags/import）。
 * 本模块复用同一批 API：列表/过滤口径与旧页面一致（客户端过滤），另按任务要求补齐
 * 详情、新增/编辑/删除表单（后端 POST/PATCH/DELETE /devices 均须 device.write，删除亦然，
 * 非超管门）。第四期回接旧「问 AI」行按钮（aiOpenForIdx：带设备上下文跳 AI 中心诊断页签）
 * 与工具栏「AI 选型」入口（aiOpenSelection：跳选型页签）。
 */

const router = useRouter();

interface DeviceComponent {
  id: number;
  component_name: string;
  unit: string;
  is_major: boolean;
  low_limit?: number | null;
  high_limit?: number | null;
  gateway_id?: number | null;
  tag_address?: string | null;
}

interface DeviceOut {
  id: number;
  device_code: string;
  name: string;
  model_id?: number | null;
  protocol: string;
  location?: string | null;
  status: string;
  health_score: number;
  ip_address?: string | null;
  installed_at?: string | null;
  created_at: string;
  updated_at: string;
  components: DeviceComponent[];
}

interface ImportResult {
  file_name: string;
  row_count: number;
  inserted: number;
  updated: number;
  skipped: number;
  status: string;
  warnings: string[];
}

const devices = ref<DeviceOut[]>([]);
const loading = ref(true);
const error = ref('');
const search = ref('');
const statusFilter = ref('');

// 与旧页面一致：limit=200 全量拉取后客户端过滤（旧 filterDevices 按行文本 + 状态标签匹配）
const filtered = computed(() => {
  const q = search.value.trim().toLowerCase();
  const st = statusFilter.value;
  return devices.value.filter((d) => {
    if (st && d.status !== st) return false;
    if (!q) return true;
    const text = `${d.device_code} ${d.name} ${d.model_id ? `Model #${d.model_id}` : ''} ${d.protocol} ${d.status} ${d.location ?? ''}`.toLowerCase();
    return text.includes(q);
  });
});

// 客户端分页（旧页面无分页 UI，本期按任务要求补齐，过滤后分页）
const PAGE_SIZE = 20;
const page = ref(1);
const pageCount = computed(() => Math.max(1, Math.ceil(filtered.value.length / PAGE_SIZE)));
const pageRows = computed(() => filtered.value.slice((page.value - 1) * PAGE_SIZE, page.value * PAGE_SIZE));

function onFilterChange(): void {
  page.value = 1;
}

function statusTagClass(status: string): string {
  // 旧 renderDevices：online=tg(绿) offline=to(灰) warning=tw(黄) 其余=tr(红)
  return status === 'online' ? 'tag-g' : status === 'offline' ? 'tag-o' : status === 'warning' ? 'tag-w' : 'tag-r';
}

function healthClass(health: number): string {
  // 旧 renderDevices：>=80 绿、>=50 黄、其余红
  return health >= 80 ? 'pf-g' : health >= 50 ? 'pf-y' : 'pf-r';
}

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const rows = (await http.get('/devices', { params: { limit: 200 } })) as DeviceOut[];
    devices.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = e instanceof Error ? e.message : '设备加载失败';
  } finally {
    loading.value = false;
  }
}

// ---------- 详情 ----------
const detail = ref<DeviceOut | null>(null);
const detailError = ref('');
const trendComponent = ref('');
const trendPoints = ref<TrendPoint[]>([]);
const trendError = ref('');

async function openDetail(d: DeviceOut): Promise<void> {
  detailError.value = '';
  trendError.value = '';
  trendPoints.value = [];
  try {
    detail.value = (await http.get(`/devices/${d.id}`)) as DeviceOut;
    trendComponent.value = detail.value.components[0]?.component_name ?? '';
    if (trendComponent.value) await loadTrend();
  } catch (e) {
    detailError.value = e instanceof Error ? e.message : '详情加载失败';
  }
}

async function loadTrend(): Promise<void> {
  if (!detail.value || !trendComponent.value) return;
  trendError.value = '';
  try {
    const series = (await http.get('/measurements/trend', {
      params: { device_id: detail.value.id, components: trendComponent.value, hours: 24 },
    })) as Array<{ component_name: string; points: TrendPoint[] }>;
    trendPoints.value = series[0]?.points ?? [];
  } catch (e) {
    trendPoints.value = [];
    trendError.value = e instanceof Error ? e.message : '趋势加载失败';
  }
}

// ---------- 新增 / 编辑 / 删除（旧页面无此 UI，本期按后端 DeviceCreate/DeviceUpdate 补齐） ----------
interface DeviceForm {
  device_code: string;
  name: string;
  model_id: string;
  protocol: string;
  location: string;
  status: string;
  health_score: string;
  ip_address: string;
  installed_at: string;
}

const formVisible = ref(false);
const editingId = ref<number | null>(null);
const form = ref<DeviceForm>({
  device_code: '', name: '', model_id: '', protocol: 'Modbus TCP',
  location: '', status: 'offline', health_score: '100', ip_address: '', installed_at: '',
});
const formError = ref('');
const saving = ref(false);

function openCreate(): void {
  editingId.value = null;
  form.value = {
    device_code: '', name: '', model_id: '', protocol: 'Modbus TCP',
    location: '', status: 'offline', health_score: '100', ip_address: '', installed_at: '',
  };
  formError.value = '';
  formVisible.value = true;
}

function openEdit(d: DeviceOut): void {
  editingId.value = d.id;
  form.value = {
    device_code: d.device_code,
    name: d.name,
    model_id: d.model_id != null ? String(d.model_id) : '',
    protocol: d.protocol || 'Modbus TCP',
    location: d.location ?? '',
    status: d.status || 'offline',
    health_score: String(d.health_score ?? 100),
    ip_address: d.ip_address ?? '',
    installed_at: d.installed_at ?? '',
  };
  formError.value = '';
  formVisible.value = true;
}

async function saveDevice(): Promise<void> {
  formError.value = '';
  const f = form.value;
  if (!f.name.trim()) {
    formError.value = '名称必填';
    return;
  }
  saving.value = true;
  try {
    if (editingId.value === null) {
      if (!f.device_code.trim()) {
        formError.value = '设备编号必填';
        saving.value = false;
        return;
      }
      await http.post('/devices', {
        device_code: f.device_code.trim(),
        name: f.name.trim(),
        model_id: f.model_id ? Number(f.model_id) : null,
        protocol: f.protocol || 'Modbus TCP',
        location: f.location || null,
        status: f.status,
        health_score: f.health_score ? Number(f.health_score) : 100,
        ip_address: f.ip_address || null,
        installed_at: f.installed_at || null,
      });
    } else {
      // DeviceUpdate 不含 device_code/model_id/installed_at，只提交可改字段
      await http.patch(`/devices/${editingId.value}`, {
        name: f.name.trim(),
        protocol: f.protocol || 'Modbus TCP',
        location: f.location || null,
        status: f.status,
        health_score: f.health_score ? Number(f.health_score) : null,
        ip_address: f.ip_address || null,
      });
    }
    formVisible.value = false;
    await load();
    if (detail.value && editingId.value === detail.value.id) {
      detail.value = (await http.get(`/devices/${detail.value.id}`)) as DeviceOut;
    }
  } catch (e) {
    formError.value = e instanceof Error ? e.message : '保存失败';
  } finally {
    saving.value = false;
  }
}

async function removeDevice(d: DeviceOut): Promise<void> {
  if (!window.confirm(`确认删除设备 ${d.device_code}（${d.name}）？`)) return;
  try {
    await http.delete(`/devices/${d.id}`);
    if (detail.value?.id === d.id) detail.value = null;
    await load();
  } catch (e) {
    // 后端被引用时返回 409 并说明原因，直接展示
    error.value = e instanceof Error ? e.message : '删除失败';
  }
}

// ---------- 批量导入（与旧页面相同的两个入口） ----------
const importStatus = ref('');
const deviceFileInput = ref<HTMLInputElement | null>(null);
const tagFileInput = ref<HTMLInputElement | null>(null);

async function uploadImport(event: Event, path: string): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  importStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    // 不手动设 Content-Type：浏览器/axios 会为 FormData 自动带 boundary
    const r = (await http.post(path, fd)) as ImportResult;
    importStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，更新 ${r.updated}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await load();
  } catch (e) {
    importStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  }
}

function downloadTemplate(path: string): void {
  // 与旧 downloadTemplate 一致：新窗口打开后端模板地址
  window.open(`/api/v1${path}`, '_blank');
}

onMounted(load);
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>设备管理</h2>
      <div>
        <button v-permission="'device.write'" class="btn btn-primary" @click="openCreate">新增设备</button>
        <button v-permission="'device.write'" class="btn" @click="deviceFileInput?.click()">批量导入</button>
        <button class="btn btn-link" @click="downloadTemplate('/devices/import/template')">下载模板</button>
        <button v-permission="'tag.write'" class="btn" @click="tagFileInput?.click()">导入 TAG</button>
        <button class="btn btn-link" @click="downloadTemplate('/devices/tags/import/template')">下载 TAG 模板</button>
        <button class="btn" @click="router.push({ path: '/ai', query: { tab: 'sel' } })">AI 选型</button>
        <button class="btn" @click="load">刷新</button>
        <input ref="deviceFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport($event, '/devices/import')" />
        <input ref="tagFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport($event, '/devices/tags/import')" />
      </div>
    </div>

    <div class="toolbar">
      <input v-model="search" type="text" placeholder="Search devices..." class="input" @input="onFilterChange" />
      <select v-model="statusFilter" class="input" @change="onFilterChange">
        <option value="">全部状态</option>
        <option value="online">Online</option>
        <option value="offline">Offline</option>
        <option value="warning">Warning</option>
        <option value="fault">Fault</option>
      </select>
      <span class="muted">共 {{ filtered.length }} 台</span>
    </div>
    <p v-if="importStatus" class="muted">{{ importStatus }}</p>

    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>

    <template v-else>
      <table class="table">
        <thead>
          <tr><th>ID</th><th>名称</th><th>型号</th><th>协议</th><th>状态</th><th>健康</th><th>操作</th></tr>
        </thead>
        <tbody>
          <tr v-for="d in pageRows" :key="d.id">
            <td>{{ d.device_code }}</td>
            <td>{{ d.name }}</td>
            <td>{{ d.model_id ? `Model #${d.model_id}` : '-' }}</td>
            <td>{{ d.protocol || '-' }}</td>
            <td><span class="tag" :class="statusTagClass(d.status)">{{ d.status }}</span></td>
            <td>
              <div class="pb"><div :class="healthClass(Math.round(d.health_score ?? 0))" :style="{ width: `${Math.round(d.health_score ?? 0)}%` }"></div></div>
              {{ Math.round(d.health_score ?? 0) }}%
            </td>
            <td class="row-actions">
              <button class="btn btn-small" title="Ask AI" @click="router.push({ path: '/ai', query: { device_id: String(d.id), tab: 'diag' } })">🤖 问 AI</button>
              <button class="btn btn-small" @click="openDetail(d)">详情</button>
              <button v-permission="'device.write'" class="btn btn-small" @click="openEdit(d)">编辑</button>
              <button v-permission="'device.write'" class="btn btn-small btn-danger" @click="removeDevice(d)">删除</button>
            </td>
          </tr>
          <tr v-if="pageRows.length === 0"><td colspan="7" class="muted">暂无设备</td></tr>
        </tbody>
      </table>

      <div class="pager">
        <button class="btn btn-small" :disabled="page <= 1" @click="page--">上一页</button>
        <span class="muted">第 {{ page }} / {{ pageCount }} 页</span>
        <button class="btn btn-small" :disabled="page >= pageCount" @click="page++">下一页</button>
      </div>
    </template>

    <!-- 新增 / 编辑表单 -->
    <div v-if="formVisible" class="panel">
      <h3>{{ editingId === null ? '新增设备' : '编辑设备' }}</h3>
      <div class="form-grid">
        <label>设备编号
          <input v-model="form.device_code" class="input" :disabled="editingId !== null" placeholder="如 GC-001" />
        </label>
        <label>名称
          <input v-model="form.name" class="input" placeholder="设备名称" />
        </label>
        <label>型号 ID（可空）
          <input v-model="form.model_id" class="input" type="number" :disabled="editingId !== null" placeholder="device_models.id" />
        </label>
        <label>协议
          <input v-model="form.protocol" class="input" placeholder="Modbus TCP" />
        </label>
        <label>位置
          <input v-model="form.location" class="input" placeholder="安装位置" />
        </label>
        <label>状态
          <select v-model="form.status" class="input">
            <option value="online">online</option>
            <option value="offline">offline</option>
            <option value="warning">warning</option>
            <option value="fault">fault</option>
            <option value="calibrating">calibrating</option>
            <option value="maintenance">maintenance</option>
          </select>
        </label>
        <label>健康分
          <input v-model="form.health_score" class="input" type="number" min="0" max="100" />
        </label>
        <label>IP 地址
          <input v-model="form.ip_address" class="input" placeholder="192.168.1.10" />
        </label>
        <label>投用日期
          <input v-model="form.installed_at" class="input" type="date" :disabled="editingId !== null" />
        </label>
      </div>
      <p v-if="formError" class="form-error">{{ formError }}</p>
      <div class="panel-actions">
        <button class="btn btn-primary" :disabled="saving" @click="saveDevice">保存</button>
        <button class="btn" @click="formVisible = false">取消</button>
      </div>
    </div>

    <!-- 详情 -->
    <div v-if="detail" class="panel">
      <div class="page-head">
        <h3>设备详情：{{ detail.device_code }}（{{ detail.name }}）</h3>
        <button class="btn btn-small" @click="detail = null">关闭</button>
      </div>
      <p v-if="detailError" class="form-error">{{ detailError }}</p>
      <div class="detail-grid">
        <span>型号：{{ detail.model_id ? `Model #${detail.model_id}` : '-' }}</span>
        <span>协议：{{ detail.protocol || '-' }}</span>
        <span>状态：{{ detail.status }}</span>
        <span>健康分：{{ Math.round(detail.health_score ?? 0) }}%</span>
        <span>位置：{{ detail.location || '-' }}</span>
        <span>IP：{{ detail.ip_address || '-' }}</span>
        <span>投用日期：{{ detail.installed_at || '-' }}</span>
        <span>创建：{{ detail.created_at.replace('T', ' ').slice(0, 19) }}</span>
      </div>

      <h3>测点（组分）</h3>
      <table class="table">
        <thead><tr><th>组分</th><th>单位</th><th>主要</th><th>下限</th><th>上限</th><th>网关</th><th>地址</th></tr></thead>
        <tbody>
          <tr v-for="c in detail.components" :key="c.id">
            <td>{{ c.component_name }}</td>
            <td>{{ c.unit || '-' }}</td>
            <td>{{ c.is_major ? '是' : '否' }}</td>
            <td>{{ c.low_limit ?? '-' }}</td>
            <td>{{ c.high_limit ?? '-' }}</td>
            <td>{{ c.gateway_id ?? '-' }}</td>
            <td>{{ c.tag_address || '-' }}</td>
          </tr>
          <tr v-if="detail.components.length === 0"><td colspan="7" class="muted">暂无测点</td></tr>
        </tbody>
      </table>

      <h3>近 24 小时趋势</h3>
      <div v-if="detail.components.length" class="toolbar">
        <select v-model="trendComponent" class="input" @change="loadTrend">
          <option v-for="c in detail.components" :key="c.id" :value="c.component_name">{{ c.component_name }}</option>
        </select>
      </div>
      <p v-if="trendError" class="form-error">{{ trendError }}</p>
      <TrendChart :points="trendPoints" />
    </div>
  </section>
</template>
