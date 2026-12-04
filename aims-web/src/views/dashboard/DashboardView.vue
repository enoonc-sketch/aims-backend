<template>
  <div v-loading="loading">
    <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
    <el-row :gutter="16" class="mb">
      <el-col v-for="c in cards" :key="c.key" :xs="12" :sm="8" :lg="4">
        <StatCard :label="t('dash.' + c.key)" :value="stats?.[c.key]" :color="c.color" @click="c.to && router.push(c.to)" />
      </el-col>
    </el-row>
    <el-row :gutter="16">
      <el-col :lg="16" :span="24">
        <el-card :header="t('dash.health')">
          <TrendChart kind="category" type="bar" :height="320" :series="healthSeries" y-label="%" />
        </el-card>
      </el-col>
      <el-col :lg="8" :span="24">
        <el-card :header="t('dash.distribution')">
          <div v-for="s in distribution" :key="s.status" class="dist">
            <StatusTag :status="s.status" />
            <el-progress :percentage="s.pct" :stroke-width="10" :show-text="false" class="bar" />
            <span class="n">{{ s.n }}</span>
          </div>
          <el-empty v-if="!distribution.length" :image-size="60" />
        </el-card>
        <el-card :header="t('dash.lowest')" class="mt">
          <el-table v-cards :data="lowest" size="small" @row-click="(r: any) => router.push({ path: '/devices', query: { q: r.device_code } })">
            <el-table-column prop="device_code" :label="t('dev.code')" />
            <el-table-column :label="t('dev.health')" width="90">
              <template #default="{ row }"><b :style="{ color: healthColor(row.health_score) }">{{ row.health_score.toFixed(0) }}</b></template>
            </el-table-column>
            <el-table-column :label="t('dev.status')" width="100">
              <template #default="{ row }"><StatusTag :status="row.status" /></template>
            </el-table-column>
          </el-table>
        </el-card>
      </el-col>
    </el-row>
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { dashboardApi } from '@/api/dashboard'
import type { DashboardStats, DeviceHealthPoint } from '@/api/types'
import { useAppStore } from '@/stores/app'
import StatCard from '@/components/StatCard.vue'
import StatusTag from '@/components/StatusTag.vue'
import TrendChart from '@/components/TrendChart.vue'

const { t } = useI18n()
const router = useRouter()
const stats = ref<DashboardStats>()
const health = ref<DeviceHealthPoint[]>([])
const loading = ref(false)
const error = ref('')

const cards: { key: keyof DashboardStats; color?: string; to?: string }[] = [
  { key: 'total_devices', to: '/devices' },
  { key: 'online_devices', color: '#52c41a', to: '/devices?status=online' },
  { key: 'warning_devices', color: '#fa8c16', to: '/devices?status=warning' },
  { key: 'fault_devices', color: '#f5222d', to: '/devices?status=fault' },
  { key: 'alarms_today', color: '#eb2f96', to: '/alarms' },
  { key: 'open_work_orders', color: '#1677ff', to: '/maintenance' },
]
const healthColor = (v: number) => (v >= 80 ? '#52c41a' : v >= 60 ? '#fa8c16' : '#f5222d')
const healthSeries = computed(() => [{
  label: t('dev.health'),
  points: [...health.value].sort((a, b) => a.health_score - b.health_score).slice(0, 40).map(h => ({ x: h.device_code, y: h.health_score })),
}])
const distribution = computed(() => {
  const m = new Map<string, number>()
  health.value.forEach(h => m.set(h.status, (m.get(h.status) ?? 0) + 1))
  const total = health.value.length || 1
  return [...m].map(([status, n]) => ({ status, n, pct: Math.round((n / total) * 100) })).sort((a, b) => b.n - a.n)
})
const lowest = computed(() => [...health.value].sort((a, b) => a.health_score - b.health_score).slice(0, 8))

async function load() {
  loading.value = true
  error.value = ''
  try {
    ;[stats.value, health.value] = await Promise.all([dashboardApi.stats(), dashboardApi.health()])
  } catch (e: any) {
    error.value = e.message
  } finally {
    loading.value = false
  }
}
let timer: ReturnType<typeof setInterval>
const app = useAppStore()
onMounted(() => { load(); timer = setInterval(load, app.refreshInterval * 1000) })
onBeforeUnmount(() => clearInterval(timer))
</script>

<style scoped>
.mb { margin-bottom: 16px; }
.mt { margin-top: 16px; }
.dist { display: flex; align-items: center; gap: 10px; margin: 10px 0; }
.bar { flex: 1; }
.n { width: 36px; text-align: right; font-variant-numeric: tabular-nums; }
</style>
