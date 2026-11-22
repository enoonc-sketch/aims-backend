<template>
  <div>
    <div class="toolbar">
      <DevicePicker v-model="sel.deviceId" />
      <ComponentPicker v-model="sel.component" :device-id="sel.deviceId" />
    </div>
    <el-tabs v-model="tab">
      <el-tab-pane :label="t('data.import')" name="import">
        <el-row :gutter="16">
          <el-col :lg="10" :span="24">
            <el-card :header="t('data.upload')">
              <el-alert v-if="!sel.deviceId" type="info" :title="t('calib.pickDevice')" :closable="false" class="mb" />
              <el-form label-width="90px">
                <el-form-item :label="t('data.timeCol')"><el-input v-model.trim="timeColumn" :placeholder="t('data.timeColPh')" /></el-form-item>
              </el-form>
              <FileImport v-if="sel.deviceId" :key="sel.deviceId ?? 0" :upload="upload" :max-mb="200" @done="loadImports" />
              <el-descriptions v-if="lastImport" :column="2" size="small" border class="mt">
                <el-descriptions-item :label="t('data.rowsIn')">{{ lastImport.rows_inserted }} / {{ lastImport.row_count }}</el-descriptions-item>
                <el-descriptions-item :label="t('data.timeCol')">{{ lastImport.time_column }}</el-descriptions-item>
                <el-descriptions-item :label="t('data.format')">{{ lastImport.format }}</el-descriptions-item>
                <el-descriptions-item :label="t('import.columns')">{{ lastImport.columns_detected.join(', ') }}</el-descriptions-item>
              </el-descriptions>
            </el-card>
          </el-col>
          <el-col :lg="14" :span="24">
            <el-card>
              <template #header>
                <div class="hdr">{{ t('data.batches') }}
                  <el-radio-group v-model="batchSource" size="small" @change="loadImports">
                    <el-radio-button value="">{{ t('data.all') }}</el-radio-button>
                    <el-radio-button value="local">{{ t('data.local') }}</el-radio-button>
                    <el-radio-button value="cloud">{{ t('data.cloud') }}</el-radio-button>
                  </el-radio-group>
                </div>
              </template>
              <el-table v-cards v-loading="batchLoading" :data="batches" size="small" max-height="420">
                <el-table-column :label="t('alarm.time')" width="150"><template #default="{ row }">{{ fmtTime(row.created_at) }}</template></el-table-column>
                <el-table-column :label="t('data.file')" min-width="150" show-overflow-tooltip><template #default="{ row }">{{ row.external_database_name ?? row.file_name }}</template></el-table-column>
                <el-table-column prop="device_code" :label="t('dev.code')" width="100" />
                <el-table-column :label="t('data.rows')" width="110" align="right"><template #default="{ row }">{{ row.rows_stored }} / {{ row.row_count }}</template></el-table-column>
                <el-table-column :label="t('dev.status')" width="80"><template #default="{ row }"><el-tag size="small" :type="row.status === 'done' ? 'success' : 'warning'">{{ row.status }}</el-tag></template></el-table-column>
                <el-table-column width="120">
                  <template #default="{ row }">
                    <el-button link type="primary" @click="viewBatch(row)">{{ t('data.view') }}</el-button>
                    <el-button v-can="'deleteData'" link type="danger" @click="removeBatch(row)">{{ t('common.delete') }}</el-button>
                  </template>
                </el-table-column>
              </el-table>
            </el-card>
          </el-col>
        </el-row>
      </el-tab-pane>

      <el-tab-pane :label="t('data.trend')" name="trend" lazy>
        <div class="toolbar">
          <el-radio-group v-model="hours">
            <el-radio-button v-for="h in [1, 6, 24, 168, 720]" :key="h" :value="h">{{ h < 24 ? h + 'h' : h / 24 + 'd' }}</el-radio-button>
          </el-radio-group>
          <el-button @click="loadTrend">{{ t('common.refresh') }}</el-button>
        </div>
        <el-alert v-if="trendErr" type="error" :title="trendErr" show-icon class="mb" />
        <TrendChart v-loading="trendLoading" :series="trendSeries" :height="420" :bands="bands" :empty-text="sel.component ? undefined : t('data.pickComp')" />
      </el-tab-pane>

      <el-tab-pane :label="t('data.history')" name="history" lazy>
        <div class="toolbar">
          <el-date-picker v-model="range" type="datetimerange" :shortcuts="shortcuts" style="width: 360px" />
          <el-select v-model="hisSource" clearable :placeholder="t('data.source')" style="width: 120px">
            <el-option value="local" :label="t('data.local')" /><el-option value="cloud" :label="t('data.cloud')" />
          </el-select>
          <el-tag v-if="importId" closable @close="importId = null">{{ t('data.batch') }} #{{ importId }}</el-tag>
          <el-button @click="page = 1; loadHistory()">{{ t('common.refresh') }}</el-button>
          <div class="grow" />
          <el-button :disabled="!his.total" :loading="exporting" @click="exportHistory">{{ t('common.export') }}</el-button>
        </div>
        <el-table v-cards v-loading="hisLoading" :data="his.items" border size="small" height="calc(100vh - 330px)">
          <el-table-column :label="t('alarm.time')" width="170"><template #default="{ row }">{{ fmtTime(row.time) }}</template></el-table-column>
          <el-table-column prop="device_code" :label="t('dev.code')" width="110" />
          <el-table-column prop="component_name" :label="t('dev.component')" width="120" />
          <el-table-column :label="t('alarm.value')" width="120" align="right"><template #default="{ row }">{{ fmtNum(row.value, 4) }}</template></el-table-column>
          <el-table-column prop="quality" :label="t('data.quality')" width="90" />
          <el-table-column :label="t('data.source')" width="90"><template #default="{ row }">{{ t('data.' + row.source, row.source) }}</template></el-table-column>
          <el-table-column prop="source_name" :label="t('data.file')" min-width="150" show-overflow-tooltip />
        </el-table>
        <el-pagination v-model:current-page="page" v-model:page-size="pageSize" :total="his.total" :page-sizes="[50, 100, 500, 1000]"
          layout="total, sizes, prev, pager, next" class="mt" @current-change="loadHistory" @size-change="page = 1; loadHistory()" />
      </el-tab-pane>
    </el-tabs>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useRoute } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { measurementsApi } from '@/api/measurements'
