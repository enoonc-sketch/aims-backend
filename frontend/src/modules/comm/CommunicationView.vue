<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';

/**
 * 通信模块（阶段 D 第三期）。
 * 旧页面（frontend_src/html/pages/comm.html + js/10-communication.js + js/07-maintenance-sync.js
 * 的 syncLoad）实际行为：
 *   - 网关表：GET /gateways?limit=200，列 Gateway/Protocol/Host/Port/Status/Last Test/Actions；
 *   - Test：POST /gateways/{id}/test-connection，结果（✓/✗ + 延迟 + message 悬停）回写 Last Test 列，
 *     成功置 online、失败置 fault；
 *   - Add Gateway：prompt 逐项输入后 POST /gateways（gateway_code='GW-'+时间戳），
 *     响应里的一次性采集密钥 ingest_key 用 alert 弹给操作员（H-03，只出现这一次）；
 *   - Delete：DELETE /gateways/{id}（先 confirm）；
 *   - 批量导入 POST /gateways/import、模板 GET /gateways/import/template；
 *   - Backfill / Sync Status 表：GET /communication/sync-status?hours=24，Data lag 按
 *     >6h 红 / >15min 橙 / 其余绿着色，时长格式 s/min/h min/d h。
 * 后端写接口权限均为 communication.write（建/改/删/测/轮换/导入），本模块写按钮全挂该码。
 * 旧页面没有的（本期按后端接口补齐）：编辑网关（PATCH）、轮换采集密钥
 * （POST /gateways/{id}/rotate-ingest-key，新密钥只出现一次）。旧页面后端不可达时
 * 保留 3 行演示网关，Vue 版不造演示数据（与二期口径一致）。
 */

interface GatewayOut {
  id: number;
  gateway_code: string;
  name: string;
  ip_address?: string | null;
  port?: number | null;
  protocol: string;
  status: string;
  last_heartbeat?: string | null;
  created_at: string;
}

interface GatewayCreatedOut extends GatewayOut {
  ingest_key: string;
}

interface GatewayKeyOut {
  gateway_id: number;
  gateway_code: string;
  ingest_key: string;
}

interface CommTestResult {
  success: boolean;
  latency_ms?: number | null;
  message: string;
  detail?: string | null;
}

interface GatewaySyncStatus {
  gateway_code: string;
  gateway_status?: string | null;
  last_heartbeat?: string | null;
  hours: number;
  batches: number;
  backfill_batches: number;
  points_accepted: number;
  points_backfilled: number;
  duplicates_skipped: number;
  last_ingest_at?: string | null;
  newest_point_time?: string | null;
  lag_seconds?: number | null;
  oldest_backfilled_point?: string | null;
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

function fmtTime(t?: string | null): string {
  return t ? t.replace('T', ' ').slice(0, 19) : '-';
}

// 旧 syncFmtLag：秒 → s / min / h min / d h
function fmtLag(sec?: number | null): string {
  if (sec == null) return '-';
  if (sec < 60) return `${sec} s`;
  if (sec < 3600) return `${Math.round(sec / 60)} min`;
  if (sec < 86400) return `${Math.floor(sec / 3600)} h ${Math.round((sec % 3600) / 60)} min`;
  return `${Math.floor(sec / 86400)} d ${Math.round((sec % 86400) / 3600)} h`;
}

function lagColor(sec?: number | null): string {
  // 旧 syncLoad：>21600 红、>900 橙、其余绿
  if (sec == null) return '#999';
  return sec > 21600 ? '#f5222d' : sec > 900 ? '#fa8c16' : '#389e0d';
}

function statusTagClass(status: string): string {
  // 旧 renderGateways：online=tg(绿) fault=tr(红) 其余=tw(黄)
  return status === 'online' ? 'tag-g' : status === 'fault' ? 'tag-r' : 'tag-w';
}

// ---------- 网关列表 ----------
const gateways = ref<GatewayOut[]>([]);
const loading = ref(true);
const error = ref('');
const lastTests = ref<Map<number, CommTestResult | 'testing'>>(new Map());

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const rows = (await http.get('/gateways', { params: { limit: 200 } })) as GatewayOut[];
    gateways.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = e instanceof Error ? e.message : '网关加载失败';
  } finally {
    loading.value = false;
  }
}

async function testGateway(g: GatewayOut): Promise<void> {
  lastTests.value = new Map(lastTests.value).set(g.id, 'testing');
  try {
    const r = (await http.post(`/gateways/${g.id}/test-connection`, null, { timeout: 6000 })) as CommTestResult;
    lastTests.value = new Map(lastTests.value).set(g.id, r);
    g.status = r.success ? 'online' : 'fault';
  } catch (e) {
    lastTests.value = new Map(lastTests.value).set(g.id, {
      success: false,
      latency_ms: null,
      message: e instanceof Error ? e.message : '测试失败',
    });
  }
}

