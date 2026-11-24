<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { downloadTemplate, errMsg, fmtDate } from '@/modules/shared/format';

/**
 * 工单面板（阶段 D 第五期）。
 * 旧页面 maint「批量导入」页签只有只读列表（GET /maintenance/work-orders?limit=100，
 * 列 ID/Title/Type/Priority/Status/Due Date/Device）+ 批量导入（POST .../import）+
 * 模板下载。本期按后端既有接口补齐：新建（maintenance.create，标定类后端另查
 * calibration.write）、编辑（PATCH，maintenance.write）、行政关闭（POST /close，
 * maintenance.close）、完成并记录维修结果（POST /complete，maintenance.close，
 * 含 outcome/root_cause/diagnosis_verdict 闭环字段）。状态/优先级筛选走后端参数。
 */

interface WorkOrderOut {
  id: number;
  device_id?: number | null;
  alarm_id?: number | null;
  title: string;
  order_type: string;
  priority: string;
  status: string;
  assigned_to?: number | null;
  due_date?: string | null;
  description?: string | null;
  diagnosis_id?: number | null;
  created_at: string;
  closed_at?: string | null;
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

const orders = ref<WorkOrderOut[]>([]);
const loading = ref(true);
const error = ref('');
const statusFilter = ref('');
const priorityFilter = ref('');

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const params: Record<string, unknown> = { limit: 100 };
    if (statusFilter.value) params.status = statusFilter.value;
    if (priorityFilter.value) params.priority = priorityFilter.value;
    const rows = (await http.get('/maintenance/work-orders', { params })) as WorkOrderOut[];
    orders.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = errMsg(e, '工单加载失败');
  } finally {
    loading.value = false;
  }
}

// ---------- 新建 / 编辑 ----------
const formVisible = ref(false);
const editingId = ref<number | null>(null);
const form = ref({ title: '', order_type: 'repair', priority: 'medium', status: 'open', due_date: '' });
const formDeviceId = ref<number | null>(null);
const formError = ref('');
const saving = ref(false);

function openCreate(): void {
  editingId.value = null;
  form.value = { title: '', order_type: 'repair', priority: 'medium', status: 'open', due_date: '' };
  formDeviceId.value = null;
  formError.value = '';
  formVisible.value = true;
}

function openEdit(w: WorkOrderOut): void {
  editingId.value = w.id;
  form.value = {
    title: w.title,
    order_type: w.order_type,
    priority: w.priority,
    status: w.status,
    due_date: w.due_date ? String(w.due_date).slice(0, 10) : '',
  };
  formDeviceId.value = w.device_id ?? null;
  formError.value = '';
  formVisible.value = true;
}

async function save(): Promise<void> {
  formError.value = '';
  if (!form.value.title.trim()) {
    formError.value = '标题必填';
    return;
  }
  saving.value = true;
  try {
    if (editingId.value === null) {
      await http.post('/maintenance/work-orders', {
        title: form.value.title.trim(),
        order_type: form.value.order_type,
        priority: form.value.priority,
        status: form.value.status,
        device_id: formDeviceId.value,
        due_date: form.value.due_date || null,
      });
    } else {
      await http.patch(`/maintenance/work-orders/${editingId.value}`, {
        title: form.value.title.trim(),
        order_type: form.value.order_type,
        priority: form.value.priority,
        status: form.value.status,
        due_date: form.value.due_date || null,
      });
    }
    formVisible.value = false;
    await load();
  } catch (e) {
    formError.value = errMsg(e, '保存失败');
  } finally {
    saving.value = false;
  }
}

async function closeOrder(w: WorkOrderOut): Promise<void> {
  if (!window.confirm(`确认行政关闭工单 #${w.id}「${w.title}」？（不记录维修结果；带 AI 诊断的会登记 unrated 反馈）`)) return;
  try {
    await http.post(`/maintenance/work-orders/${w.id}/close`);
    await load();
  } catch (e) {
    error.value = errMsg(e, '关闭失败');
  }
}

