<script setup lang="ts">
import { ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { errMsg, fmtNum } from '@/modules/shared/format';

/**
 * ROI 面板（阶段 D 第五期）。
 * 旧页面：设备 + 周期（月，1–120）+ 年收益（可选）→ POST /ai/roi/generate
 * （ai.run，180s）→ 指标卡（购置价值/账面净值/折旧/维护成本/ROI %/回收期等，
 * ROI 为负标红）+ 风险标记 + 数据缺口 + 叙述 + 假设/公式（折叠）。
 * 指标行定义与旧 ROI_ROWS 一致（字段名/中文名/小数位）。
 */

interface RoiMessage {
  zh?: string;
  en?: string;
}

interface RoiResult {
  device_code: string;
  asset_code?: string | null;
  metrics: Record<string, number | null>;
  flags: RoiMessage[];
  data_gaps: RoiMessage[];
  assumptions: RoiMessage[];
  formulas: RoiMessage[];
  narrative: string;
  generated_by: string;
  notes: string[];
}

// 与旧 ROI_ROWS 一致：[字段, 中文名, 小数位]
const ROI_ROWS: [string, string, number][] = [
  ['purchase_value', '购置价值', 0],
  ['net_book_value', '账面净值', 0],
  ['net_book_value_pct', '净值占比 %', 1],
  ['depreciation_in_period', '期间折旧', 0],
  ['maintenance_cost', '期间维护成本', 0],
  ['annual_maintenance_cost', '年化维护成本', 0],
  ['maintenance_cost_ratio_pct', '维护成本占比 %', 2],
  ['total_cost_period', '期间总成本', 0],
  ['work_orders', '工单数', 0],
  ['corrective_share_pct', '故障性工单占比 %', 0],
  ['alarms', '报警次数', 0],
  ['cost_per_work_order', '单工单成本', 0],
  ['benefit_period', '期间收益', 0],
  ['net_benefit_period', '期间净收益', 0],
  ['roi_pct', 'ROI %', 1],
  ['payback_months', '回收期（月）', 1],
];

const deviceId = ref<number | null>(null);
const period = ref(12);
const benefit = ref('');
const generating = ref(false);
const result = ref<RoiResult | null>(null);
const error = ref('');

async function calc(): Promise<void> {
  error.value = '';
  result.value = null;
  if (deviceId.value == null) {
    error.value = '请先选择一台来自数据库的设备';
    return;
  }
  generating.value = true;
  try {
    const body: Record<string, unknown> = {
      device_id: deviceId.value,
      period_months: Math.max(1, Math.min(120, Math.round(period.value) || 12)),
      lang: 'zh',
    };
    const b = parseFloat(benefit.value);
    if (!Number.isNaN(b) && b >= 0) body.annual_benefit = b;
    result.value = (await http.post('/ai/roi/generate', body, { timeout: 180000 })) as RoiResult;
  } catch (e) {
    error.value = errMsg(e, '计算失败');
  } finally {
    generating.value = false;
  }
}
</script>

<template>
  <div>
    <div class="toolbar">
      <DeviceSelect v-model="deviceId" :show-component="false" />
      <label class="check-label">周期（月）<input v-model.number="period" class="input" type="number" min="1" max="120" style="width: 80px" /></label>
      <input v-model="benefit" class="input" type="number" min="0" placeholder="年收益（可选）" style="width: 170px" />
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="generating" @click="calc">
        {{ generating ? '计算中…' : 'AI ROI' }}
      </button>
    </div>
    <p v-if="error" class="form-error">{{ error }}</p>
    <div v-if="result">
      <div class="ai-meta">
        <b>{{ result.device_code }}</b><span v-if="result.asset_code"> · {{ result.asset_code }}</span>
        · {{ result.metrics.period_months }} 个月 · 生成方式：{{ result.generated_by }}
      </div>
      <div class="kpi-grid">
        <div v-for="[key, label, digits] in ROI_ROWS.filter(([k]) => result!.metrics[k] != null)" :key="key" class="kpi">
          <span>{{ label }}</span>
          <strong
            :style="key === 'roi_pct' ? { color: Number(result.metrics.roi_pct) >= 0 ? '#389e0d' : '#f5222d', fontSize: '18px' } : { fontSize: '18px' }"
          >{{ fmtNum(result.metrics[key], digits) }}</strong>
        </div>
      </div>
      <p v-if="result.metrics.roi_pct == null" class="muted">未提供年收益时不计算 ROI %，仅展示成本侧指标。</p>
      <div v-if="result.flags?.length">
        <h3>风险标记</h3>
        <div v-for="(f, i) in result.flags" :key="i" class="alert-item alert-warning">{{ f.zh || f.en }}</div>
      </div>
      <div v-if="result.data_gaps?.length">
        <h3>数据缺口</h3>
        <div v-for="(g, i) in result.data_gaps" :key="i" class="alert-item alert-normal">{{ g.zh || g.en }}</div>
      </div>
      <div class="sop-body" style="white-space: pre-wrap">{{ result.narrative }}</div>
      <div v-for="(n, i) in result.notes" :key="i" class="muted">{{ n }}</div>
      <details v-if="result.assumptions?.length || result.formulas?.length" style="margin-top: 8px">
        <summary class="muted">假设与公式</summary>
        <div v-for="(a, i) in [...(result.assumptions || []), ...(result.formulas || [])]" :key="i" class="muted">• {{ a.zh || a.en }}</div>
      </details>
    </div>
  </div>
</template>
