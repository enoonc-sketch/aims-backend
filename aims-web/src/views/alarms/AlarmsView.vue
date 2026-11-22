<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('alarm.list')" name="list">
      <div class="toolbar">
        <DevicePicker v-model="deviceId" />
        <el-select v-model="status" clearable :placeholder="t('dev.status')" style="width: 130px">
          <el-option v-for="s in ['active', 'acknowledged', 'resolved']" :key="s" :value="s" :label="t('alarm.st.' + s)" />
        </el-select>
        <el-select v-model="severity" clearable :placeholder="t('alarm.severity')" style="width: 130px">
          <el-option v-for="s in ['critical', 'warning', 'normal']" :key="s" :value="s" :label="t('alarm.sev.' + s)" />
        </el-select>
        <el-button @click="load">{{ t('common.refresh') }}</el-button>
        <el-switch v-model="auto" :active-text="t('alarm.auto')" />
        <div class="grow" />
        <el-button v-if="auth.can.ack()" :disabled="!selectedActive.length" @click="ackSelected">{{ t('alarm.ackN', [selectedActive.length]) }}</el-button>
      </div>
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <el-table v-cards v-loading="loading" :data="rows" border stripe height="calc(100vh - 230px)" row-key="id" @selection-change="(s: Alarm[]) => selected = s">
        <el-table-column type="selection" width="40" :selectable="(r: Alarm) => r.status === 'active'" />
        <el-table-column :label="t('alarm.time')" width="165"><template #default="{ row }">{{ fmtTime(row.triggered_at) }}</template></el-table-column>
        <el-table-column :label="t('alarm.severity')" width="90">
          <template #default="{ row }"><el-tag :type="sevType(row.severity)" size="small" effect="dark">{{ t('alarm.sev.' + row.severity, row.severity) }}</el-tag></template>
        </el-table-column>
        <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? row.device_id }}</template></el-table-column>
        <el-table-column prop="component_name" :label="t('dev.component')" width="110" />
        <el-table-column prop="message" :label="t('alarm.message')" min-width="220" show-overflow-tooltip />
        <el-table-column :label="t('alarm.value')" width="90" align="right"><template #default="{ row }">{{ fmtNum(row.value, 3) }}</template></el-table-column>
        <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><el-tag size="small" :type="stType(row.status)">{{ t('alarm.st.' + row.status, row.status) }}</el-tag></template></el-table-column>
        <el-table-column :label="t('common.actions')" width="250" fixed="right">
          <template #default="{ row }">
            <el-button v-if="row.status === 'active' && auth.can.ack()" link type="primary" @click="ack(row)">{{ t('alarm.ack') }}</el-button>
            <el-button v-if="row.status !== 'resolved' && auth.can.resolve()" link type="success" @click="resolve(row)">{{ t('alarm.resolve') }}</el-button>
            <el-button link @click="openChain(row)">{{ t('alarm.chain') }}</el-button>
            <el-button link type="warning" @click="router.push({ path: '/ai', query: { tab: 'diagnose', device: row.device_id, component: row.component_name ?? undefined, alarm: row.id } })">{{ t('alarm.diagnose') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('alarm.stats')" name="stats" lazy>
      <el-row :gutter="16">
        <el-col :lg="16" :span="24"><el-card :header="t('alarm.hourly')"><TrendChart :series="hourlySeries" type="bar" kind="category" :height="300" /></el-card></el-col>
        <el-col :lg="8" :span="24">
          <el-card :header="t('alarm.top')">
            <el-table v-cards :data="stats?.top_components ?? []" size="small">
              <el-table-column :label="t('dev.code')"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? row.device_id }}</template></el-table-column>
              <el-table-column prop="component_name" :label="t('dev.component')" />
              <el-table-column prop="count" :label="t('alarm.count')" width="70" align="right" />
            </el-table>
          </el-card>
        </el-col>
      </el-row>
    </el-tab-pane>

    <el-tab-pane :label="t('alarm.rules')" name="rules" lazy>
      <AlarmRulesPanel />
    </el-tab-pane>
    <el-tab-pane :label="t('alarm.windows')" name="windows" lazy>
      <MaintWindowsPanel />
    </el-tab-pane>
  </el-tabs>

  <el-drawer v-model="chainOpen" :title="t('alarm.chain') + ' #' + (chainAlarm?.id ?? '')" size="50%">
    <div v-loading="chainLoading">
      <el-alert v-if="chainErr" type="error" :title="chainErr" :closable="false" />
      <template v-if="chain">
        <!-- break_points 是后端写好的中文说明（chain_trace.py），原样展示 -->
        <el-alert v-if="chain.break_points?.length" type="warning" :closable="false" show-icon class="mb" :title="t('alarm.breaksN', [chain.break_points.length])">
          <ul class="bp"><li v-for="(b, i) in chain.break_points" :key="i">{{ b }}</li></ul>
        </el-alert>
        <el-alert v-else type="success" :title="t('alarm.noBreak')" :closable="false" show-icon class="mb" />
        <el-steps direction="vertical" :space="56">
          <el-step v-for="(ok, k) in chainStages" :key="k" :title="t('alarm.stage.' + k, String(k))" :status="ok ? 'success' : 'error'" />
        </el-steps>
        <el-collapse>
          <el-collapse-item :title="t('alarm.rawChain')"><pre class="raw">{{ JSON.stringify(chain, null, 2) }}</pre></el-collapse-item>
        </el-collapse>
      </template>
    </div>
  </el-drawer>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { alarmsApi } from '@/api/alarms'
