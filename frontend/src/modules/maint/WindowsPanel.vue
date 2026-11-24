<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { errMsg, fmtTime } from '@/modules/shared/format';

/**
 * 维护窗口面板（阶段 D 第五期）。
 * 旧页面 maint「Maintenance Windows」页签（js/07-maintenance-sync.js 的 mw*）：
 * 设备+组分（空=整台）+类型（maintenance/calibration/other）+时长（1–10080 分钟）
 * +原因（必填）→ POST /maintenance/windows（maintenance.write）；列表
 * GET /maintenance/windows?limit=100&include_ended=，列含被压制越限/被标记读数，
 * 生效中/待生效可「立即结束/取消」（POST /{id}/end，maintenance.write）。
 */

interface WindowOut {
  id: number;
  device_id: number;
  device_code?: string | null;
  component_name?: string | null;
  kind: string;
  reason: string;
  start_time: string;
  end_time: string;
  ended_at?: string | null;
  status: string;
  suppressed_breaches: number;
  readings_flagged: number;
}

const rows = ref<WindowOut[]>([]);
const loading = ref(true);
const error = ref('');
const showEnded = ref(false);

const deviceId = ref<number | null>(null);
const component = ref('');
const kind = ref('maintenance');
const minutes = ref(60);
const reason = ref('');
const msg = ref('');
const msgOk = ref(true);

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const r = (await http.get('/maintenance/windows', {
      params: { limit: 100, include_ended: showEnded.value },
    })) as WindowOut[];
    rows.value = Array.isArray(r) ? r : [];
  } catch (e) {
    error.value = errMsg(e, '维护窗口加载失败');
  } finally {
    loading.value = false;
  }
}

async function create(): Promise<void> {
  msg.value = '';
  if (deviceId.value == null) {
    msgOk.value = false;
    msg.value = '请先选择一台来自数据库的设备。';
    return;
  }
  if (reason.value.trim().length < 2) {
    msgOk.value = false;
    msg.value = '必须写明原因（审计要用）。';
    return;
  }
  const mins = Math.round(minutes.value);
  if (!(mins >= 1 && mins <= 10080)) {
    msgOk.value = false;
    msg.value = '时长必须在 1 分钟到 7 天（10080 分钟）之间。';
    return;
  }
  try {
    await http.post('/maintenance/windows', {
      device_id: deviceId.value,
      component_name: component.value || null,
      kind: kind.value,
      reason: reason.value.trim(),
      duration_minutes: mins,
    });
    reason.value = '';
    msgOk.value = true;
    msg.value = '窗口已开始：之后入库的读数会标记为“维护中”，到期或结束前不触发工艺报警。';
    await load();
  } catch (e) {
    msgOk.value = false;
    msg.value = `失败：${errMsg(e)}`;
  }
}

async function endWindow(w: WindowOut): Promise<void> {
  if (!window.confirm('立即结束这个窗口？之后到达的读数会恢复正常评估和报警。')) return;
  try {
    await http.post(`/maintenance/windows/${w.id}/end`);
    await load();
  } catch (e) {
    msgOk.value = false;
    msg.value = `失败：${errMsg(e)}`;
  }
}

function statusTag(st: string): string {
  return st === 'active' ? 'tag-g' : st === 'scheduled' ? 'tag-w' : 'tag-o';
}
const STATUS_LABEL: Record<string, string> = { active: '生效中', scheduled: '待生效', expired: '已到期', ended: '已结束' };
const KIND_LABEL: Record<string, string> = { maintenance: '维护', calibration: '标定', other: '其他' };

onMounted(() => void load());
</script>

<template>
  <div>
    <p class="muted">
      窗口生效期间，该设备（或组分）的读数标记为“维护中”：不触发工艺报警，也不进入 AI 分析。每个窗口必须有原因和到期时间（最长 7 天）。
    </p>
    <div class="toolbar">
      <DeviceSelect v-model="deviceId" v-model:component="component" />
      <select v-model="kind" class="input">
        <option value="maintenance">维护</option>
        <option value="calibration">标定</option>
        <option value="other">其他</option>
      </select>
      <label class="check-label">时长（分钟）<input v-model.number="minutes" class="input" type="number" min="1" max="10080" style="width: 90px" /></label>
    </div>
    <div class="toolbar">
      <input v-model="reason" class="input" style="flex: 1" maxlength="500" placeholder="原因（必填）" @keydown.enter="create" />
      <button v-permission="'maintenance.write'" class="btn btn-primary" @click="create">开始窗口</button>
    </div>
    <p v-if="msg" :style="{ color: msgOk ? '#389e0d' : '#cf1322', fontSize: '13px' }">{{ msg }}</p>
    <label class="check-label"><input v-model="showEnded" type="checkbox" @change="load" /> 显示已结束窗口</label>
    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>
    <table v-else class="table">
      <thead>
        <tr><th>设备</th><th>组分</th><th>类型</th><th>原因</th><th>开始</th><th>结束</th><th>状态</th><th>被压制越限</th><th>被标记读数</th><th>操作</th></tr>
      </thead>
      <tbody>
        <tr v-for="w in rows" :key="w.id">
          <td>{{ w.device_code || w.device_id }}</td>
          <td>{{ w.component_name || '（整台设备）' }}</td>
          <td>{{ KIND_LABEL[w.kind] || w.kind }}</td>
          <td class="cell-msg">{{ w.reason }}</td>
          <td>{{ fmtTime(w.start_time) }}</td>
          <td>{{ fmtTime(w.ended_at && w.ended_at < w.end_time ? w.ended_at : w.end_time) }}</td>
          <td><span class="tag" :class="statusTag(w.status)">{{ STATUS_LABEL[w.status] || w.status }}</span></td>
          <td>{{ w.suppressed_breaches }}</td>
          <td>{{ w.readings_flagged }}</td>
          <td class="row-actions">
            <button
              v-if="w.status === 'active' || w.status === 'scheduled'"
              v-permission="'maintenance.write'"
              class="btn btn-small"
              @click="endWindow(w)"
            >{{ w.status === 'scheduled' ? '取消' : '立即结束' }}</button>
          </td>
        </tr>
        <tr v-if="rows.length === 0"><td colspan="10" class="muted">没有维护窗口</td></tr>
      </tbody>
    </table>
  </div>
</template>
