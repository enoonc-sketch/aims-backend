<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import {
  pct,
  type DeviceHit,
  type DiagnosisConfirmStatus,
  type DiagnosisResult,
  type DiagnosisResultSchema,
  type EvidenceSourceType,
} from './types';

/**
 * 诊断面板（阶段 D 第四期）。
 * 旧页面（11-ai-center/03-links-and-actions.js runDiagnosis）行为：选组分+症状后
 * POST /ai/diagnose（ai.run），展示症状/诊断/置信度/模型与规则包版本/依据摘要/建议，
 * 可一键创建工单（POST /maintenance/work-orders，maintenance.create）。
 * 本期新增阶段 C 证据契约展示：诊断落库后拉 GET /ai/diagnoses/{id}/result，
 * 证据按五类来源（原始测量/统计特征/规则判断/知识库/AI 推理）分组展示，
 * 并提供确认/修正/驳回（POST /ai/diagnoses/{id}/confirm，ai.feedback；
 * MODIFIED 必须填实际根因，后端 422 校验）。
 */

const props = defineProps<{
  device: DeviceHit | null;
  preselectComponent?: string;
}>();

const auth = useAuthStore();
const router = useRouter();

const component = ref('');
const symptom = ref('');
const running = ref(false);
const error = ref('');
const result = ref<DiagnosisResult | null>(null);
const contract = ref<DiagnosisResultSchema | null>(null);
const contractError = ref('');

// 确认闭环表单
const confirmStatus = ref<DiagnosisConfirmStatus>('CONFIRMED');
const confirmedCause = ref('');
const repairResult = ref('');
const confirmComment = ref('');
const confirming = ref(false);
const confirmMsg = ref('');

// 工单
const woBusy = ref(false);
const woMsg = ref('');

watch(
  () => props.device,
  (d) => {
    result.value = null;
    contract.value = null;
    error.value = '';
    confirmMsg.value = '';
    woMsg.value = '';
    const comps = d?.components ?? [];
    component.value =
      props.preselectComponent && comps.includes(props.preselectComponent)
        ? props.preselectComponent
        : (comps[0] ?? '');
  },
  { immediate: true },
);

const confPct = computed(() => pct(result.value?.confidence));

const severityClass = computed(() => {
  const r = result.value;
  if (!r) return 'alert-normal';
  if (/HIGH SEVERITY/i.test(r.diagnosis || '')) return 'alert-critical';
  return confPct.value >= 60 ? 'alert-warning' : 'alert-normal';
});

const flatEvidence = computed(() => {
  const ev = (result.value?.evidence ?? {}) as Record<string, unknown>;
  return {
    rule_id: ev.rule_id != null ? String(ev.rule_id) : '-',
    points: ev.points != null ? String(ev.points) : '-',
    bad_excluded: ev.bad_excluded != null ? String(ev.bad_excluded) : '-',
  };
});

const SOURCE_LABELS: Record<EvidenceSourceType, string> = {
  RAW_MEASUREMENT: '原始测量',
  STATISTICAL_METRIC: '统计特征',
  RULE_MATCH: '规则判断',
  KNOWLEDGE_BASE: '知识库',
  AI_INFERENCE: 'AI 推理',
};

const SOURCE_CLASSES: Record<EvidenceSourceType, string> = {
  RAW_MEASUREMENT: 'tag-g',
  STATISTICAL_METRIC: 'tag-o',
  RULE_MATCH: 'tag-w',
  KNOWLEDGE_BASE: 'tag-g',
  AI_INFERENCE: 'tag-r',
};

const CONFIRM_LABELS: Record<DiagnosisConfirmStatus, string> = {
  PENDING_REVIEW: '待人工审核',
  CONFIRMED: '已确认',
  MODIFIED: '已修正根因',
  REJECTED: '已驳回',
};

