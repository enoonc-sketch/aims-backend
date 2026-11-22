<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('ext.sources')" name="sources">
      <el-alert type="info" :title="t('ext.tip')" :closable="false" class="mb" />
      <div class="toolbar"><el-button @click="loadSources">{{ t('common.refresh') }}</el-button><div class="grow" /><el-button type="primary" @click="openSource()">{{ t('ext.newSource') }}</el-button></div>
      <el-table v-cards v-loading="sLoading" :data="sources" border size="small">
        <el-table-column prop="name" :label="t('dev.name')" min-width="140" />
        <el-table-column prop="base_url" label="URL" min-width="200" show-overflow-tooltip />
        <el-table-column prop="username" :label="t('login.user')" width="120" />
        <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><el-tag size="small" :type="tagOf(row.status)">{{ row.status }}</el-tag></template></el-table-column>
        <el-table-column :label="t('ext.lastLogin')" width="160"><template #default="{ row }">{{ fmtTime(row.last_login_at) }}</template></el-table-column>
        <el-table-column prop="last_error" :label="t('ext.lastError')" min-width="160" show-overflow-tooltip />
        <el-table-column :label="t('common.actions')" width="200">
          <template #default="{ row }">
            <el-button link :loading="busy === 's' + row.id" @click="testLogin(row)">{{ t('ext.testLogin') }}</el-button>
            <el-button link type="primary" @click="openSource(row)">{{ t('common.edit') }}</el-button>
            <el-button link type="danger" @click="removeSource(row)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('ext.databases')" name="dbs" lazy>
      <div class="toolbar"><el-button @click="loadDbs">{{ t('common.refresh') }}</el-button><div class="grow" /><el-button type="primary" :disabled="!sources.length" @click="openDb()">{{ t('ext.newDb') }}</el-button></div>
      <el-table v-cards v-loading="dLoading" :data="dbs" border size="small">
        <el-table-column prop="name" :label="t('dev.name')" min-width="140" />
        <el-table-column :label="t('ext.source')" width="120"><template #default="{ row }">{{ sources.find(s => s.id === row.source_id)?.name ?? row.source_id }}</template></el-table-column>
        <el-table-column prop="data_format" :label="t('data.format')" width="80" />
        <el-table-column :label="t('ext.auto')" width="110"><template #default="{ row }">{{ row.auto_refresh_enabled ? t('ext.every', [row.refresh_interval_minutes]) : '—' }}</template></el-table-column>
        <el-table-column :label="t('dev.status')" width="90"><template #default="{ row }"><el-tag size="small" :type="tagOf(row.last_status)">{{ row.last_status }}</el-tag></template></el-table-column>
        <el-table-column :label="t('ext.lastSync')" width="160"><template #default="{ row }">{{ fmtTime(row.last_synced_at) }}</template></el-table-column>
        <el-table-column prop="last_rows_imported" :label="t('ext.rows')" width="80" align="right" />
        <el-table-column :label="t('common.actions')" width="240" fixed="right">
          <template #default="{ row }">
            <el-button link type="success" :loading="busy === 'd' + row.id" @click="refresh(row)">{{ t('ext.syncNow') }}</el-button>
            <el-button link @click="showLogs(row)">{{ t('ext.logs') }}</el-button>
            <el-button link type="primary" @click="openDb(row)">{{ t('common.edit') }}</el-button>
            <el-button link type="danger" @click="removeDb(row)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('ext.gaps')" name="gaps" lazy>
      <div class="toolbar">
        <DevicePicker v-model="gapDevice" />
        <el-checkbox v-model="gapOpenOnly">{{ t('ext.openOnly') }}</el-checkbox>
        <el-button @click="loadGaps">{{ t('common.refresh') }}</el-button>
      </div>
      <el-table v-cards v-loading="gLoading" :data="gaps" border size="small">
        <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? row.device_id }}</template></el-table-column>
        <el-table-column prop="component_name" :label="t('dev.component')" width="120" />
        <el-table-column :label="t('alarm.start')" width="160"><template #default="{ row }">{{ fmtTime(row.gap_start) }}</template></el-table-column>
        <el-table-column :label="t('alarm.end')" width="160"><template #default="{ row }">{{ fmtTime(row.gap_end) }}</template></el-table-column>
        <el-table-column :label="t('ext.minutes')" width="90" align="right"><template #default="{ row }">{{ fmtNum(row.gap_minutes, 0) }}</template></el-table-column>
        <el-table-column :label="t('alarm.severity')" width="90"><template #default="{ row }"><el-tag size="small" :type="row.severity === 'critical' ? 'danger' : 'warning'">{{ row.severity }}</el-tag></template></el-table-column>
        <el-table-column :label="t('dev.status')" width="90"><template #default="{ row }">{{ row.resolved ? '✓' : '—' }}</template></el-table-column>
        <el-table-column width="90"><template #default="{ row }"><el-button v-if="!row.resolved" link type="primary" @click="resolveGap(row)">{{ t('alarm.resolve') }}</el-button></template></el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('ext.coverage')" name="coverage" lazy>
      <div class="toolbar">
        <DevicePicker v-model="sel.deviceId" />
        <ComponentPicker v-model="sel.component" :device-id="sel.deviceId" auto-select />
        <el-select v-model="covHours" style="width: 110px"><el-option v-for="h in [24, 168, 720, 2160]" :key="h" :value="h" :label="h / 24 + 'd'" /></el-select>
        {{ t('ext.expected') }} <el-input-number v-model="covInterval" :min="1" style="width: 110px" /> min
        <el-button type="primary" :disabled="!sel.deviceId || !sel.component" :loading="covLoading" @click="loadCoverage">{{ t('ext.check') }}</el-button>
      </div>
      <template v-if="coverage">
        <el-card shadow="never" class="mb">
          <div class="sub">{{ t('ext.covLabel', [coverage.window_hours, coverage.expected_points, coverage.actual_points]) }}</div>
          <el-progress :percentage="Math.min(100, Math.round(coverage.coverage_pct ?? 0))" :status="(coverage.coverage_pct ?? 0) >= 95 ? 'success' : (coverage.coverage_pct ?? 0) >= 70 ? 'warning' : 'exception'" :stroke-width="14" class="mt" />
        </el-card>
        <el-descriptions :column="3" border size="small" class="mb">
          <el-descriptions-item v-for="(v, k) in flat(coverage)" :key="k" :label="String(k)">{{ v }}</el-descriptions-item>
        </el-descriptions>
        <el-descriptions v-if="labCov" :column="3" border size="small" :title="t('ext.labCov')">
          <el-descriptions-item v-for="(v, k) in flat(labCov)" :key="k" :label="String(k)">{{ v }}</el-descriptions-item>
        </el-descriptions>
      </template>
    </el-tab-pane>
  </el-tabs>

  <el-dialog v-model="srcOpen" :title="editingSrc ? t('common.edit') : t('ext.newSource')" width="560px">
    <el-form label-width="130px">
      <el-form-item v-for="f in srcFields" :key="f" :label="t('ext.f.' + f)" :required="!['login_success_selector', 'password'].includes(f) || (f === 'password' && !editingSrc)">
        <el-input v-model="sf[f]" :type="f === 'password' ? 'password' : 'text'" :show-password="f === 'password'" :placeholder="f === 'password' && editingSrc ? t('ext.pwKeep') : ''" />
      </el-form-item>
      <el-form-item :label="t('alarm.enabled')"><el-switch v-model="sfEnabled" /></el-form-item>
    </el-form>
    <template #footer><el-button @click="srcOpen = false">{{ t('common.cancel') }}</el-button><el-button type="primary" @click="saveSource">{{ t('common.save') }}</el-button></template>
  </el-dialog>

  <el-dialog v-model="dbOpen" :title="editingDb ? t('common.edit') : t('ext.newDb')" width="640px">
    <el-form label-width="150px">
      <el-form-item :label="t('ext.source')" required><el-select v-model="df.source_id" style="width: 100%"><el-option v-for="s in sources" :key="s.id" :value="s.id" :label="s.name" /></el-select></el-form-item>
      <el-form-item v-for="f in dbFields" :key="f" :label="t('ext.f.' + f)" :required="['name', 'list_url', 'download_selector'].includes(f)"><el-input v-model="(df as any)[f]" /></el-form-item>
      <el-form-item :label="t('data.format')"><el-radio-group v-model="df.data_format"><el-radio-button v-for="x in ['csv', 'xlsx', 'json']" :key="x" :value="x">{{ x }}</el-radio-button></el-radio-group></el-form-item>
      <el-form-item :label="t('ext.f.expected_interval_minutes')"><el-input-number v-model="df.expected_interval_minutes" :min="1" /></el-form-item>
      <el-form-item :label="t('ext.auto')"><el-switch v-model="df.auto_refresh_enabled" /> <el-input-number v-if="df.auto_refresh_enabled" v-model="df.refresh_interval_minutes" :min="5" class="ml" /> <span v-if="df.auto_refresh_enabled">min</span></el-form-item>
    </el-form>
    <template #footer><el-button @click="dbOpen = false">{{ t('common.cancel') }}</el-button><el-button type="primary" @click="saveDb">{{ t('common.save') }}</el-button></template>
  </el-dialog>

  <el-drawer v-model="logsOpen" :title="t('ext.logs')" size="50%">
    <el-table v-cards :data="logs" size="small" border>
      <el-table-column :label="alarmTime" width="160"><template #default="{ row }">{{ fmtTime(row.started_at) }}</template></el-table-column>
      <el-table-column prop="triggered_by" :label="t('ext.by')" width="90" />
      <el-table-column :label="t('dev.status')" width="80"><template #default="{ row }"><el-tag size="small" :type="tagOf(row.status)">{{ row.status }}</el-tag></template></el-table-column>
      <el-table-column :label="t('ext.rows')" width="110"><template #default="{ row }">{{ row.rows_imported }}/{{ row.rows_downloaded }}</template></el-table-column>
      <el-table-column prop="gaps_found" :label="t('ext.gaps')" width="70" />
      <el-table-column prop="error_message" :label="t('ext.lastError')" show-overflow-tooltip />
    </el-table>
  </el-drawer>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { extApi } from '@/api/external'