// ---------- 完成（维修结果闭环） ----------
const completeVisible = ref(false);
const completing = ref<WorkOrderOut | null>(null);
const completeForm = ref({ action_taken: '', parts_used: '', cost: '', outcome: 'fixed', root_cause: '', diagnosis_verdict: '' });
const completeError = ref('');

function openComplete(w: WorkOrderOut): void {
  completing.value = w;
  completeForm.value = { action_taken: '', parts_used: '', cost: '', outcome: 'fixed', root_cause: '', diagnosis_verdict: '' };
  completeError.value = '';
  completeVisible.value = true;
}

async function submitComplete(): Promise<void> {
  if (!completing.value) return;
  completeError.value = '';
  if (!completeForm.value.action_taken.trim()) {
    completeError.value = '处理措施必填（后端 action_taken 为必填）';
    return;
  }
  try {
    await http.post(`/maintenance/work-orders/${completing.value.id}/complete`, {
      action_taken: completeForm.value.action_taken.trim(),
      parts_used: completeForm.value.parts_used || null,
      cost: completeForm.value.cost ? Number(completeForm.value.cost) : null,
      outcome: completeForm.value.outcome,
      root_cause: completeForm.value.root_cause || null,
      diagnosis_verdict: completeForm.value.diagnosis_verdict || null,
    });
    completeVisible.value = false;
    await load();
  } catch (e) {
    completeError.value = errMsg(e, '完成失败');
  }
}

// ---------- 批量导入（与旧页面同入口） ----------
const importStatus = ref('');
const fileInput = ref<HTMLInputElement | null>(null);

async function uploadImport(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  importStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    const r = (await http.post('/maintenance/work-orders/import', fd)) as ImportResult;
    importStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，更新 ${r.updated}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await load();
  } catch (e) {
    importStatus.value = `导入失败：${errMsg(e)}`;
  }
}

function statusTag(s: string): string {
  return s === 'done' ? 'tag-g' : s === 'cancelled' ? 'tag-o' : s === 'in_progress' ? 'tag-w' : 'tag-o';
}

onMounted(() => void load());
</script>

