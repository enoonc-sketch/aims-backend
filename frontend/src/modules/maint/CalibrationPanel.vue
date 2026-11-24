<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { errMsg, fmtDate, fmtNum, fmtTime } from '@/modules/shared/format';

/**
 * 标定面板（阶段 D 第五期）——旧「calib」页的归属结论：
 * 旧界面有独立的第 15 个页面 id `calib`（html/pages/calib.html + js/15-calibration.js），
 * 但后端 PAGE_IDS（app/services/access.py）只有 14 个 id 且不含 calib，也没有
 * page.calib 权限码；旧前端 aimsPageDenied 对受限角色（pages 列表不含 calib）
 * 一律隐藏该页，实际只有超管/不限制账号能打开。标定写权限 calibration.write 在
 * init_db 种子里归 maintenance 域（maintainer 角色持有）。因此 Vue 版不新增
 * 页面 id，把标定作为 maint 模块的一个页签：页面可达性由 page.maint 决定，
 * 写按钮挂 calibration.write。
 * 功能与旧页一致：设备+组分过滤的记录列表、7 天内到期提醒（GET /calibration/due）、
 * 漂移趋势（GET /calibration/{device_id}/trend）、新增记录（POST /calibration/，
 * calibration.write）、删除（DELETE /calibration/{id}，calibration.write）。
 */

interface CalibrationRecordOut {
  id: number;
  device_id: number;
  component_name?: string | null;
  calibrated_at?: string | null;
  calibration_gas?: string | null;
  result?: string | null;
  deviation?: number | null;
  operator?: string | null;
  gas_batch?: string | null;
  gas_concentration?: number | null;
  gas_expires_at?: string | null;
  deviation_before?: number | null;
  deviation_after?: number | null;
}

interface CalibrationDueOut {
  device_id: number;
  device_code: string;
  next_due: string;
  days_left: number;
  overdue: boolean;
}

interface CalibrationTrendOut {
  n: number;
  points: { calibrated_at?: string | null; deviation?: number | null; result?: string | null }[];
  slope_per_day?: number | null;
  first_last_diff: number;
  direction: string;
}

const deviceId = ref<number | null>(null);
const compFilter = ref('');
const records = ref<CalibrationRecordOut[]>([]);
const due = ref<CalibrationDueOut[]>([]);
const trend = ref<CalibrationTrendOut | null>(null);
const error = ref('');
const formMsg = ref('');

const form = ref({
  calibrated_at: '',
  component_name: '',
  result: 'pass',
  operator: '',
  calibration_gas: '',
  gas_batch: '',
  gas_concentration: '',
  gas_expires_at: '',
  deviation_before: '',
  deviation_after: '',
  next_due: '',
  notes: '',
});

function num(v: string): number | null {
  return v === '' ? null : Number(v);
}

async function loadList(): Promise<void> {
  error.value = '';
  try {
    const params: Record<string, unknown> = { limit: 100 };
    if (deviceId.value != null) params.device_id = deviceId.value;
    if (compFilter.value.trim()) params.component_name = compFilter.value.trim();
    const rows = (await http.get('/calibration/', { params })) as CalibrationRecordOut[];
    records.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = errMsg(e, '标定记录加载失败');
  }
}

async function loadDue(): Promise<void> {
  try {
    const rows = (await http.get('/calibration/due')) as CalibrationDueOut[];
    due.value = Array.isArray(rows) ? rows : [];
  } catch {
    due.value = [];
  }
}

async function loadTrend(): Promise<void> {
  trend.value = null;
  if (deviceId.value == null) return;
  try {
    trend.value = (await http.get(`/calibration/${deviceId.value}/trend`)) as CalibrationTrendOut;
  } catch {
    trend.value = null;
  }
}

async function refreshAll(): Promise<void> {
  await Promise.all([loadList(), loadDue(), loadTrend()]);
}

async function submit(): Promise<void> {
  formMsg.value = '';
  if (deviceId.value == null) {
    formMsg.value = '请先选择设备';
    return;
  }
  try {
    await http.post('/calibration/', {
      device_id: deviceId.value,
      component_name: form.value.component_name || null,
      calibrated_at: form.value.calibrated_at ? new Date(form.value.calibrated_at).toISOString() : null,
      calibration_gas: form.value.calibration_gas || null,
      gas_batch: form.value.gas_batch || null,
      gas_concentration: num(form.value.gas_concentration),
      gas_expires_at: form.value.gas_expires_at || null,
      deviation_before: num(form.value.deviation_before),
      deviation_after: num(form.value.deviation_after),
      result: form.value.result || null,
      operator: form.value.operator || null,
      notes: form.value.notes || null,
      next_due: form.value.next_due || null,
    });
    formMsg.value = '标定记录已保存';
    await refreshAll();
  } catch (e) {
    formMsg.value = `保存失败：${errMsg(e)}`;
  }
}

