<script setup lang="ts">
import { computed } from 'vue';

/**
 * 轻量手写 SVG 趋势图（阶段 D 第二期）。
 * 旧界面无 ECharts（图表均为手写 canvas/SVG），本期不引入图表库：
 * 用 SVG polyline 复刻基本折线形态。与旧数据页趋势图（09-data）的差异：
 * 无缩放/十字线/多序列图例交互，仅单序列静态折线 + 最大/最小标注。
 */
export interface TrendPoint {
  time: string;
  value: number;
}

const props = defineProps<{
  points: TrendPoint[];
  width?: number;
  height?: number;
}>();

const W = computed(() => props.width ?? 640);
const H = computed(() => props.height ?? 180);
const PAD = 8;

const stats = computed(() => {
  const vals = props.points.map((p) => p.value);
  if (!vals.length) return null;
  return { min: Math.min(...vals), max: Math.max(...vals) };
});

const polyline = computed(() => {
  const pts = props.points;
  const s = stats.value;
  if (!pts.length || !s) return '';
  const span = s.max - s.min || 1;
  const iw = W.value - PAD * 2;
  const ih = H.value - PAD * 2;
  return pts
    .map((p, i) => {
      const x = PAD + (pts.length === 1 ? iw / 2 : (i / (pts.length - 1)) * iw);
      const y = PAD + ih - ((p.value - s.min) / span) * ih;
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    })
    .join(' ');
});
</script>

<template>
  <div class="trend-chart">
    <p v-if="!points.length" class="muted">暂无趋势数据</p>
    <template v-else>
      <svg :width="W" :height="H" :viewBox="`0 0 ${W} ${H}`" role="img">
        <polyline :points="polyline" fill="none" stroke="#2563eb" stroke-width="1.5" />
      </svg>
      <div class="trend-meta muted">
        <span>最小 {{ stats?.min }}</span>
        <span>最大 {{ stats?.max }}</span>
        <span>{{ points.length }} 个点</span>
        <span>{{ points[0]?.time.replace('T', ' ').slice(0, 19) }} ~ {{ points[points.length - 1]?.time.replace('T', ' ').slice(0, 19) }}</span>
      </div>
    </template>
  </div>
</template>