async function runDiagnosis(): Promise<void> {
  error.value = '';
  contract.value = null;
  contractError.value = '';
  confirmMsg.value = '';
  woMsg.value = '';
  if (!props.device) {
    error.value = '请先在上方搜索框选择一台设备。';
    return;
  }
  if (!component.value) {
    error.value = '该设备暂无 TAG —— 请先在 Devices/Comm 导入 TAG';
    return;
  }
  running.value = true;
  try {
    const body: Record<string, unknown> = { device_id: props.device.id, component_name: component.value };
    if (symptom.value) body.symptom = symptom.value;
    result.value = (await http.post('/ai/diagnose', body, { timeout: 60000 })) as DiagnosisResult;
    if (result.value.id != null) {
      try {
        contract.value = (await http.get(
          `/ai/diagnoses/${result.value.id}/result`,
        )) as DiagnosisResultSchema;
        confirmStatus.value = contract.value.confirm_status;
        confirmedCause.value = contract.value.confirmed_cause ?? '';
        repairResult.value = contract.value.repair_verification_result ?? '';
      } catch (e) {
        contractError.value = `证据契约加载失败：${e instanceof Error ? e.message : e}`;
      }
    }
  } catch (e) {
    error.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    running.value = false;
  }
}

async function submitConfirm(): Promise<void> {
  confirmMsg.value = '';
  const id = result.value?.id;
  if (id == null) return;
  if (confirmStatus.value === 'MODIFIED' && !confirmedCause.value.trim()) {
    confirmMsg.value = '修正时必须填写实际根因。';
    return;
  }
  confirming.value = true;
  try {
    await http.post(`/ai/diagnoses/${id}/confirm`, {
      confirm_status: confirmStatus.value,
      confirmed_cause: confirmedCause.value.trim() || null,
      repair_verification_result: repairResult.value.trim() || null,
      comment: confirmComment.value.trim() || null,
    });
    contract.value = (await http.get(`/ai/diagnoses/${id}/result`)) as DiagnosisResultSchema;
    confirmMsg.value = '已保存确认结果。';
  } catch (e) {
    confirmMsg.value = `保存失败：${e instanceof Error ? e.message : e}`;
  } finally {
    confirming.value = false;
  }
}

async function createWorkOrder(): Promise<void> {
  const r = result.value;
  const d = props.device;
  if (!r || !d || woBusy.value) return;
  woBusy.value = true;
  woMsg.value = '';
  try {
    const title = `[AI] ${d.device_code} ${component.value}: ${r.diagnosis}`.slice(0, 190);
    const wo = (await http.post('/maintenance/work-orders', {
      device_id: d.id,
      title,
      order_type: 'inspection',
      priority: confPct.value >= 75 ? 'high' : 'medium',
    })) as { id: number };
    woMsg.value = `工单已创建 #${wo.id}`;
  } catch (e) {
    woMsg.value = `创建工单失败：${e instanceof Error ? e.message : e}`;
  } finally {
    woBusy.value = false;
  }
}
</script>