async function remove(r: CalibrationRecordOut): Promise<void> {
  if (!window.confirm('删除这条标定记录？')) return;
  try {
    await http.delete(`/calibration/${r.id}`);
    await refreshAll();
  } catch (e) {
    error.value = errMsg(e, '删除失败');
  }
}

onMounted(() => void refreshAll());
</script>

<template>
  <div>
    <div class="toolbar">
      <DeviceSelect v-model="deviceId" :show-component="false" @update:model-value="refreshAll" />
      <input v-model="compFilter" class="input" style="width: 130px" placeholder="组分过滤" />
      <button class="btn btn-primary" @click="refreshAll">刷新</button>
    </div>
    <div v-if="due.length" class="alert-item alert-warning">
      7 天内到期标定：
      <span v-for="(d, i) in due" :key="d.device_id">
        {{ i > 0 ? '；' : '' }}{{ d.device_code }}（{{ fmtDate(d.next_due) }}，{{ d.overdue ? `已逾期 ${Math.abs(d.days_left)} 天` : `剩 ${d.days_left} 天` }}）
      </span>
    </div>
    <div v-else class="alert-item alert-normal">7 天内没有设备到期标定</div>

    <div class="panel" style="margin-top: 0">
      <h3>新增标定记录</h3>
      <div class="form-grid">
        <label>标定时间<input v-model="form.calibrated_at" class="input" type="datetime-local" /></label>
        <label>组分<input v-model="form.component_name" class="input" placeholder="CH4" /></label>
        <label>结果
          <select v-model="form.result" class="input"><option value="pass">pass</option><option value="fail">fail</option></select>
        </label>
        <label>操作人<input v-model="form.operator" class="input" /></label>
        <label>标准气<input v-model="form.calibration_gas" class="input" placeholder="CH4 1000ppm" /></label>
        <label>气瓶批次<input v-model="form.gas_batch" class="input" placeholder="B-2026-001" /></label>
        <label>浓度<input v-model="form.gas_concentration" class="input" type="number" step="any" placeholder="1000" /></label>
        <label>气瓶到期<input v-model="form.gas_expires_at" class="input" type="date" /></label>
        <label>标定前偏差<input v-model="form.deviation_before" class="input" type="number" step="any" /></label>
        <label>标定后偏差<input v-model="form.deviation_after" class="input" type="number" step="any" /></label>
        <label>下次到期<input v-model="form.next_due" class="input" type="date" /></label>
        <label>备注<input v-model="form.notes" class="input" /></label>
      </div>
      <div class="panel-actions">
        <button v-permission="'calibration.write'" class="btn btn-primary" @click="submit">保存记录</button>
      </div>
      <p v-if="formMsg" class="muted">{{ formMsg }}</p>
    </div>

    <h3>漂移趋势</h3>
    <div v-if="trend">
      <p class="muted">
        {{ trend.n }} 条记录；
        {{ trend.slope_per_day == null ? '记录不足，算不出斜率' : `斜率 ${Number(trend.slope_per_day).toFixed(4)} / 天，${trend.direction}` }}；
        首末变化 {{ fmtNum(trend.first_last_diff) }}
      </p>
      <table class="table">
        <thead><tr><th>标定时间</th><th>偏差</th><th>结果</th></tr></thead>
        <tbody>
          <tr v-for="(p, i) in trend.points" :key="i">
            <td>{{ fmtTime(p.calibrated_at) }}</td><td>{{ fmtNum(p.deviation) }}</td><td>{{ p.result || '-' }}</td>
          </tr>
        </tbody>
      </table>
    </div>
    <p v-else class="muted">选择设备查看其漂移趋势</p>

    <h3>标定记录</h3>
    <p v-if="error" class="form-error">{{ error }}</p>
    <table class="table">
      <thead>
        <tr><th>标定时间</th><th>组分</th><th>气瓶批次</th><th>浓度</th><th>气瓶到期</th><th>标定前偏差</th><th>标定后偏差</th><th>结果</th><th>操作人</th><th></th></tr>
      </thead>
      <tbody>
        <tr v-for="r in records" :key="r.id">
          <td>{{ fmtTime(r.calibrated_at) }}</td>
          <td>{{ r.component_name || '-' }}</td>
          <td>{{ r.gas_batch || '-' }}</td>
          <td>{{ fmtNum(r.gas_concentration) }}</td>
          <td>{{ fmtDate(r.gas_expires_at) }}</td>
          <td>{{ fmtNum(r.deviation_before) }}</td>
          <td>{{ fmtNum(r.deviation_after ?? r.deviation) }}</td>
          <td>{{ r.result || '-' }}</td>
          <td>{{ r.operator || '-' }}</td>
          <td class="row-actions">
            <button v-permission="'calibration.write'" class="btn btn-small btn-danger" @click="remove(r)">删除</button>
          </td>
        </tr>
        <tr v-if="records.length === 0"><td colspan="10" class="muted">暂无标定记录</td></tr>
      </tbody>
    </table>
  </div>
</template>