import type { HistoryPage, ImportBatch, MeasurementImportResult } from '@/api/types2'
import type { TableImportResult } from '@/api/types'
import { useSelectionStore } from '@/stores/aiSelection'
import { useDeviceStore } from '@/stores/devices'
import { useAuthStore } from '@/stores/auth'
import { saveBlob, toCsv } from '@/api/download'
import { fmtNum, fmtTime, toIso } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'
import FileImport from '@/components/FileImport.vue'
import TrendChart from '@/components/TrendChart.vue'
import type { Series } from '@/components/chart'

const { t } = useI18n()
const route = useRoute()
const sel = useSelectionStore()
const devices = useDeviceStore()
const auth = useAuthStore()
if (route.query.device) sel.deviceId = Number(route.query.device)
const tab = ref((route.query.tab as string) || 'import')

// 导入
const timeColumn = ref('')
const lastImport = ref<MeasurementImportResult | null>(null)
async function upload(f: File): Promise<TableImportResult> {
  const r = await measurementsApi.importFile(sel.deviceId!, f, timeColumn.value || undefined)
  lastImport.value = r
  // 适配 FileImport 的通用结果展示
  return { file_name: r.file_name, row_count: r.row_count, inserted: r.rows_inserted, updated: 0, skipped: r.row_count - r.rows_inserted, status: r.status, warnings: r.warnings, columns_detected: Object.fromEntries(r.columns_detected.map(c => [c, c])) }
}
const batches = ref<ImportBatch[]>([])
const batchSource = ref<'' | 'local' | 'cloud'>('')
const batchLoading = ref(false)
async function loadImports() {
  batchLoading.value = true
  try { batches.value = await measurementsApi.imports(batchSource.value || undefined) } catch (e: any) { ElMessage.error(e.message) } finally { batchLoading.value = false }
}
async function removeBatch(b: ImportBatch) {
  await ElMessageBox.confirm(t('data.confirmDelete', [b.file_name, b.rows_stored]), t('common.delete'), { type: 'warning' })
  try { await measurementsApi.removeImport(b.id); ElMessage.success(t('common.deleted')); loadImports() } catch (e: any) { ElMessage.error(e.message) }
}
function viewBatch(b: ImportBatch) { importId.value = b.id; if (b.device_id) sel.deviceId = b.device_id; tab.value = 'history'; page.value = 1; loadHistory() }
onMounted(() => { devices.load(); loadImports() })

