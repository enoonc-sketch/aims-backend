<script setup lang="ts">
import { computed } from 'vue';

/**
 * 多序列 SVG 趋势图（阶段 D 第三期）。
 * 复刻旧数据页 dmTrendSvg（frontend_src/js/09-data/02-trend-and-cloud.js）的形态：
 * 900×340 画布、5 条水平网格线带数值标签、5 个时间刻度、DM_COLORS 配色、
 * 图例带每条曲线的点数；单点序列画圆点。无缩放/十字线（与旧图一致）。
 * x 为数值：时间序列传 epoch 毫秒并置 xIsTime，刻度格式化为 M/D HH:mm；
 * 非时间序列传序号，刻度直接显示数值。data 与 danal 共用。
 */
export interface ChartPoint {
  x: number;
  y: number;
}

export interface ChartSeries {
  name: string;
  points: ChartPoint[];
}

const props = withDefaults(
  defineProps<{
    series: ChartSeries[];
    xIsTime?: boolean;
    width?: number;
    height?: number;
  }>(),
  { xIsTime: true, width: 900, height: 340 },
);

const COLORS = ['#1890ff', '#52c41a', '#faad14', '#f5222d', '#722ed1', '#13c2c2', '#eb2f96', '#fa8c16'];
const L = 56;
const R = 16;
const T = 16;
const B = 34;

const allPoints = computed(() => props.series.flatMap((s) => s.points));

const scale = computed(() => {
  const all = allPoints.value;
  if (!all.length) return null;
  let xmin = Math.min(...all.map((p) => p.x));
  let xmax = Math.max(...all.map((p) => p.x));
  let ymin = Math.min(...all.map((p) => p.y));
  let ymax = Math.max(...all.map((p) => p.y));
  if (xmax === xmin) xmax = xmin + 1;
  if (ymax === ymin) {
    ymax += 1;
    ymin -= 1;
  }
  const pad = (ymax - ymin) * 0.06;
  ymin -= pad;
  ymax += pad;
  return { xmin, xmax, ymin, ymax };
});

function sx(x: number): number {
  const s = scale.value;
  if (!s) return L;
  return L + ((x - s.xmin) / (s.xmax - s.xmin)) * (props.width - L - R);
}

function sy(y: number): number {
  const s = scale.value;
  if (!s) return T;
  return T + (1 - (y - s.ymin) / (s.ymax - s.ymin)) * (props.height - T - B);
}

function fmtY(v: number): string {
  return Math.abs(v) >= 100 ? v.toFixed(0) : v.toFixed(2);
}

function fmtX(v: number): string {
  if (!props.xIsTime) return Number.isInteger(v) ? String(v) : v.toFixed(1);
  const d = new Date(v);
  const hh = String(d.getHours()).padStart(2, '0');
  const mm = String(d.getMinutes()).padStart(2, '0');
  return `${d.getMonth() + 1}/${d.getDate()} ${hh}:${mm}`;
}

const yTicks = computed(() => {
  const s = scale.value;
  if (!s) return [];
  return Array.from({ length: 5 }, (_, i) => {
    const v = s.ymin + ((s.ymax - s.ymin) * i) / 4;
    return { v, y: sy(v), label: fmtY(v) };
  });
});

const xTicks = computed(() => {
  const s = scale.value;
  if (!s) return [];
  return Array.from({ length: 5 }, (_, k) => {
    const v = s.xmin + ((s.xmax - s.xmin) * k) / 4;
    return { v, x: sx(v), label: fmtX(v), anchor: k === 0 ? 'start' : k === 4 ? 'end' : 'middle' };
  });
});

const lines = computed(() =>
  props.series.map((s, idx) => {
    const color = COLORS[idx % COLORS.length];
    const pts = s.points.map((p) => `${sx(p.x).toFixed(1)},${sy(p.y).toFixed(1)}`);
    return {
      name: s.name,
      color,
      count: s.points.length,
      polyline: pts.join(' '),
      single: s.points.length === 1 ? { cx: sx(s.points[0].x), cy: sy(s.points[0].y) } : null,
    };
  }),
);
</script>

<template>
  <div class="multi-trend">
    <p v-if="!allPoints.length" class="muted" style="text-align: center; padding: 24px 0">暂无数据</p>
    <template v-else>
      <div class="trend-legend">
        <span v-for="ln in lines" :key="ln.name" class="trend-legend-item">
          <span class="trend-swatch" :style="{ background: ln.color }"></span>{{ ln.name }} ({{ ln.count }})
        </span>
      </div>
      <div style="overflow-x: auto">
        <svg :viewBox="`0 0 ${width} ${height}`" style="width: 100%; min-width: 640px; height: auto" role="img">
          <g v-for="t in yTicks" :key="`y${t.v}`">
            <line :x1="L" :x2="width - R" :y1="t.y" :y2="t.y" stroke="#eee" />
            <text :x="L - 6" :y="t.y + 4" text-anchor="end" font-size="11" fill="#888">{{ t.label }}</text>
          </g>
          <text
            v-for="t in xTicks"
            :key="`x${t.v}`"
            :x="t.x"
            :y="height - 12"
            :text-anchor="t.anchor"
            font-size="11"
            fill="#888"
          >{{ t.label }}</text>
          <line :x1="L" :x2="L" :y1="T" :y2="height - B" stroke="#ccc" />
          <line :x1="L" :x2="width - R" :y1="height - B" :y2="height - B" stroke="#ccc" />
          <template v-for="ln in lines" :key="ln.name">
            <circle v-if="ln.single" :cx="ln.single.cx" :cy="ln.single.cy" r="3" :fill="ln.color" />
            <polyline v-else-if="ln.count > 1" fill="none" :stroke="ln.color" stroke-width="1.6" :points="ln.polyline" />
          </template>
        </svg>
      </div>
    </template>
  </div>
</template>
