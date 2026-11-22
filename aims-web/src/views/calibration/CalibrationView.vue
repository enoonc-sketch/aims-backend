<template>
  <div>
    <div class="toolbar">
      <DevicePicker v-model="deviceId" />
      <el-select v-model="component" clearable :placeholder="t('calib.allComponents')" style="width: 180px" :disabled="!deviceId">
        <el-option v-for="c in components" :key="c" :value="c" />
      </el-select>
      <el-button @click="reloadAll">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <el-button v-can="'calibrate'" type="primary" :disabled="!deviceId" data-testid="cal-new" @click="openForm()">{{ t('calib.new') }}</el-button>
    </div>

    <el-row :gutter="16">
      <el-col :lg="9" :span="24">
        <el-card>
          <template #header>
            <div class="hdr">{{ t('calib.due') }}
              <el-select v-model="dueDays" size="small" style="width: 100px" @change="loadDue">
                <el-option v-for="d in [7, 14, 30, 90]" :key="d" :value="d" :label="t('calib.days', [d])" />
              </el-select>
            </div>
          </template>
          <el-table v-cards v-loading="dueLoading" :data="due" size="small" max-height="300" highlight-current-row @row-click="(r: CalibrationDue) => deviceId = r.device_id">
            <el-table-column prop="device_code" :label="t('dev.code')" />
            <el-table-column prop="next_due" :label="t('calib.nextDue')" width="110" />
            <el-table-column :label="t('calib.left')" width="90">
              <template #default="{ row }">
                <el-tag :type="row.overdue ? 'danger' : row.days_left <= 3 ? 'warning' : 'info'" size="small">
                  {{ row.overdue ? t('calib.overdue', [-row.days_left]) : t('calib.days', [row.days_left]) }}
                </el-tag>
              </template>
            </el-table-column>
          </el-table>
          <el-alert v-if="dueErr" type="error" :title="dueErr" :closable="false" />
        </el-card>
      </el-col>
      <el-col :lg="15" :span="24">
        <el-card>
          <template #header>
            <div class="hdr">{{ t('calib.trend') }}
              <span v-if="trend && trend.slope_per_day != null" class="slope">
                {{ t('calib.slope') }}: <b>{{ trend.slope_per_day.toExponential(2) }}</b>/{{ t('calib.day') }}
                <el-tag size="small" :type="trend.direction === 'stable' ? 'success' : 'warning'">{{ t('calib.dir.' + trend.direction) }}</el-tag>
              </span>
              <span v-else-if="trend" class="slope">{{ t('calib.slopeNA') }}</span>
            </div>
          </template>
          <TrendChart :series="trendSeries" :height="260" :empty-text="deviceId ? undefined : t('calib.pickDevice')" />
        </el-card>
      </el-col>
    </el-row>

    <el-card class="mt" :header="t('calib.records')">
      <div class="toolbar">
        <el-select v-model="resultFilter" clearable :placeholder="t('calib.result')" style="width: 140px" @change="loadList">
          <el-option v-for="r in results" :key="r" :value="r" :label="t('calib.res.' + r)" />
        </el-select>
      </div>
      <el-alert v-if="listErr" type="error" :title="listErr" show-icon class="mb" />
      <el-table v-cards v-loading="listLoading" :data="records" border stripe size="small">
        <el-table-column :label="t('calib.time')" width="160">
          <template #default="{ row }">{{ fmtTime(row.calibrated_at) }}</template>
        </el-table-column>
        <el-table-column v-if="!deviceId" :label="t('dev.code')" width="120">
          <template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? row.device_id }}</template>
        </el-table-column>
        <el-table-column prop="component_name" :label="t('dev.component')" width="110" />
        <el-table-column prop="calibration_gas" :label="t('calib.gas')" min-width="110" />
        <el-table-column :label="t('calib.gasBatch')" min-width="140">
          <template #default="{ row }">{{ row.gas_batch ?? '—' }}<span v-if="row.gas_concentration != null" class="sub"> @ {{ row.gas_concentration }}</span></template>
        </el-table-column>
        <el-table-column :label="t('calib.deviation')" width="150">
          <template #default="{ row }">
            <span v-if="row.deviation_before != null || row.deviation_after != null">{{ num(row.deviation_before) }} → <b>{{ num(row.deviation_after) }}</b></span>
            <span v-else>{{ num(row.deviation) }}</span>
          </template>
        </el-table-column>
        <el-table-column :label="t('calib.result')" width="100">
          <template #default="{ row }"><StatusTag v-if="row.result" :status="row.result" /></template>
        </el-table-column>
        <el-table-column prop="operator" :label="t('calib.operator')" width="100" />
        <el-table-column prop="notes" :label="t('calib.notes')" min-width="140" show-overflow-tooltip />
        <el-table-column v-if="auth.can.calibrate()" :label="t('common.actions')" width="120" fixed="right">
          <template #default="{ row }">
            <el-button link type="primary" @click="openForm(row)">{{ t('common.edit') }}</el-button>
            <el-button link type="danger" @click="remove(row)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <CalibrationFormDialog v-model="formOpen" :device-id="deviceId" :components="components" :record="editing" @saved="reloadAll" />
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { calibrationApi } from '@/api/calibration'
import type { CalibrationDue, CalibrationRecord, CalibrationTrend } from '@/api/types'
import { useDeviceStore } from '@/stores/devices'
import { useAuthStore } from '@/stores/auth'
import DevicePicker from '@/components/DevicePicker.vue'
import StatusTag from '@/components/StatusTag.vue'
import TrendChart from '@/components/TrendChart.vue'
import CalibrationFormDialog from './CalibrationFormDialog.vue'