// ---------- 新增 / 编辑（旧页面只有 prompt 新增；编辑为本期按后端 PATCH 补齐） ----------
interface GatewayForm {
  gateway_code: string;
  name: string;
  protocol: string;
  ip_address: string;
  port: string;
  status: string;
}

const formVisible = ref(false);
const editingId = ref<number | null>(null);
const form = ref<GatewayForm>({ gateway_code: '', name: '', protocol: 'Modbus TCP', ip_address: '', port: '502', status: 'offline' });
const formError = ref('');
const saving = ref(false);
// H-03：新建/轮换返回的一次性采集密钥只显示这一次
const shownKey = ref('');

function openCreate(): void {
  editingId.value = null;
  form.value = { gateway_code: `GW-${Date.now()}`, name: '', protocol: 'Modbus TCP', ip_address: '', port: '502', status: 'offline' };
  formError.value = '';
  formVisible.value = true;
}

function openEdit(g: GatewayOut): void {
  editingId.value = g.id;
  form.value = {
    gateway_code: g.gateway_code,
    name: g.name,
    protocol: g.protocol || 'Modbus TCP',
    ip_address: g.ip_address ?? '',
    port: g.port != null ? String(g.port) : '',
    status: g.status || 'offline',
  };
  formError.value = '';
  formVisible.value = true;
}

async function saveGateway(): Promise<void> {
  formError.value = '';
  const f = form.value;
  if (!f.name.trim()) {
    formError.value = '名称必填';
    return;
  }
  saving.value = true;
  try {
    if (editingId.value === null) {
      if (!f.gateway_code.trim()) {
        formError.value = '网关编号必填';
        saving.value = false;
        return;
      }
      const row = (await http.post('/gateways', {
        gateway_code: f.gateway_code.trim(),
        name: f.name.trim(),
        protocol: f.protocol || 'Modbus TCP',
        ip_address: f.ip_address || null,
        port: f.port ? Number(f.port) : null,
        status: f.status,
      })) as GatewayCreatedOut;
      if (row.ingest_key) {
        shownKey.value = `网关 ${row.gateway_code} 的采集密钥（只显示这一次，请立即记下并配到采集端）：${row.ingest_key}`;
      }
    } else {
      // GatewayUpdate 不含 gateway_code，只提交可改字段
      await http.patch(`/gateways/${editingId.value}`, {
        name: f.name.trim(),
        protocol: f.protocol || 'Modbus TCP',
        ip_address: f.ip_address || null,
        port: f.port ? Number(f.port) : null,
        status: f.status,
      });
    }
    formVisible.value = false;
    await load();
  } catch (e) {
    formError.value = e instanceof Error ? e.message : '保存失败';
  } finally {
    saving.value = false;
  }
}

async function removeGateway(g: GatewayOut): Promise<void> {
  if (!window.confirm(`确认删除网关 ${g.gateway_code}（${g.name}）？`)) return;
  try {
    await http.delete(`/gateways/${g.id}`);
    await load();
  } catch (e) {
    error.value = e instanceof Error ? e.message : '删除失败';
  }
}

async function rotateKey(g: GatewayOut): Promise<void> {
  if (!window.confirm(`确认轮换网关 ${g.gateway_code} 的采集密钥？旧密钥立即失效。`)) return;
  try {
    const r = (await http.post(`/gateways/${g.id}/rotate-ingest-key`)) as GatewayKeyOut;
    shownKey.value = `网关 ${r.gateway_code} 的新采集密钥（只显示这一次，旧密钥已失效）：${r.ingest_key}`;
  } catch (e) {
    error.value = e instanceof Error ? e.message : '轮换密钥失败';
  }
}

// ---------- 批量导入（与旧页面同入口） ----------
const importStatus = ref('');
const gwFileInput = ref<HTMLInputElement | null>(null);

async function uploadImport(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  importStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    const r = (await http.post('/gateways/import', fd)) as ImportResult;
    importStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，更新 ${r.updated}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await load();
  } catch (e) {
    importStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  }
}

function downloadTemplate(path: string): void {
  window.open(`/api/v1${path}`, '_blank');
}

// ---------- Backfill / Sync Status（旧 syncLoad，近 24 小时） ----------
const syncRows = ref<GatewaySyncStatus[]>([]);
const syncError = ref('');

async function loadSync(): Promise<void> {
  syncError.value = '';
  try {
    const rows = (await http.get('/communication/sync-status', { params: { hours: 24 } })) as GatewaySyncStatus[];
    syncRows.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    syncError.value = e instanceof Error ? e.message : '同步状态加载失败';
  }
}