import { labApi } from '@/api/lab'
import type { ExtDatabase, ExtSource, ExtSyncLog, Gap } from '@/api/types3'
import { useDeviceStore } from '@/stores/devices'
import { useSelectionStore } from '@/stores/aiSelection'
import { fmtNum, fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'

const { t } = useI18n()
const alarmTime = computed(() => t('alarm.time'))
const devices = useDeviceStore()
const sel = useSelectionStore()
const tab = ref('sources')
const busy = ref('')
const tagOf = (s?: string) => (['ok', 'success', 'done'].includes(s ?? '') ? 'success' : ['error', 'failed', 'fail'].includes(s ?? '') ? 'danger' : 'info')
const flat = (o: Record<string, any>) => Object.fromEntries(Object.entries(o).filter(([, v]) => typeof v !== 'object' || v === null).map(([k, v]) => [k, typeof v === 'number' ? fmtNum(v, 2) : String(v)]))

// 数据源（密码只写不读：编辑时留空表示不改）
const sources = ref<ExtSource[]>([]), sLoading = ref(false)
async function loadSources() { sLoading.value = true; try { sources.value = await extApi.sources() } catch (e: any) { ElMessage.error(e.message) } finally { sLoading.value = false } }
onMounted(() => { devices.load(); loadSources() })
const srcFields = ['name', 'base_url', 'login_url', 'username', 'password', 'username_selector', 'password_selector', 'submit_selector', 'login_success_selector'] as const
const srcOpen = ref(false), editingSrc = ref<ExtSource | null>(null), sfEnabled = ref(true)
const sf = reactive<Record<string, string>>({})
function openSource(s?: ExtSource) {
  editingSrc.value = s ?? null
  srcFields.forEach(f => (sf[f] = s ? String((s as any)[f] ?? '') : ''))
  sf.password = ''
  sfEnabled.value = s?.is_enabled ?? true
  srcOpen.value = true
}
async function saveSource() {
  const body: Record<string, unknown> = { ...sf, is_enabled: sfEnabled.value, login_success_selector: sf.login_success_selector || null }
  if (editingSrc.value && !sf.password) delete body.password
  try {
    editingSrc.value ? await extApi.updateSource(editingSrc.value.id, body as any) : await extApi.createSource(body as any)
    ElMessage.success(t('common.saved')); srcOpen.value = false; loadSources()
  } catch (e: any) { ElMessage.error(e.message) }
}
async function removeSource(s: ExtSource) {
  await ElMessageBox.confirm(t('ext.confirmDelete', [s.name]), t('common.delete'), { type: 'warning' })
  try { await extApi.removeSource(s.id); loadSources() } catch (e: any) { ElMessage.error(e.message) }
}
async function testLogin(s: ExtSource) {
  busy.value = 's' + s.id
  try { const r = await extApi.testLogin(s.id); ElMessage.success(r.message ?? t('ext.loginOk')); loadSources() }
  catch (e: any) { ElMessage.error(e.message); loadSources() } finally { busy.value = '' }
}

// 数据库
const dbs = ref<ExtDatabase[]>([]), dLoading = ref(false)
async function loadDbs() { dLoading.value = true; try { dbs.value = await extApi.databases() } catch (e: any) { ElMessage.error(e.message) } finally { dLoading.value = false } }
watch(tab, v => { if (v === 'dbs') loadDbs(); if (v === 'gaps') loadGaps() })
const dbFields = ['name', 'list_url', 'download_selector', 'device_code_column', 'component_column', 'time_column', 'value_column', 'default_device_code', 'default_component_name'] as const
const dbOpen = ref(false), editingDb = ref<ExtDatabase | null>(null)
const blankDb = () => ({ source_id: sources.value[0]?.id ?? null, name: '', list_url: '', download_selector: '', device_code_column: '', component_column: '', time_column: '', value_column: '', default_device_code: '', default_component_name: '', data_format: 'csv', expected_interval_minutes: 60, auto_refresh_enabled: false, refresh_interval_minutes: 60, is_enabled: true })
const df = reactive<Record<string, any>>(blankDb())
function openDb(d?: ExtDatabase) { editingDb.value = d ?? null; Object.assign(df, blankDb(), d ?? {}); dbOpen.value = true }
async function saveDb() {
  const body = Object.fromEntries(Object.entries(df).map(([k, v]) => [k, v === '' ? null : v]))
  try {
    editingDb.value ? await extApi.updateDatabase(editingDb.value.id, body) : await extApi.createDatabase(body)
    ElMessage.success(t('common.saved')); dbOpen.value = false; loadDbs()
  } catch (e: any) { ElMessage.error(e.message) }
}
async function removeDb(d: ExtDatabase) {
  await ElMessageBox.confirm(t('ext.confirmDelete', [d.name]), t('common.delete'), { type: 'warning' })
  try { await extApi.removeDatabase(d.id); loadDbs() } catch (e: any) { ElMessage.error(e.message) }
}
async function refresh(d: ExtDatabase) {
  busy.value = 'd' + d.id
  try {
    const r = await extApi.refresh(d.id)
    r.status === 'failed' || r.error_message ? ElMessage.error(r.error_message ?? r.status) : ElMessage.success(t('ext.synced', [r.rows_imported, r.rows_downloaded, r.gaps_found]))
    loadDbs()
  } catch (e: any) { ElMessage.error(e.message) } finally { busy.value = '' }
}
const logsOpen = ref(false), logs = ref<ExtSyncLog[]>([])
async function showLogs(d: ExtDatabase) { logsOpen.value = true; try { logs.value = await extApi.logs(d.id) } catch (e: any) { ElMessage.error(e.message) } }

// 断档
const gaps = ref<Gap[]>([]), gLoading = ref(false), gapDevice = ref<number | null>(null), gapOpenOnly = ref(true)
async function loadGaps() {
  gLoading.value = true
  try { gaps.value = await extApi.gaps({ device_id: gapDevice.value ?? undefined, resolved: gapOpenOnly.value ? false : undefined }) } catch (e: any) { ElMessage.error(e.message) } finally { gLoading.value = false }
}
watch([gapDevice, gapOpenOnly], loadGaps)
async function resolveGap(g: Gap) { try { await extApi.resolveGap(g.id); loadGaps() } catch (e: any) { ElMessage.error(e.message) } }

// 覆盖率
const covHours = ref(168), covInterval = ref(60), coverage = ref<Record<string, any> | null>(null), covLoading = ref(false)
const labCov = ref<Record<string, any> | null>(null)
// 与旧版 extLoadCoverage 一致：数据覆盖率 + 化验样品能否配上在线数据
async function loadCoverage() {
  covLoading.value = true
  try {
    const [c, l] = await Promise.all([
      extApi.coverage(sel.deviceId!, sel.component, covHours.value, covInterval.value),
      labApi.dataCoverage(sel.deviceId!, sel.component).catch(() => null),
    ])
    coverage.value = c; labCov.value = l
  } catch (e: any) { ElMessage.error(e.message) } finally { covLoading.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.ml { margin-left: 8px; }
</style>