const { t, locale } = useI18n()
const route = useRoute()
const router = useRouter()
const devices = useDeviceStore()
const auth = useAuthStore()
const results = ['pass', 'adjusted', 'fail']

const deviceId = ref<number | null>(Number(route.query.device) || null)
const component = ref<string>('')
const components = computed(() => devices.byId(deviceId.value)?.components.map(c => c.component_name) ?? [])
watch(deviceId, v => {
  component.value = ''
  router.replace({ query: { ...route.query, device: v ?? undefined } })
})

const num = (v?: number | null) => (v == null ? '—' : Number(v).toFixed(3))
const fmtTime = (s?: string | null) => (s ? new Date(s).toLocaleString(locale.value === 'zh' ? 'zh-CN' : 'en-US', { hour12: false }) : '—')

// 到期
const dueDays = ref(7)
const due = ref<CalibrationDue[]>([])
const dueLoading = ref(false)
const dueErr = ref('')
async function loadDue() {
  dueLoading.value = true; dueErr.value = ''
  try { due.value = await calibrationApi.due(dueDays.value) } catch (e: any) { dueErr.value = e.message } finally { dueLoading.value = false }
}

// 趋势
const trend = ref<CalibrationTrend | null>(null)
const trendSeries = computed(() => trend.value ? [{
  label: t('calib.deviation'),
  points: trend.value.points.filter(p => p.calibrated_at && p.deviation != null).map(p => ({ x: p.calibrated_at!, y: p.deviation! })),
}] : [])
async function loadTrend() {
  if (!deviceId.value) { trend.value = null; return }
  try { trend.value = await calibrationApi.trend(deviceId.value, component.value || undefined) } catch { trend.value = null }
}

// 记录
const records = ref<CalibrationRecord[]>([])
const listLoading = ref(false)
const listErr = ref('')
const resultFilter = ref('')
async function loadList() {
  listLoading.value = true; listErr.value = ''
  try {
    records.value = await calibrationApi.list({
      device_id: deviceId.value ?? undefined, component_name: component.value || undefined, result: resultFilter.value || undefined,
    })
  } catch (e: any) { listErr.value = e.message } finally { listLoading.value = false }
}

function reloadAll() { loadDue(); loadTrend(); loadList() }
watch([deviceId, component], () => { loadTrend(); loadList() })
onMounted(() => { devices.load(); reloadAll() })

const formOpen = ref(false)
const editing = ref<CalibrationRecord | null>(null)
function openForm(r?: CalibrationRecord) {
  if (r) deviceId.value = r.device_id
  editing.value = r ?? null
  formOpen.value = true
}
async function remove(r: CalibrationRecord) {
  await ElMessageBox.confirm(t('calib.confirmDelete'), t('common.delete'), { type: 'warning' })
  try { await calibrationApi.remove(r.id); ElMessage.success(t('common.deleted')); reloadAll() } catch (e: any) { ElMessage.error(e.message) }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mt { margin-top: 16px; }
.mb { margin-bottom: 12px; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.slope { font-size: 13px; font-weight: normal; display: flex; gap: 6px; align-items: center; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
</style>