onMounted(() => {
  void load();
  void loadSync();
});
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>通信管理</h2>
      <div>
        <button v-permission="'communication.write'" class="btn btn-primary" @click="openCreate">新增网关</button>
        <button v-permission="'communication.write'" class="btn" @click="gwFileInput?.click()">批量导入</button>
        <button class="btn btn-link" @click="downloadTemplate('/gateways/import/template')">下载模板</button>
        <button class="btn" @click="load">刷新</button>
        <input ref="gwFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport" />
      </div>
    </div>
    <p v-if="importStatus" class="muted">{{ importStatus }}</p>
    <p v-if="shownKey" class="key-note">{{ shownKey }} <button class="btn btn-small" @click="shownKey = ''">已记下</button></p>

    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>
    <table v-else class="table">
      <thead>
        <tr><th>网关</th><th>协议</th><th>主机</th><th>端口</th><th>状态</th><th>上次测试</th><th>操作</th></tr>
      </thead>
      <tbody>
        <tr v-for="g in gateways" :key="g.id">
          <td>{{ g.name }}<div class="muted">{{ g.gateway_code }}</div></td>
          <td>{{ g.protocol || '-' }}</td>
          <td>{{ g.ip_address || '-' }}</td>
          <td>{{ g.port ?? '-' }}</td>
          <td><span class="tag" :class="statusTagClass(g.status)">{{ g.status }}</span></td>
          <td>
            <span v-if="lastTests.get(g.id) === 'testing'" class="muted">Testing...</span>
            <span
              v-else-if="lastTests.get(g.id)"
              :style="{ color: (lastTests.get(g.id) as CommTestResult).success ? '#2e7d32' : '#c0392b' }"
              :title="(lastTests.get(g.id) as CommTestResult).message"
            >
              {{ (lastTests.get(g.id) as CommTestResult).success ? '✓' : '✗' }}
              {{ (lastTests.get(g.id) as CommTestResult).latency_ms != null ? `${(lastTests.get(g.id) as CommTestResult).latency_ms}ms` : '' }}
            </span>
            <span v-else class="muted">-</span>
          </td>
          <td class="row-actions">
            <button v-permission="'communication.write'" class="btn btn-small" @click="testGateway(g)">测试</button>
            <button v-permission="'communication.write'" class="btn btn-small" @click="openEdit(g)">编辑</button>
            <button v-permission="'communication.write'" class="btn btn-small" @click="rotateKey(g)">轮换密钥</button>
            <button v-permission="'communication.write'" class="btn btn-small btn-danger" @click="removeGateway(g)">删除</button>
          </td>
        </tr>
        <tr v-if="gateways.length === 0"><td colspan="7" class="muted">暂无网关</td></tr>
      </tbody>
    </table>

    <!-- 新增 / 编辑表单 -->
    <div v-if="formVisible" class="panel">
      <h3>{{ editingId === null ? '新增网关' : '编辑网关' }}</h3>
      <div class="form-grid">
        <label>网关编号
          <input v-model="form.gateway_code" class="input" :disabled="editingId !== null" placeholder="如 GW-001" />
        </label>
        <label>名称
          <input v-model="form.name" class="input" placeholder="网关名称" />
        </label>
        <label>协议
          <select v-model="form.protocol" class="input">
            <option>Modbus TCP</option>
            <option>OPC UA</option>
            <option>MQTT</option>
          </select>
        </label>
        <label>主机 IP
          <input v-model="form.ip_address" class="input" placeholder="192.168.1.100" />
        </label>
        <label>端口
          <input v-model="form.port" class="input" type="number" placeholder="502" />
        </label>
        <label>状态
          <select v-model="form.status" class="input">
            <option value="online">online</option>
            <option value="offline">offline</option>
            <option value="warning">warning</option>
            <option value="fault">fault</option>
          </select>
        </label>
      </div>
      <p v-if="formError" class="form-error">{{ formError }}</p>
      <div class="panel-actions">
        <button class="btn btn-primary" :disabled="saving" @click="saveGateway">保存</button>
        <button class="btn" @click="formVisible = false">取消</button>
      </div>
    </div>

    <h3>补传 / 同步状态</h3>
    <p class="muted">每个网关落后多少。延迟持续变大说明采集端还有数据没送上来。</p>
    <div class="toolbar">
      <button class="btn" @click="loadSync">刷新</button>
      <span class="muted">近 24 小时</span>
    </div>
    <p v-if="syncError" class="form-error">{{ syncError }}</p>
    <table v-else class="table">
      <thead>
        <tr><th>网关</th><th>批次</th><th>补传批次</th><th>补传点数</th><th>上次推送</th><th>数据延迟</th><th>最早补传点</th></tr>
      </thead>
      <tbody>
        <tr v-for="g in syncRows" :key="g.gateway_code">
          <td>{{ g.gateway_code }}</td>
          <td>{{ g.batches }}</td>
          <td>{{ g.backfill_batches }}</td>
          <td>{{ g.points_backfilled }}</td>
          <td>{{ fmtTime(g.last_ingest_at) }}</td>
          <td :style="{ color: lagColor(g.lag_seconds), fontWeight: 'bold' }">{{ fmtLag(g.lag_seconds) }}</td>
          <td>{{ fmtTime(g.oldest_backfilled_point) }}</td>
        </tr>
        <tr v-if="syncRows.length === 0"><td colspan="7" class="muted">还没有网关</td></tr>
      </tbody>
    </table>
  </section>
</template>
