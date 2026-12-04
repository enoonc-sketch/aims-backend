<template>
  <div>
    <div class="toolbar">
      <el-input v-model="q" :placeholder="t('dev.search')" clearable style="width: 240px" data-testid="dev-search" @keyup.enter="load" @clear="load" />
      <el-select v-model="status" :placeholder="t('dev.status')" clearable style="width: 140px" @change="load">
        <el-option v-for="s in statuses" :key="s" :value="s" :label="t('status.' + s)" />
      </el-select>
      <el-button @click="load">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <el-button @click="exportCsv">{{ t('common.export') }}</el-button>
      <el-button v-can="['admin', 'maintainer']" data-testid="dev-import" @click="importOpen = true">{{ t('dev.import') }}</el-button>
      <el-button v-can="['admin', 'maintainer']" type="primary" data-testid="dev-add" @click="openForm()">{{ t('dev.add') }}</el-button>
    </div>

    <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
    <el-table v-cards v-loading="loading" :data="rows" stripe border height="calc(100vh - 220px)" row-key="id"
      :default-sort="{ prop: 'device_code', order: 'ascending' }">
      <el-table-column type="expand">
        <template #default="{ row }">
          <el-table v-cards :data="row.components" size="small" class="inner">
            <el-table-column prop="component_name" :label="t('dev.component')" />
            <el-table-column prop="unit" :label="t('dev.unit')" width="90" />
            <el-table-column :label="t('dev.range')" width="160">
              <template #default="{ row: c }">{{ c.low_limit ?? '—' }} ~ {{ c.high_limit ?? '—' }}</template>
            </el-table-column>
            <el-table-column prop="tag_address" :label="t('dev.tag')" />
          </el-table>
          <el-button link type="primary" @click="openTrend(row)">{{ t('dev.trend') }} →</el-button>
        </template>
      </el-table-column>
      <el-table-column prop="device_code" :label="t('dev.code')" sortable width="150" />
      <el-table-column prop="name" :label="t('dev.name')" sortable min-width="160" />
      <el-table-column prop="protocol" :label="t('dev.protocol')" width="130" />
      <el-table-column prop="ip_address" :label="t('dev.ip')" width="140" />
      <el-table-column prop="location" :label="t('dev.location')" min-width="120" />
      <el-table-column :label="t('dev.status')" width="110" sortable :sort-by="'status'">
        <template #default="{ row }"><StatusTag :status="row.status" /></template>
      </el-table-column>
      <el-table-column :label="t('dev.health')" prop="health_score" sortable width="140">
        <template #default="{ row }">
          <el-progress :percentage="Math.round(row.health_score)" :color="healthColor" :stroke-width="8" />
        </template>
      </el-table-column>
      <el-table-column :label="t('common.actions')" width="230" fixed="right">
        <template #default="{ row }">
          <el-button link :loading="testing === row.id" :disabled="!row.ip_address" @click="testConn(row)">{{ t('dev.test') }}</el-button>
          <el-button v-can="['admin', 'maintainer']" link type="primary" @click="openForm(row)">{{ t('common.edit') }}</el-button>
          <el-button v-can="'deleteData'" link type="danger" @click="remove(row)">{{ t('common.delete') }}</el-button>
        </template>
      </el-table-column>
    </el-table>
    <div class="foot">{{ t('common.total', [rows.length]) }}</div>

    <DeviceFormDialog v-model="formOpen" :device="editing" @saved="onSaved" />

    <el-dialog v-model="importOpen" :title="t('dev.import')" width="640px">
      <el-tabs>
        <el-tab-pane :label="t('dev.importDevices')">
          <FileImport :upload="devicesApi.importFile" :template-path="devicesApi.templateUrl" template-name="devices_template.xlsx" @done="onImported" />
        </el-tab-pane>
        <el-tab-pane :label="t('dev.importTags')">
          <FileImport :upload="devicesApi.importTags" :template-path="devicesApi.tagTemplateUrl" template-name="tags_template.xlsx" @done="onImported" />
        </el-tab-pane>
      </el-tabs>
    </el-dialog>

    <el-drawer v-model="trendOpen" :title="trendDevice ? trendDevice.device_code + ' · ' + trendDevice.name : ''" size="60%">
      <div class="toolbar">
        <el-select v-model="trendComps" multiple collapse-tags :placeholder="t('dev.component')" style="width: 280px" @change="loadTrend">
          <el-option v-for="c in trendDevice?.components ?? []" :key="c.id" :value="c.component_name" :label="c.component_name + (c.unit ? ' (' + c.unit + ')' : '')" />
        </el-select>
        <el-radio-group v-model="trendHours" @change="loadTrend">
          <el-radio-button :value="1">1h</el-radio-button>
          <el-radio-button :value="24">24h</el-radio-button>
          <el-radio-button :value="168">7d</el-radio-button>
        </el-radio-group>
      </div>
      <el-alert v-if="trendErr" type="error" :title="trendErr" show-icon class="mb" />
      <TrendChart v-loading="trendLoading" :series="trendSeries" :height="380" :bands="trendBands" />
    </el-drawer>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { useRoute } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { devicesApi } from '@/api/devices'