// 趋势
const hours = ref(24)
const trendSeries = ref<Series[]>([])
const trendLoading = ref(false), trendErr = ref('')
const bands = computed(() => {
  const c = devices.byId(sel.deviceId)?.components.find(x => x.component_name === sel.component)
  return c ? { low: c.low_limit, high: c.high_limit } : undefined
})
async function loadTrend() {
  if (!sel.deviceId || !sel.component) { trendSeries.value = []; return }
  trendLoading.value = true; trendErr.value = ''
  try {
    const s = await measurementsApi.trend(sel.deviceId, [sel.component], hours.value)
    trendSeries.value = s.map(x => ({ label: x.component_name, points: x.points.map(p => ({ x: p.time, y: p.value })) }))
  } catch (e: any) { trendErr.value = e.message; trendSeries.value = [] } finally { trendLoading.value = false }
}
watch([() => sel.deviceId, () => sel.component, hours, tab], () => tab.value === 'trend' && loadTrend(), { immediate: true })

// 历史
const range = ref<[Date, Date] | null>(null)
const hisSource = ref('')
const importId = ref<number | null>(null)
const page = ref(1), pageSize = ref(100)
const his = reactive<HistoryPage>({ total: 0, limit: 100, offset: 0, items: [] })
const hisLoading = ref(false)
const shortcuts = [1, 24, 168].map(h => ({ text: h < 24 ? h + 'h' : h / 24 + 'd', value: () => [new Date(Date.now() - h * 3600_000), new Date()] }))
const hisQuery = (limit: number, offset: number) => ({
  device_id: sel.deviceId ?? undefined, component_name: sel.component || undefined, source: hisSource.value || undefined,
  import_id: importId.value ?? undefined, start: range.value ? toIso(range.value[0]) : undefined, end: range.value ? toIso(range.value[1]) : undefined, limit, offset,
})
async function loadHistory() {
  hisLoading.value = true
  try { Object.assign(his, await measurementsApi.history(hisQuery(pageSize.value, (page.value - 1) * pageSize.value))) }
  catch (e: any) { ElMessage.error(e.message) } finally { hisLoading.value = false }
}
watch([() => sel.deviceId, () => sel.component, hisSource, range, importId], () => { if (tab.value === 'history') { page.value = 1; loadHistory() } })
watch(tab, v => v === 'history' && loadHistory())

// 导出：分页拉取，最多 10 万行（对应旧版 dmExportHistory）
const exporting = ref(false)
async function exportHistory() {
  exporting.value = true
  try {
    const all: HistoryPage['items'] = []
    const cap = Math.min(his.total, 100_000)
    for (let off = 0; off < cap; off += 1000) all.push(...(await measurementsApi.history(hisQuery(1000, off))).items)
    const cols = ['time', 'device_code', 'component_name', 'value', 'quality', 'source', 'source_name'].map(k => ({ key: k, label: k }))
    saveBlob(toCsv(all as any, cols), `history_${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '')}.csv`)
    if (his.total > cap) ElMessage.warning(t('data.exportCap', [cap]))
  } catch (e: any) { ElMessage.error(e.message) } finally { exporting.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.hdr { display: flex; justify-content: space-between; align-items: center; }
</style>