<template>
  <div>
    <div class="toolbar">
      <select v-model="component" class="input" style="flex: 1" :disabled="!device || device.components.length === 0">
        <option v-if="!device" value="">请先选择设备</option>
        <option v-else-if="device.components.length === 0" value="">该设备暂无 TAG</option>
        <option v-for="c in device?.components ?? []" :key="c" :value="c">{{ c }}</option>
      </select>
      <select v-model="symptom" class="input" style="flex: 1">
        <option value="">自动识别症状</option>
        <option value="Drift">Drift</option>
        <option value="Noise">Noise</option>
        <option value="Response">Response</option>
      </select>
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="running" @click="runDiagnosis">
        {{ running ? '处理中…' : '诊断' }}
      </button>
    </div>

    <p v-if="error" class="form-error">{{ error }}</p>

    <template v-if="result">
      <div class="alert-item" :class="severityClass">
        <strong>{{ device?.device_code }}</strong> · {{ component }}
        <br />症状：<b>{{ result.symptom }}</b>
        <span v-if="result.symptom_auto_detected" class="ai-pill">自动识别</span>
        <br />{{ result.diagnosis }}
        <br />置信度：{{ confPct }}%
        <br />模型版本：{{ result.model_version || 'unknown' }} · 规则包版本：{{ result.rule_pack_version || 'unknown' }}
        <br />诊断依据：规则 {{ flatEvidence.rule_id }} · 有效读数 {{ flatEvidence.points }} · 已剔除 bad 读数 {{ flatEvidence.bad_excluded }}
        <br />建议：{{ result.recommendation }}
      </div>

      <div v-if="result.references?.length" class="panel">
        <h3>知识库参考</h3>
        <div v-for="ref in result.references" :key="ref.chunk_id" class="kb-ref">
          <b>{{ ref.document_title }}</b>
          <span class="muted">（chunk #{{ ref.chunk_id }} · 相关度 {{ ref.score }}）</span>
          <p>{{ ref.excerpt }}</p>
        </div>
      </div>

      <!-- 阶段 C：证据契约（五类来源） -->
      <p v-if="contractError" class="form-error">{{ contractError }}</p>
      <div v-if="contract" class="panel">
        <h3>证据链（DiagnosisResult 契约）</h3>
        <div class="detail-grid">
          <span>诊断 ID：{{ contract.diagnosis_id }}</span>
          <span>异常类别：{{ contract.anomaly_category }}</span>
          <span>等级：{{ contract.severity }}</span>
          <span>置信度：{{ pct(contract.confidence) }}%</span>
          <span v-if="contract.rag_trace_id">RAG 追踪：{{ contract.rag_trace_id }}</span>
          <span>确认状态：{{ CONFIRM_LABELS[contract.confirm_status] }}<template v-if="contract.confirmed_by">（{{ contract.confirmed_by }}）</template></span>
        </div>
        <div v-if="contract.probable_causes.length" style="margin: 8px 0">
          <b>可能原因：</b>
          <ul class="plain-list">
            <li v-for="(c, i) in contract.probable_causes" :key="i">{{ c }}</li>
          </ul>
        </div>
        <table class="table">
          <thead>
            <tr><th>来源</th><th>引用</th><th>证据内容</th><th>观测值</th></tr>
          </thead>
          <tbody>
            <tr v-for="(ev, i) in contract.evidences" :key="i">
              <td><span class="tag" :class="SOURCE_CLASSES[ev.source_type]">{{ SOURCE_LABELS[ev.source_type] }}</span></td>
              <td>{{ ev.reference_id }}</td>
              <td class="cell-msg">{{ ev.description }}</td>
              <td>{{ ev.observed_value || '-' }}</td>
            </tr>
          </tbody>
        </table>
        <div v-if="contract.recommended_steps.length" style="margin-top: 8px">
          <b>推荐处置步骤：</b>
          <ol class="plain-list">
            <li v-for="(s, i) in contract.recommended_steps" :key="i">{{ s }}</li>
          </ol>
        </div>
        <p v-if="contract.related_knowledge_refs.length" class="muted">
          关联知识条目：{{ contract.related_knowledge_refs.join('、') }}
        </p>

        <!-- 人工确认闭环 -->
        <div v-if="auth.hasPermission('ai.feedback')" class="panel" style="margin-top: 14px">
          <h3>人工确认</h3>
          <div class="form-grid">
            <label>确认状态
              <select v-model="confirmStatus" class="input">
                <option value="CONFIRMED">确认（诊断正确）</option>
                <option value="MODIFIED">修正（填写实际根因）</option>
                <option value="REJECTED">驳回（误报）</option>
              </select>
            </label>
            <label>实际根因{{ confirmStatus === 'MODIFIED' ? '（必填）' : '（可空）' }}
              <input v-model="confirmedCause" class="input" placeholder="如：载气压力过低" />
            </label>
            <label>维修验证结果（可空）
              <input v-model="repairResult" class="input" placeholder="如：更换减压阀后基线恢复" />
            </label>
            <label>备注（可空）
              <input v-model="confirmComment" class="input" />
            </label>
          </div>
          <p v-if="confirmMsg" class="muted">{{ confirmMsg }}</p>
          <div class="panel-actions">
            <button class="btn btn-primary" :disabled="confirming" @click="submitConfirm">保存确认</button>
          </div>
        </div>
      </div>

      <div class="toolbar" style="margin-top: 14px">
        <button v-permission="'maintenance.create'" class="btn btn-primary" :disabled="woBusy" @click="createWorkOrder">创建工单</button>
        <button class="btn" @click="router.push('/maint')">维护 SOP ↗</button>
        <button class="btn" @click="router.push('/danal')">数据分析 ↗</button>
      </div>
      <p v-if="woMsg" class="muted">{{ woMsg }}</p>
    </template>
  </div>
</template>