import type { Alarm, AlarmChain, AlarmStats } from '@/api/types2'
import { useDeviceStore } from '@/stores/devices'
import { useAuthStore } from '@/stores/auth'
import { fmtNum, fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import TrendChart from '@/components/TrendChart.vue'
import AlarmRulesPanel from './AlarmRulesPanel.vue'
import MaintWindowsPanel from './MaintWindowsPanel.vue'

const { t } = useI18n()
const route = useRoute()
const router = useRouter()
const devices = useDeviceStore()
const auth = useAuthStore()
const tab = ref((route.query.tab as string) || 'list')
const deviceId = ref<number | null>(Number(route.query.device) || null)
const status = ref((route.query.status as string) || 'active')
const severity = ref('')
const rows = ref<Alarm[]>([])
const loading = ref(false), error = ref('')
const selected = ref<Alarm[]>([])
const selectedActive = computed(() => selected.value.filter(a => a.status === 'active'))
const sevType = (s: string) => (s === 'critical' ? 'danger' : s === 'warning' ? 'warning' : 'info')
const stType = (s: string) => (s === 'active' ? 'danger' : s === 'acknowledged' ? 'warning' : 'success')

async function load() {
  loading.value = true; error.value = ''
  try { rows.value = await alarmsApi.list({ device_id: deviceId.value ?? undefined, status: status.value || undefined, severity: severity.value || undefined }) }
  catch (e: any) { error.value = e.message } finally { loading.value = false }
}
watch([deviceId, status, severity], load)
const auto = ref(true)
let timer: ReturnType<typeof setInterval>
onMounted(() => { devices.load(); load(); timer = setInterval(() => auto.value && tab.value === 'list' && load(), 15000) })
onBeforeUnmount(() => clearInterval(timer))

async function ack(a: Alarm) {
  try { await alarmsApi.ack(a.id); ElMessage.success(t('alarm.acked')); load() } catch (e: any) { ElMessage.error(e.message) }
}
async function ackSelected() {
  const ids = selectedActive.value.map(a => a.id)
  const res = await Promise.allSettled(ids.map(id => alarmsApi.ack(id)))
  const fail = res.filter(r => r.status === 'rejected').length
  fail ? ElMessage.warning(t('alarm.ackPartial', [ids.length - fail, fail])) : ElMessage.success(t('alarm.acked'))
  load()
}
async function resolve(a: Alarm) {
  const { value } = await ElMessageBox.prompt(t('alarm.resolutionPrompt'), t('alarm.resolve'), { inputType: 'textarea', inputPlaceholder: t('alarm.resolutionPh') })
  try { await alarmsApi.resolve(a.id, value || undefined); ElMessage.success(t('alarm.resolved')); load() } catch (e: any) { ElMessage.error(e.message) }
}

// 统计
const stats = ref<AlarmStats | null>(null)
const hourlySeries = computed(() => [{ label: t('alarm.count'), points: (stats.value?.hourly ?? []).map(h => ({ x: h.hour.slice(5, 16).replace('T', ' '), y: h.count })) }])
watch(tab, async v => { if (v === 'stats') { try { stats.value = await alarmsApi.stats(10) } catch (e: any) { ElMessage.error(e.message) } } }, { immediate: true })

// 全链路
const chainOpen = ref(false), chainAlarm = ref<Alarm | null>(null), chain = ref<AlarmChain | null>(null)
const chainLoading = ref(false), chainErr = ref('')
const chainStages = computed(() => {
  const s = (chain.value?.stages ?? {}) as Record<string, unknown>
  return Object.fromEntries(Object.entries(s).map(([k, v]) => [k, !!v]))
})
async function openChain(a: Alarm) {
  chainAlarm.value = a; chain.value = null; chainOpen.value = true; chainLoading.value = true; chainErr.value = ''
  try { chain.value = await alarmsApi.chain(a.id) } catch (e: any) { chainErr.value = e.message } finally { chainLoading.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.bp { margin: 4px 0 0; padding-left: 18px; }
.raw { font-size: 12px; max-height: 400px; overflow: auto; background: var(--el-fill-color-light); padding: 8px; }
</style>