import { measurementsApi } from '@/api/measurements'
import { saveBlob, toCsv } from '@/api/download'
import type { Device } from '@/api/types'
import { useDeviceStore } from '@/stores/devices'
import StatusTag from '@/components/StatusTag.vue'
import FileImport from '@/components/FileImport.vue'
import TrendChart from '@/components/TrendChart.vue'
import type { Series } from '@/components/chart'
import DeviceFormDialog from './DeviceFormDialog.vue'

const { t } = useI18n()
const route = useRoute()
const store = useDeviceStore()
const statuses = ['online', 'offline', 'warning', 'fault', 'calibrating', 'maintenance']
const q = ref((route.query.q as string) || '')
const status = ref((route.query.status as string) || '')
const rows = ref<Device[]>([])
const loading = ref(false)
const error = ref('')
const healthColor = [{ color: '#f5222d', percentage: 60 }, { color: '#fa8c16', percentage: 80 }, { color: '#52c41a', percentage: 100 }]

async function load() {
  loading.value = true
  error.value = ''
  try {
    rows.value = await devicesApi.list({ q: q.value || undefined, status: status.value || undefined })
  } catch (e: any) {
    error.value = e.message
  } finally {
    loading.value = false
  }
}
onMounted(async () => {
  await load()
  const focus = Number(route.query.device) // 旧版 aimsFocusDevice 深链接
  if (focus) { const d = rows.value.find(r => r.id === focus); if (d) openTrend(d) }
})

// 新增 / 编辑
const formOpen = ref(false)
const editing = ref<Device | null>(null)
function openForm(d?: Device) { editing.value = d ?? null; formOpen.value = true }
function onSaved() { load(); store.load(true) }
function onImported() { load(); store.load(true) }
const importOpen = ref(false)

async function remove(d: Device) {
  await ElMessageBox.confirm(t('dev.confirmDelete', [d.device_code]), t('common.delete'), { type: 'warning' })
  try { await devicesApi.remove(d.id); ElMessage.success(t('common.deleted')); onSaved() }
  catch (e: any) { ElMessage.error(e.message) }
}

const testing = ref<number | null>(null)
async function testConn(d: Device) {
  testing.value = d.id
  try {
    const r = await devicesApi.testConnection(d.id)
    r.success ? ElMessage.success(`${r.message}${r.latency_ms != null ? ` (${r.latency_ms.toFixed(0)} ms)` : ''}`) : ElMessage.error(r.message + (r.detail ? ': ' + r.detail : ''))
    load()
  } catch (e: any) {
    ElMessage.error(e.message)
  } finally {
    testing.value = null
  }
}

function exportCsv() {
  const cols = [
    { key: 'device_code', label: t('dev.code') }, { key: 'name', label: t('dev.name') }, { key: 'protocol', label: t('dev.protocol') },
    { key: 'ip_address', label: t('dev.ip') }, { key: 'location', label: t('dev.location') }, { key: 'status', label: t('dev.status') },
    { key: 'health_score', label: t('dev.health') },
  ]
  saveBlob(toCsv(rows.value as any, cols), `devices_${new Date().toISOString().slice(0, 10)}.csv`)
}

// 趋势抽屉（对应旧版 dmOpenTrend）
const trendOpen = ref(false)
const trendDevice = ref<Device | null>(null)
const trendComps = ref<string[]>([])
const trendHours = ref(24)
const trendSeries = ref<Series[]>([])
const trendLoading = ref(false)
const trendErr = ref('')
const trendBands = computed(() => {
  if (trendComps.value.length !== 1) return undefined
  const c = trendDevice.value?.components.find(x => x.component_name === trendComps.value[0])
  return c ? { low: c.low_limit, high: c.high_limit } : undefined
})
function openTrend(d: Device) {
  trendDevice.value = d
  const major = d.components.filter(c => c.is_major).map(c => c.component_name)
  trendComps.value = (major.length ? major : d.components.map(c => c.component_name)).slice(0, 3)
  trendOpen.value = true
  loadTrend()
}
async function loadTrend() {
  if (!trendDevice.value || !trendComps.value.length) { trendSeries.value = []; return }
  trendLoading.value = true
  trendErr.value = ''
  try {
    const s = await measurementsApi.trend(trendDevice.value.id, trendComps.value, trendHours.value)
    trendSeries.value = s.map(x => ({ label: x.component_name, points: x.points.map(p => ({ x: p.time, y: p.value })) }))
  } catch (e: any) {
    trendErr.value = e.message
    trendSeries.value = []
  } finally {
    trendLoading.value = false
  }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.foot { margin-top: 8px; color: var(--el-text-color-secondary); font-size: 13px; }
.inner { margin: 0 0 8px 48px; width: calc(100% - 48px); }
</style>
