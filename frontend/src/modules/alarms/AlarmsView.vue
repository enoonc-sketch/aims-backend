<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { RouterLink } from 'vue-router';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';

/**
 * 报警模块（阶段 D 第二期）。
 * 旧页面（frontend_src/html/pages/alarm.html + js/20-alarms.js）实际行为：
 *   - 两个页签：报警列表 / 报警规则；
 *   - 列表：GET /alarms?limit=200&status=&severity=，列 ID/触发时间/设备/组分/类型/等级/状态/描述/操作，
 *     汇总行「共 N 条 · 未确认 X · 严重未解决 Y」按已加载行计算；
 *   - 确认（status=active 时显示，须 alarm.ack）POST /alarms/{id}/acknowledge；
 *     解决（status≠resolved 时显示，须 alarm.close）POST /alarms/{id}/resolve（先 confirm）；
 *   - 规则：GET /alarms/rules 列表 + 新建表单（设备 ID/组分/下限/上限/等级）POST /alarms/rules（须 alarm.rule.write）；
 *     旧页面与后端均无规则编辑/删除。
 * 本模块复用同一批 API 与筛选/汇总口径。旧页面设备列是「问 AI」链接（aiDevLink：
 * 带设备上下文跳 AI 中心诊断页签）；第四期已回接——设备编号链接跳
 * /ai?device_id=&tab=diag&component=（预选报警组分），另保留设备页链接。
 */

interface AlarmOut {
  id: number;
  device_id: number;
  rule_id?: number | null;
  component_name?: string | null;
  alarm_type: string;
  severity: string;
  message: string;
  value?: number | null;
  status: string;
  acknowledged_by?: number | null;
  acknowledged_at?: string | null;
  resolved_at?: string | null;
  resolved_by?: number | null;
  resolution?: string | null;
  triggered_at: string;
}

interface AlarmRuleOut {
  id: number;
  device_id?: number | null;
  component_name?: string | null;
  rule_type: string;
  low_limit?: number | null;
  high_limit?: number | null;
  severity: string;
  is_enabled: boolean;
  deadband: number;
  delay_seconds: number;
  chatter_window_seconds: number;
  chatter_limit: number;
}

interface DeviceLite {
  id: number;
  device_code: string;
}

const auth = useAuthStore();
const tab = ref<'list' | 'rules'>('list');

// ---------- 报警列表 ----------
const alarms = ref<AlarmOut[]>([]);
const deviceCodes = ref<Map<number, string>>(new Map());
const statusFilter = ref('');
const severityFilter = ref('');
const loading = ref(true);
const error = ref('');

// 汇总口径与旧页面一致：按已加载（筛选后）行计算
const summary = computed(() => {
  const act = alarms.value.filter((a) => a.status === 'active').length;
  const crit = alarms.value.filter((a) => a.severity === 'critical' && a.status !== 'resolved').length;
  return `共 ${alarms.value.length} 条 · 未确认 ${act} · 严重未解决 ${crit}`;
});

function sevClass(sev: string): string {
  // 旧 alarmSevClass：critical=tr(红) warning=tw(黄) 其余=tg(绿)
  return sev === 'critical' ? 'tag-r' : sev === 'warning' ? 'tag-w' : 'tag-g';
}

function deviceLabel(deviceId: number): string {
  return deviceCodes.value.get(deviceId) ?? `Device #${deviceId}`;
}

async function loadDevices(): Promise<void> {
  try {
    const rows = (await http.get('/devices', { params: { limit: 200 } })) as DeviceLite[];
    deviceCodes.value = new Map((Array.isArray(rows) ? rows : []).map((d) => [d.id, d.device_code]));
  } catch {
    // 设备编号映射失败不阻断报警列表（回退显示 Device #id，与旧页面一致）
  }
}

async function loadAlarms(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const params: Record<string, string | number> = { limit: 200 };
    if (statusFilter.value) params.status = statusFilter.value;
    if (severityFilter.value) params.severity = severityFilter.value;
    const rows = (await http.get('/alarms', { params })) as AlarmOut[];
    alarms.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = e instanceof Error ? e.message : '报警加载失败';
  } finally {
    loading.value = false;
  }
}

