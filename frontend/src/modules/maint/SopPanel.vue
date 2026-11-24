<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { errMsg, fmtTime } from '@/modules/shared/format';

/**
 * SOP 面板（阶段 D 第五期）。
 * 旧页面 maint SOP 页签：设备+类型（Calibration/Replacement/Maintenance）+组分 →
 * POST /ai/sop/generate（ai.run，180s）→ 草稿正文 + 上下文（已审 SOP/未结报警/
 * 未结工单/备件/知识命中）+ 来源列表 → 「保存」POST /maintenance/sop
 * （maintenance.write，version='AI-draft'，存操作员看过的原文）。
 * 本期另加已存 SOP 列表（GET /maintenance/sop，旧页面未展示，属补齐）。
 */

interface SopGenerateResult {
  device_id: number;
  device_code: string;
  device_model_id?: number | null;
  sop_type: string;
  title: string;
  content: string;
  generated_by: string;
  sources: { type: string; title: string; excerpt?: string }[];
  context: Record<string, unknown>;
  notes: string[];
}

interface SopOut {
  id: number;
  device_model_id?: number | null;
  sop_type: string;
  title: string;
  content: string;
  version: string;
  created_at: string;
}

const deviceId = ref<number | null>(null);
const component = ref('');
const sopType = ref('Calibration');
const generating = ref(false);
const result = ref<SopGenerateResult | null>(null);
const genError = ref('');
const saveMsg = ref('');
const saving = ref(false);

async function generate(): Promise<void> {
  genError.value = '';
  saveMsg.value = '';
  result.value = null;
  if (deviceId.value == null) {
    genError.value = '请先选择一台来自数据库的设备';
    return;
  }
  generating.value = true;
  try {
    result.value = (await http.post(
      '/ai/sop/generate',
      { device_id: deviceId.value, sop_type: sopType.value, component_name: component.value || null, lang: 'zh' },
      { timeout: 180000 },
    )) as SopGenerateResult;
  } catch (e) {
    genError.value = errMsg(e, '生成失败');
  } finally {
    generating.value = false;
  }
}

async function saveSop(): Promise<void> {
  if (!result.value) return;
  saving.value = true;
  saveMsg.value = '';
  try {
    const row = (await http.post('/maintenance/sop', {
      device_model_id: result.value.device_model_id,
      sop_type: result.value.sop_type,
      title: result.value.title,
      content: result.value.content,
      version: 'AI-draft',
    })) as SopOut;
    saveMsg.value = `已保存为 SOP #${row.id}${result.value.device_model_id == null ? '（设备无型号，未按型号归档）' : ''}`;
    await loadSaved();
  } catch (e) {
    saveMsg.value = `保存失败：${errMsg(e)}`;
  } finally {
    saving.value = false;
  }
}

const saved = ref<SopOut[]>([]);
const savedError = ref('');

async function loadSaved(): Promise<void> {
  savedError.value = '';
  try {
    const rows = (await http.get('/maintenance/sop', { params: { limit: 50 } })) as SopOut[];
    saved.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    savedError.value = errMsg(e, '已存 SOP 加载失败');
  }
}

const SRC_LABEL: Record<string, string> = { sop: '已审 SOP', knowledge: '知识库', diagnosis: '诊断', correlation: '相关性' };

onMounted(() => void loadSaved());
</script>

<template>
  <div>
    <div class="toolbar">
      <DeviceSelect v-model="deviceId" v-model:component="component" />
      <select v-model="sopType" class="input">
        <option>Calibration</option>
        <option>Replacement</option>
        <option>Maintenance</option>
      </select>
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="generating" @click="generate">
        {{ generating ? '生成中…' : 'AI 生成 SOP' }}
      </button>
    </div>
    <p v-if="genError" class="form-error">{{ genError }}</p>
    <div v-if="result">
      <div class="ai-meta">
        <span class="ai-pill">草稿（需人工确认）</span>
        <span>生成方式：{{ result.generated_by }}</span>
        <span class="muted">
          上下文：{{ result.context.has_vetted_sop ? '有已审 SOP · ' : '' }}{{ result.context.open_alarms }} 个未结报警 ·
          {{ result.context.open_work_orders }} 个未结工单 · {{ result.context.spare_parts }} 件备件 ·
          {{ result.context.knowledge_hits }} 条知识命中
        </span>
      </div>
      <pre class="sop-body">{{ result.content }}</pre>
      <div v-if="result.sources?.length" class="ai-meta">
        <b>来源</b>
        <div v-for="(s, i) in result.sources" :key="i">
          • <span class="ai-pill">{{ SRC_LABEL[s.type] || s.type }}</span> {{ s.title }}
          <span v-if="s.excerpt" class="muted">— {{ s.excerpt }}</span>
        </div>
      </div>
      <div v-for="(n, i) in result.notes" :key="i" class="muted">{{ n }}</div>
      <div class="panel-actions">
        <button v-permission="'maintenance.write'" class="btn" :disabled="saving" @click="saveSop">保存草稿</button>
      </div>
      <p v-if="saveMsg" class="muted">{{ saveMsg }}</p>
    </div>

    <h3>已保存 SOP</h3>
    <p v-if="savedError" class="form-error">{{ savedError }}</p>
    <table v-else class="table">
      <thead><tr><th>ID</th><th>标题</th><th>类型</th><th>版本</th><th>创建时间</th></tr></thead>
      <tbody>
        <tr v-for="s in saved" :key="s.id">
          <td>#{{ s.id }}</td><td>{{ s.title }}</td><td>{{ s.sop_type }}</td><td>{{ s.version }}</td><td>{{ fmtTime(s.created_at) }}</td>
        </tr>
        <tr v-if="saved.length === 0"><td colspan="5" class="muted">暂无已存 SOP</td></tr>
      </tbody>
    </table>
  </div>
</template>
