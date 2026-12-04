<template>
  <div>
    <div class="toolbar">
      <DevicePicker v-model="sel.deviceId" />
      <el-select v-model="comps" multiple collapse-tags collapse-tags-tooltip :disabled="!sel.deviceId" :placeholder="t('da.comps')" style="width: 300px">
        <el-option v-for="c in options" :key="c" :value="c" />
      </el-select>
      <el-radio-group v-model="hours">
        <el-radio-button v-for="h in [6, 24, 168, 720]" :key="h" :value="h">{{ h < 24 ? h + 'h' : h / 24 + 'd' }}</el-radio-button>
      </el-radio-group>
      <el-checkbox v-model="includeSum">{{ t('da.sum') }}</el-checkbox>
      <el-button type="primary" :loading="busy" :disabled="!ready" @click="run">{{ t('da.run') }}</el-button>
      <el-button :loading="reading" :disabled="!ready" @click="aiRead">{{ t('da.aiRead') }}</el-button>
      <div class="grow" />
      <el-button :disabled="!stats" @click="exportStats">{{ t('common.export') }}</el-button>
      <el-button v-can="['admin', 'maintainer', 'operator']" :disabled="!sel.deviceId" @click="importOpen = true">{{ t('da.importDs') }}</el-button>
    </div>
    <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
    <el-card class="mb"><TrendChart v-loading="busy" :series="series" :height="400" :empty-text="t('da.empty')" /></el-card>
    <el-row :gutter="16">
      <el-col :lg="12" :span="24">
        <el-card :header="t('da.stats', [stats?.sample_count ?? 0])">
          <el-table v-cards :data="statRows" size="small" border>
            <el-table-column prop="component_name" :label="t('dev.component')" min-width="120" />
            <el-table-column v-for="k in ['count', 'min', 'max', 'mean', 'std', 'last']" :key="k" :label="t('da.s.' + k)" align="right" width="90">
              <template #default="{ row }">{{ k === 'count' ? row[k] : fmtNum(row[k], 4) }}</template>
            </el-table-column>
          </el-table>
        </el-card>
      </el-col>
      <el-col :lg="12" :span="24">
        <el-card :header="t('da.reading')">
          <div v-loading="reading">
            <template v-if="reading_">
              <MsgList :items="reading_.findings" />
              <div class="pre">{{ reading_.narrative }}</div>
              <el-descriptions v-if="reading_.sum_check" :column="2" size="small" border class="mt" :title="t('da.sumCheck')">
                <el-descriptions-item v-for="(v, k) in reading_.sum_check" :key="k" :label="String(k)">{{ typeof v === 'number' ? fmtNum(v, 4) : String(v) }}</el-descriptions-item>
              </el-descriptions>
              <div class="sub mt">{{ reading_.generated_by }}</div>
            </template>
            <el-empty v-else :image-size="50" :description="t('da.readEmpty')" />
          </div>
        </el-card>
      </el-col>
    </el-row>

    <el-card class="mt" :header="t('da.datasets')">
      <el-table v-cards :data="datasets" size="small">
        <el-table-column prop="name" :label="t('dev.name')" min-width="200" />
        <el-table-column :label="t('da.fields')" min-width="200"><template #default="{ row }">{{ (row.y_fields ?? []).join(', ') }}</template></el-table-column>
        <el-table-column :label="t('alarm.time')" width="170"><template #default="{ row }">{{ fmtTime(row.created_at) }}</template></el-table-column>
        <el-table-column width="140">
          <template #default="{ row }">
            <el-button link type="primary" @click="useDataset(row)">{{ t('da.use') }}</el-button>
            <el-button v-can="'deleteData'" link type="danger" @click="removeDs(row)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-card>

    <el-dialog v-model="importOpen" :title="t('da.importDs')" width="600px">
      <el-form label-width="90px">
        <el-form-item :label="t('dev.name')"><el-input v-model.trim="dsName" :placeholder="t('da.dsNamePh')" /></el-form-item>
        <el-form-item :label="t('data.timeCol')"><el-input v-model.trim="dsTime" :placeholder="t('data.timeColPh')" /></el-form-item>
      </el-form>
      <FileImport :upload="uploadDs" :template-path="analysisApi.templateUrl" template-name="analysis_template.xlsx" :max-mb="200" @done="onDsDone" />
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { analysisApi } from '@/api/analysis'
import type { AnalysisCores, AnalysisRead, Dataset } from '@/api/types3'
import type { TableImportResult } from '@/api/types'
import { useSelectionStore } from '@/stores/aiSelection'
import { saveBlob, toCsv } from '@/api/download'
import { fmtNum, fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import FileImport from '@/components/FileImport.vue'
import MsgList from '@/components/MsgList.vue'
import TrendChart from '@/components/TrendChart.vue'
import type { Series } from '@/components/chart'

const { t, locale } = useI18n()
const sel = useSelectionStore()
const options = ref<string[]>([])
const comps = ref<string[]>([])
const hours = ref(24), includeSum = ref(false)
const ready = computed(() => !!sel.deviceId && comps.value.length > 0)
watch(() => sel.deviceId, async id => {
  options.value = []; comps.value = []
  if (!id) return
  try { options.value = await analysisApi.components(id); comps.value = options.value.slice(0, 4) } catch (e: any) { ElMessage.error(e.message) }
}, { immediate: true })

const busy = ref(false), error = ref('')
const series = ref<Series[]>([]), stats = ref<AnalysisCores | null>(null)
const statRows = computed(() => stats.value ? [...stats.value.series, ...(stats.value.component_sum ? [{ ...stats.value.component_sum, component_name: 'Σ ' + t('da.sum') }] : [])] : [])
async function run() {
  busy.value = true; error.value = ''
  try {
    const [tr, st] = await Promise.all([
      analysisApi.multiTrend(sel.deviceId!, comps.value, hours.value),
      analysisApi.cores(sel.deviceId!, comps.value, hours.value, includeSum.value),
    ])
    series.value = tr.series.map(s => ({ label: s.component_name, points: s.points.map(p => ({ x: (p.time ?? p.t)!, y: (p.value ?? p.v) ?? null })) }))
    stats.value = st
  } catch (e: any) { error.value = e.message } finally { busy.value = false }
}
const reading = ref(false), reading_ = ref<AnalysisRead | null>(null)
async function aiRead() {
  reading.value = true
  try { reading_.value = await analysisApi.read({ device_id: sel.deviceId, components: comps.value, hours: hours.value, check_sum: includeSum.value, lang: locale.value }) }
  catch (e: any) { ElMessage.error(e.message) } finally { reading.value = false }
}
function exportStats() {
  const cols = ['component_name', 'count', 'min', 'max', 'mean', 'std', 'sum', 'last'].map(k => ({ key: k, label: k }))
  saveBlob(toCsv(statRows.value as any, cols), `analysis_stats_${new Date().toISOString().slice(0, 10)}.csv`)
}

// 数据集
const datasets = ref<Dataset[]>([])
async function loadDs() { try { datasets.value = await analysisApi.datasets() } catch { /* 无权限 */ } }
onMounted(loadDs)
const importOpen = ref(false), dsName = ref(''), dsTime = ref('')
async function uploadDs(f: File): Promise<TableImportResult> {
  const d = await analysisApi.importFile(sel.deviceId!, f, dsName.value || undefined, dsTime.value || undefined)
  return { file_name: d.name, row_count: 0, inserted: 1, updated: 0, skipped: 0, status: 'done', warnings: [], columns_detected: Object.fromEntries((d.y_fields ?? []).map(c => [c, c])) }
}
function onDsDone() { loadDs(); if (sel.deviceId) analysisApi.components(sel.deviceId).then(o => (options.value = o)) }
function useDataset(d: Dataset) { if (d.y_fields?.length) comps.value = d.y_fields.filter(f => options.value.includes(f)); run() }
async function removeDs(d: Dataset) {
  await ElMessageBox.confirm(t('da.confirmDelete', [d.name]), t('common.delete'), { type: 'warning' })
  try { await analysisApi.removeDataset(d.id); loadDs() } catch (e: any) { ElMessage.error(e.message) }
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
</style>