<template>
  <div>
    <div class="toolbar">
      <select v-model="statusFilter" class="input" @change="load">
        <option value="">全部状态</option>
        <option value="open">open</option>
        <option value="in_progress">in_progress</option>
        <option value="done">done</option>
        <option value="cancelled">cancelled</option>
      </select>
      <select v-model="priorityFilter" class="input" @change="load">
        <option value="">全部优先级</option>
        <option value="low">low</option>
        <option value="medium">medium</option>
        <option value="high">high</option>
        <option value="urgent">urgent</option>
      </select>
      <button v-permission="'maintenance.create'" class="btn btn-primary" @click="openCreate">新建工单</button>
      <button v-permission="'maintenance.create'" class="btn" @click="fileInput?.click()">批量导入</button>
      <button class="btn btn-link" @click="downloadTemplate('/maintenance/work-orders/import/template')">下载导入模板</button>
      <button class="btn" @click="load">刷新</button>
      <input ref="fileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport" />
    </div>
    <p v-if="importStatus" class="muted">{{ importStatus }}</p>
    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>
    <table v-else class="table">
      <thead>
        <tr><th>ID</th><th>标题</th><th>类型</th><th>优先级</th><th>状态</th><th>截止日期</th><th>设备</th><th>操作</th></tr>
      </thead>
      <tbody>
        <tr v-for="w in orders" :key="w.id">
          <td>#{{ w.id }}</td>
          <td>{{ w.title }}<div v-if="w.description" class="muted cell-msg">{{ w.description }}</div></td>
          <td>{{ w.order_type }}</td>
          <td>{{ w.priority }}</td>
          <td><span class="tag" :class="statusTag(w.status)">{{ w.status }}</span></td>
          <td>{{ fmtDate(w.due_date) }}</td>
          <td>{{ w.device_id != null ? `#${w.device_id}` : '-' }}</td>
          <td class="row-actions">
            <button v-permission="'maintenance.write'" class="btn btn-small" @click="openEdit(w)">编辑</button>
            <button
              v-if="w.status !== 'done' && w.status !== 'cancelled'"
              v-permission="'maintenance.close'"
              class="btn btn-small"
              @click="openComplete(w)"
            >完成</button>
            <button
              v-if="w.status !== 'done' && w.status !== 'cancelled'"
              v-permission="'maintenance.close'"
              class="btn btn-small"
              @click="closeOrder(w)"
            >关闭</button>
          </td>
        </tr>
        <tr v-if="orders.length === 0"><td colspan="8" class="muted">暂无工单</td></tr>
      </tbody>
    </table>

    <div v-if="formVisible" class="panel">
      <h3>{{ editingId === null ? '新建工单' : `编辑工单 #${editingId}` }}</h3>
      <div class="form-grid">
        <label>标题<input v-model="form.title" class="input" placeholder="工单标题" /></label>
        <label>类型
          <select v-model="form.order_type" class="input">
            <option value="repair">repair（维修）</option>
            <option value="calibration">calibration（标定）</option>
            <option value="inspection">inspection（检查）</option>
            <option value="replacement">replacement（更换）</option>
          </select>
        </label>
        <label>优先级
          <select v-model="form.priority" class="input">
            <option value="low">low</option>
            <option value="medium">medium</option>
            <option value="high">high</option>
            <option value="urgent">urgent</option>
          </select>
        </label>
        <label>状态
          <select v-model="form.status" class="input">
            <option value="open">open</option>
            <option value="in_progress">in_progress</option>
            <option value="done">done</option>
            <option value="cancelled">cancelled</option>
          </select>
        </label>
        <label>截止日期<input v-model="form.due_date" class="input" type="date" /></label>
        <label v-if="editingId === null">设备（可选）
          <DeviceSelect v-model="formDeviceId" :show-component="false" device-allow-all />
        </label>
      </div>
      <p class="muted">标定类工单后端另查 calibration.write 权限。</p>
      <p v-if="formError" class="form-error">{{ formError }}</p>
      <div class="panel-actions">
        <button class="btn btn-primary" :disabled="saving" @click="save">保存</button>
        <button class="btn" @click="formVisible = false">取消</button>
      </div>
    </div>

    <div v-if="completeVisible && completing" class="panel">
      <h3>完成工单 #{{ completing.id }}（记录维修结果）</h3>
      <div class="form-grid">
        <label>处理措施<input v-model="completeForm.action_taken" class="input" placeholder="做了什么" /></label>
        <label>用料/备件<input v-model="completeForm.parts_used" class="input" placeholder="parts used" /></label>
        <label>费用<input v-model="completeForm.cost" class="input" type="number" step="any" placeholder="cost" /></label>
        <label>结果
          <select v-model="completeForm.outcome" class="input">
            <option value="fixed">fixed（已修复）</option>
            <option value="partially_fixed">partially_fixed（部分修复）</option>
            <option value="not_fixed">not_fixed（未修复）</option>
            <option value="no_fault_found">no_fault_found（未发现故障）</option>
          </select>
        </label>
        <label>实际根因<input v-model="completeForm.root_cause" class="input" placeholder="root cause" /></label>
        <label>AI 诊断判定（带诊断的工单）
          <select v-model="completeForm.diagnosis_verdict" class="input">
            <option value="">（不判定）</option>
            <option value="correct">correct（正确）</option>
            <option value="partially_correct">partially_correct（部分正确）</option>
            <option value="incorrect">incorrect（不正确）</option>
          </select>
        </label>
      </div>
      <p class="muted">fixed / no_fault_found 会结案并关闭关联报警；partially_fixed / not_fixed 工单保持 in_progress。</p>
      <p v-if="completeError" class="form-error">{{ completeError }}</p>
      <div class="panel-actions">
        <button class="btn btn-primary" @click="submitComplete">提交完成</button>
        <button class="btn" @click="completeVisible = false">取消</button>
      </div>
    </div>
  </div>
</template>
