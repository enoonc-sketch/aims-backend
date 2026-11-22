<template>
  <div>
    <div class="toolbar">
      {{ t('ai.horizon') }}
      <el-radio-group v-model="horizon">
        <el-radio-button v-for="h in [6, 24, 72, 168]" :key="h" :value="h">{{ h < 24 ? h + 'h' : h / 24 + 'd' }}</el-radio-button>
      </el-radio-group>
      <el-button type="primary" :loading="busy" :disabled="!sel.deviceId || !sel.component" @click="run">{{ t('ai.runPredict') }}</el-button>
      <span v-if="res" class="sub">{{ t('ai.model') }}: {{ res.model_name }} · {{ t('ai.trendDir') }}: {{ res.trend ?? '—' }}</span>
    </div>
    <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
    <TrendChart v-loading="busy" :series="series" :height="420" :bands="bands" :empty-text="t('ai.predEmpty')" />
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { aiApi } from '@/api/ai'
import { measurementsApi } from '@/api/measurements'
import type { Prediction } from '@/api/types2'
import { useSelectionStore } from '@/stores/aiSelection'
import { useDeviceStore } from '@/stores/devices'
import TrendChart from '@/components/TrendChart.vue'
import type { Series } from '@/components/chart'

const { t } = useI18n()
const sel = useSelectionStore()
const devices = useDeviceStore()
const horizon = ref(24)
const busy = ref(false), error = ref('')
const res = ref<Prediction | null>(null)
const history = ref<Series['points']>([])
const bands = computed(() => {
  const c = devices.byId(sel.deviceId)?.components.find(x => x.component_name === sel.component)
  return c ? { low: c.low_limit, high: c.high_limit } : undefined
})
const series = computed<Series[]>(() => {
  if (!res.value) return []
  const pv = res.value.predicted_values
  const out: Series[] = [
    { label: t('ai.history'), points: history.value, color: '#8c8c8c' },
    { label: t('ai.forecast'), points: pv.map(p => ({ x: p.time, y: p.value })), color: '#1677ff', dashed: true },
  ]
  if (pv.some(p => p.upper != null)) {
    out.push({ label: t('ai.upper'), points: pv.map(p => ({ x: p.time, y: p.upper ?? null })), color: '#91caff', dashed: true })
    out.push({ label: t('ai.lower'), points: pv.map(p => ({ x: p.time, y: p.lower ?? null })), color: '#91caff', dashed: true })
  }
  return out
})
async function run() {
  busy.value = true; error.value = ''
  try {
    const [p, h] = await Promise.all([
      aiApi.predict({ device_id: sel.deviceId!, component_name: sel.component, horizon_hours: horizon.value }),
      measurementsApi.trend(sel.deviceId!, [sel.component], Math.max(24, horizon.value * 2), 2000).catch(() => []),
    ])
    res.value = p
    history.value = (h[0]?.points ?? []).map(x => ({ x: x.time, y: x.value }))
  } catch (e: any) { error.value = e.message } finally { busy.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.mb { margin-bottom: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 13px; }
</style>
