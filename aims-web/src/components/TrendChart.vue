<template>
  <div class="wrap" :style="{ height: height + 'px' }">
    <canvas ref="el" />
    <el-empty v-if="!hasData" class="empty" :image-size="60" :description="emptyText ?? t('chart.noData')" />
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, shallowRef, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { Chart, registerables, type ChartConfiguration } from 'chart.js'
import 'chartjs-adapter-date-fns'
import type { Series } from './chart'

Chart.register(...registerables)

const props = withDefaults(defineProps<{
  series: Series[]
  kind?: 'time' | 'category'
  type?: 'line' | 'bar'
  height?: number
  yLabel?: string
  bands?: { low?: number | null; high?: number | null }
  emptyText?: string
}>(), { kind: 'time', type: 'line', height: 280 })

const { t } = useI18n()
const el = ref<HTMLCanvasElement>()
const chart = shallowRef<Chart>()
const palette = ['#1677ff', '#52c41a', '#fa8c16', '#eb2f96', '#722ed1', '#13c2c2', '#f5222d']
const hasData = computed(() => props.series.some(s => s.points.length))

function config(): ChartConfiguration {
  const datasets: any[] = props.series.map((s, i) => ({
    label: s.label,
    data: s.points,
    borderColor: s.color ?? palette[i % palette.length],
    backgroundColor: (s.color ?? palette[i % palette.length]) + (props.type === 'bar' ? 'cc' : '22'),
    borderDash: s.dashed ? [6, 4] : undefined,
    pointRadius: s.points.length > 200 ? 0 : 2,
    tension: 0.2,
    spanGaps: true,
  }))
  const xs = props.series[0]?.points.map(p => p.x) ?? []
  for (const [k, v] of [['low', props.bands?.low], ['high', props.bands?.high]] as const) {
    if (v != null && xs.length) {
      datasets.push({ label: t('chart.' + k), data: xs.map(x => ({ x, y: v })), borderColor: '#f5222d88', borderDash: [4, 4], pointRadius: 0, fill: false })
    }
  }
  return {
    type: props.type,
    data: { datasets },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      animation: false,
      parsing: { xAxisKey: 'x', yAxisKey: 'y' },
      interaction: { mode: 'nearest', intersect: false },
      plugins: { legend: { display: datasets.length > 1 }, decimation: { enabled: true, algorithm: 'lttb' } as any },
      scales: {
        x: props.kind === 'time' ? { type: 'time' } : { type: 'category' },
        y: { title: { display: !!props.yLabel, text: props.yLabel }, beginAtZero: props.type === 'bar' },
      },
    },
  } as ChartConfiguration
}
function render() {
  if (!el.value) return
  chart.value?.destroy()
  chart.value = new Chart(el.value, config())
}
onMounted(render)
watch(() => [props.series, props.bands, props.type], render, { deep: true })
onBeforeUnmount(() => chart.value?.destroy())
</script>

<style scoped>
.wrap { position: relative; width: 100%; }
.empty { position: absolute; inset: 0; background: var(--el-bg-color); }
</style>