async function ack(id: number): Promise<void> {
  try {
    await http.post(`/alarms/${id}/acknowledge`);
    await loadAlarms();
  } catch (e) {
    error.value = `确认失败：${e instanceof Error ? e.message : e}`;
  }
}

async function resolve(id: number): Promise<void> {
  if (!window.confirm('确认该报警已解决？')) return;
  try {
    await http.post(`/alarms/${id}/resolve`);
    await loadAlarms();
  } catch (e) {
    error.value = `操作失败：${e instanceof Error ? e.message : e}`;
  }
}

// ---------- 报警规则 ----------
const rules = ref<AlarmRuleOut[]>([]);
const rulesLoading = ref(false);
const rulesError = ref('');
const ruleFormVisible = ref(false);
const ruleForm = ref({ device_id: '', component_name: '', low: '', high: '', severity: 'warning' });
const ruleFormMsg = ref('');

function lowHigh(r: AlarmRuleOut): string {
  const parts: string[] = [];
  if (r.low_limit != null) parts.push(`低 ${r.low_limit}`);
  if (r.high_limit != null) parts.push(`高 ${r.high_limit}`);
  return parts.join(' ') || '-';
}

function isaText(r: AlarmRuleOut): string {
  const chatter = r.chatter_limit ? `抖动 ${r.chatter_limit}/${r.chatter_window_seconds || 60}s` : '抖动关';
  return `死区 ${r.deadband ?? 0} · 延时 ${r.delay_seconds ?? 0}s · ${chatter}`;
}

async function loadRules(): Promise<void> {
  rulesLoading.value = true;
  rulesError.value = '';
  try {
    const rows = (await http.get('/alarms/rules')) as AlarmRuleOut[];
    rules.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    rulesError.value = e instanceof Error ? e.message : '规则加载失败';
  } finally {
    rulesLoading.value = false;
  }
}

function switchTab(next: 'list' | 'rules'): void {
  tab.value = next;
  if (next === 'rules') void loadRules();
}

async function createRule(): Promise<void> {
  ruleFormMsg.value = '';
  const f = ruleForm.value;
  if (!f.device_id || !f.component_name.trim()) {
    ruleFormMsg.value = '设备 ID 与组分必填。';
    return;
  }
  const body: Record<string, unknown> = {
    device_id: Number(f.device_id),
    component_name: f.component_name.trim(),
    rule_type: 'threshold',
    severity: f.severity,
  };
  if (f.low !== '') body.low_limit = Number(f.low);
  if (f.high !== '') body.high_limit = Number(f.high);
  try {
    await http.post('/alarms/rules', body);
    ruleFormVisible.value = false;
    ruleForm.value = { device_id: '', component_name: '', low: '', high: '', severity: 'warning' };
    await loadRules();
  } catch (e) {
    ruleFormMsg.value = `新建失败：${e instanceof Error ? e.message : e}`;
  }
}

