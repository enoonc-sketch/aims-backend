<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { http } from '@/services/http';
import type { DeviceHit, PredictionPoint, PredictionResult } from './types';

/**
 * 预测面板（阶段 D 第四期）。
 * 旧页面（11-ai-center/04-prediction-and-entry.js runPrediction）行为：选组分 +
 * 预测时长（1–168h，默认 24）后 POST /ai/predict（ai.run），展示模型名/趋势/
 * 首末预测值（含 95% 区间）与带置信带的 SVG 折线（aiSparkline）。
 * 本期仍走既有 /ai/predict 入口（阶段 C 的新预测引擎尚未接 API，按任务要求不擅自切换）。
 */

const props = defineProps<{
  device: DeviceHit | null;
  preselectComponent?: string;
}>();

const component = ref('');
const hours = ref(24);
const running = ref(false);
const error = ref('');
const result = ref<PredictionResult | null>(null);

watch(
  () => props.device,
  (d) => {
    result.value = null;
    error.value = '';
    const comps = d?.components ?? [];
    component.value =
      props.preselectComponent && comps.includes(props.preselectComponent)
        ? props.preselectComponent
        : (comps[0] ?? '');
  },
  { immediate: true },
);

const TREND_LABELS: Record<string, string> = { rising: '上升', falling: '下降', stable: '平稳' };

function f3(v: number): string {
  return Number(v).toFixed(3);
}

function rangeText(p: PredictionPoint | undefined): string {
  if (!p) return '-';
  return f3(p.value) + (p.lower != null && p.upper != null ? ` (${f3(p.lower)} – ${f3(p.upper)})` : '');
}

// 与旧 aiSparkline 一致：560×150、边距 30、置信带多边形 + 中线 + 最大/最小标注
const spark = computed(() => {
  const pts = result.value?.predicted_values ?? [];
  const W = 560;
  const H = 150;
  const P = 30;
  const n = pts.length;
  if (!n) return null;
  const lo = pts.map((p) => (p.lower != null ? p.lower : p.value));
  const hi = pts.map((p) => (p.upper != null ? p.upper : p.value));
  let min = Math.min(...lo);
  let max = Math.max(...hi);
  if (max === min) {
    max += 1;
    min -= 1;
  }
  const x = (i: number) => P + (n > 1 ? (i * (W - 2 * P)) / (n - 1) : 0);
  const y = (v: number) => H - P - ((v - min) / (max - min)) * (H - 2 * P);
  const up: string[] = [];
  const dn: string[] = [];
  const ln: string[] = [];
  pts.forEach((p, i) => {
    up.push(`${x(i).toFixed(1)},${y(p.upper != null ? p.upper : p.value).toFixed(1)}`);
    dn.unshift(`${x(i).toFixed(1)},${y(p.lower != null ? p.lower : p.value).toFixed(1)}`);
    ln.push(`${x(i).toFixed(1)},${y(p.value).toFixed(1)}`);
  });
  return { W, H, P, band: up.concat(dn).join(' '), line: ln.join(' '), min, max };
});

async function runPrediction(): Promise<void> {
  error.value = '';
  if (!props.device) {
    error.value = '请先在上方搜索框选择一台设备。';
    return;
  }
  if (!component.value) {
    error.value = '该设备暂无 TAG —— 请先在 Devices/Comm 导入 TAG';
    return;
  }
  const h = Math.max(1, Math.min(168, Math.trunc(hours.value) || 24));
  hours.value = h;
  running.value = true;
  try {
    result.value = (await http.post(
      '/ai/predict',
      { device_id: props.device.id, component_name: component.value, horizon_hours: h },
      { timeout: 60000 },
    )) as PredictionResult;
  } catch (e) {
    error.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    running.value = false;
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
      <label class="check-label">预测时长(小时)
        <input v-model.number="hours" type="number" class="input" min="1" max="168" style="width: 80px" />
      </label>
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="running" @click="runPrediction">
        {{ running ? '处理中…' : '预测' }}
      </button>
    </div>

    <p v-if="error" class="form-error">{{ error }}</p>

    <template v-if="result">
      <div class="alert-item alert-normal">
        <strong>{{ device?.device_code }}</strong> · {{ component }} · {{ result.horizon_hours }}h
        <br />模型：<b>{{ result.model_name }}</b>
        <span v-if="result.trend" class="ai-pill">趋势：{{ TREND_LABELS[result.trend] ?? result.trend }}</span>
        <br />预测值：{{ rangeText(result.predicted_values[0]) }} → {{ rangeText(result.predicted_values[result.predicted_values.length - 1]) }}
        <span class="muted">(95% 区间)</span>
      </div>
      <svg v-if="spark" class="ai-svg" :viewBox="`0 0 ${spark.W} ${spark.H}`" role="img">
        <polygon :points="spark.band" fill="#1890ff" fill-opacity="0.12" />
        <polyline :points="spark.line" fill="none" stroke="#1890ff" stroke-width="2" />
        <text x="4" :y="spark.P + 4" font-size="10" fill="#999">{{ spark.max.toFixed(2) }}</text>
        <text x="4" :y="spark.H - spark.P + 4" font-size="10" fill="#999">{{ spark.min.toFixed(2) }}</text>
      </svg>
    </template>
  </div>
</template>