onMounted(async () => {
  await Promise.all([loadDevices(), loadAlarms()]);
});
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>报警管理</h2>
    </div>

    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'list' }" @click="switchTab('list')">报警列表</button>
      <button class="tab-btn" :class="{ active: tab === 'rules' }" @click="switchTab('rules')">报警规则</button>
    </div>

    <!-- 报警列表 -->
    <div v-if="tab === 'list'">
      <div class="toolbar">
        <select v-model="statusFilter" class="input" @change="loadAlarms">
          <option value="">全部状态</option>
          <option value="active">未确认 (active)</option>
          <option value="acknowledged">已确认</option>
          <option value="resolved">已解决</option>
        </select>
        <select v-model="severityFilter" class="input" @change="loadAlarms">
          <option value="">全部等级</option>
          <option value="critical">严重</option>
          <option value="warning">警告</option>
          <option value="normal">提示 (normal)</option>
        </select>
        <button class="btn btn-primary" @click="loadAlarms">刷新</button>
        <span class="muted" style="margin-left: auto">{{ summary }}</span>
      </div>

      <p v-if="loading" class="muted">加载中…</p>
      <p v-else-if="error" class="form-error">{{ error }}</p>
      <table v-else class="table">
        <thead>
          <tr><th>ID</th><th>触发时间</th><th>设备</th><th>组分</th><th>类型</th><th>等级</th><th>状态</th><th>描述</th><th>操作</th></tr>
        </thead>
        <tbody>
          <tr v-for="a in alarms" :key="a.id">
            <td>#{{ a.id }}</td>
            <td>{{ (a.triggered_at || '').replace('T', ' ').slice(0, 19) }}</td>
            <td>
              <RouterLink
                class="link"
                title="Ask AI"
                :to="{ path: '/ai', query: { device_id: String(a.device_id), tab: 'diag', component: a.component_name ?? '' } }"
              >🤖 {{ deviceLabel(a.device_id) }}</RouterLink>
              <RouterLink class="link" to="/dev" title="打开设备页" style="margin-left: 6px">↗</RouterLink>
            </td>
            <td>{{ a.component_name || '-' }}</td>
            <td>{{ a.alarm_type || '-' }}</td>
            <td><span class="tag" :class="sevClass(a.severity)">{{ a.severity }}</span></td>
            <td>{{ a.status }}</td>
            <td class="cell-msg">{{ a.message || '' }}</td>
            <td class="row-actions">
              <button v-if="a.status === 'active'" v-permission="'alarm.ack'" class="btn btn-small" @click="ack(a.id)">确认</button>
              <button v-if="a.status !== 'resolved'" v-permission="'alarm.close'" class="btn btn-small btn-primary" @click="resolve(a.id)">解决</button>
              <span v-if="a.status === 'resolved' || (!auth.hasPermission('alarm.ack') && !auth.hasPermission('alarm.close'))">-</span>
            </td>
          </tr>
          <tr v-if="alarms.length === 0"><td colspan="9" class="muted">暂无报警（阈值内运行正常）</td></tr>
        </tbody>
      </table>
    </div>

    <!-- 报警规则 -->
    <div v-else>
      <div class="toolbar">
        <button class="btn btn-primary" @click="loadRules">刷新规则</button>
        <button v-permission="'alarm.rule.write'" class="btn btn-primary" @click="ruleFormVisible = true">新建规则</button>
        <span class="muted">阈值报警规则；超过上下限时由数据链自动开报警</span>
      </div>

      <div v-if="ruleFormVisible" class="panel">
        <div class="form-grid">
          <label>设备 ID
            <input v-model="ruleForm.device_id" class="input" type="number" />
          </label>
          <label>组分
            <input v-model="ruleForm.component_name" class="input" />
          </label>
          <label>下限（可空）
            <input v-model="ruleForm.low" class="input" type="number" step="any" />
          </label>
          <label>上限（可空）
            <input v-model="ruleForm.high" class="input" type="number" step="any" />
          </label>
          <label>等级
            <select v-model="ruleForm.severity" class="input">
              <option value="warning">警告</option>
              <option value="critical">严重</option>
              <option value="normal">提示</option>
            </select>
          </label>
        </div>
        <p v-if="ruleFormMsg" class="form-error">{{ ruleFormMsg }}</p>
        <div class="panel-actions">
          <button class="btn btn-primary" @click="createRule">保存规则</button>
          <button class="btn" @click="ruleFormVisible = false">取消</button>
        </div>
      </div>

      <p v-if="rulesLoading" class="muted">加载中…</p>
      <p v-else-if="rulesError" class="form-error">{{ rulesError }}</p>
      <table v-else class="table">
        <thead>
          <tr><th>ID</th><th>规则/组分</th><th>类型</th><th>上下限</th><th>等级</th><th>启用</th><th>死区/延时/抖动</th></tr>
        </thead>
        <tbody>
          <tr v-for="r in rules" :key="r.id">
            <td>{{ r.id }}</td>
            <td>{{ r.rule_type || '-' }}{{ r.component_name ? ` · ${r.component_name}` : '' }}</td>
            <td>{{ r.rule_type || '-' }}</td>
            <td>{{ lowHigh(r) }}</td>
            <td><span class="tag" :class="sevClass(r.severity)">{{ r.severity || '-' }}</span></td>
            <td>{{ r.is_enabled === false ? '否' : '是' }}</td>
            <td>{{ isaText(r) }}</td>
          </tr>
          <tr v-if="rules.length === 0"><td colspan="7" class="muted">暂无规则</td></tr>
        </tbody>
      </table>
    </div>
  </section>
</template>
