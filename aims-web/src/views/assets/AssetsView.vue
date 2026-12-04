<template>
  <div>
    <div class="toolbar">
      <el-input v-model="q" :placeholder="t('asset.search')" clearable style="width: 220px" @keyup.enter="load" @clear="load" />
      <el-select v-model="status" clearable :placeholder="t('dev.status')" style="width: 130px" @change="load">
        <el-option v-for="s in statuses" :key="s" :value="s" :label="t('asset.st.' + s)" />
      </el-select>
      <el-button @click="load">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <span class="sum">{{ t('asset.sum', [fmtNum(totalPurchase, 0), fmtNum(totalCurrent, 0)]) }}</span>
      <el-button v-can="['admin', 'maintainer']" @click="importOpen = true">{{ t('dev.import') }}</el-button>
      <el-button v-can="['admin', 'maintainer']" type="primary" @click="openForm()">{{ t('asset.add') }}</el-button>
    </div>
    <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
    <el-table v-cards v-loading="loading" :data="rows" border stripe height="calc(100vh - 220px)">
      <el-table-column prop="asset_code" :label="t('asset.code')" width="140" sortable />
      <el-table-column prop="name" :label="t('dev.name')" min-width="150" />
      <el-table-column prop="category" :label="t('asset.category')" width="110" />
      <el-table-column :label="t('asset.device')" width="130">
        <template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? '—' }}</template>
      </el-table-column>
      <el-table-column prop="purchase_date" :label="t('asset.purchaseDate')" width="115" sortable />
      <el-table-column :label="t('asset.purchaseValue')" width="120" align="right" sortable :sort-by="'purchase_value'">
        <template #default="{ row }">{{ fmtNum(row.purchase_value, 0) }}</template>
      </el-table-column>
      <el-table-column :label="t('asset.currentValue')" width="120" align="right">
        <template #default="{ row }">{{ fmtNum(row.current_value, 0) }}</template>
      </el-table-column>
      <el-table-column prop="depreciation_years" :label="t('asset.years')" width="90" align="right" />
      <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><el-tag size="small">{{ t('asset.st.' + row.status, row.status) }}</el-tag></template></el-table-column>
      <el-table-column :label="t('common.actions')" width="200" fixed="right">
        <template #default="{ row }">
          <el-button link type="primary" @click="openRoi(row)">{{ t('asset.roi') }}</el-button>
          <el-button v-can="['admin', 'maintainer']" link @click="openForm(row)">{{ t('common.edit') }}</el-button>
          <el-button v-can="'deleteData'" link type="danger" @click="remove(row)">{{ t('common.delete') }}</el-button>
        </template>
      </el-table-column>
    </el-table>

    <AssetFormDialog v-model="formOpen" :asset="editing" @saved="load" />
    <el-dialog v-model="importOpen" :title="t('dev.import')" width="600px">
      <FileImport :upload="assetsApi.importFile" :template-path="assetsApi.templateUrl" template-name="assets_template.xlsx" @done="load" />
    </el-dialog>

    <el-dialog v-model="roiOpen" :title="t('asset.roi') + ' · ' + (roiAsset?.asset_code ?? '')" width="560px">
      <div class="toolbar">
        {{ t('asset.period') }}
        <el-input-number v-model="roiMonths" :min="1" :max="600" @change="loadRoi" />
        <el-button v-can="['admin', 'maintainer']" :loading="roiLoading" @click="loadRoi(true)">{{ t('asset.persist') }}</el-button>
      </div>
      <el-alert v-if="roiErr" type="error" :title="roiErr" :closable="false" />
      <el-descriptions v-if="roi" :column="2" border v-loading="roiLoading">
        <el-descriptions-item :label="t('asset.purchaseValue')">{{ fmtNum(roi.purchase_value) }}</el-descriptions-item>
        <el-descriptions-item :label="t('asset.monthly')">{{ fmtNum(roi.straight_line_monthly_depreciation) }}</el-descriptions-item>
        <el-descriptions-item :label="t('asset.accumulated')">{{ fmtNum(roi.accumulated_depreciation) }}</el-descriptions-item>
        <el-descriptions-item :label="t('asset.nbv')"><b>{{ fmtNum(roi.net_book_value) }}</b></el-descriptions-item>
        <el-descriptions-item :label="t('asset.depPct')" :span="2">
          <el-progress :percentage="Math.min(100, Math.round(roi.depreciation_pct))" :status="roi.depreciation_pct >= 100 ? 'exception' : undefined" />
        </el-descriptions-item>
      </el-descriptions>
      <template v-if="roiAsset?.device_id">
        <el-divider>{{ t('asset.aiRoi') }}</el-divider>
        <div class="toolbar">
          {{ t('asset.benefit') }} <el-input-number v-model="benefit" :min="0" :controls="false" style="width: 140px" />
          <el-button type="primary" :loading="aiRoiBusy" @click="runAiRoi">{{ t('asset.aiRoiRun') }}</el-button>
        </div>
        <template v-if="aiRoi">
          <el-descriptions :column="2" border size="small" class="mb">
            <el-descriptions-item v-for="(v, k) in aiRoi.metrics" :key="k" :label="String(k)">{{ typeof v === 'number' ? fmtNum(v) : String(v ?? '—') }}</el-descriptions-item>
          </el-descriptions>
          <MsgList :items="[...aiRoi.flags, ...aiRoi.data_gaps]" />
          <div class="pre">{{ aiRoi.narrative }}</div>
          <el-collapse class="mt"><el-collapse-item :title="t('asset.assumptions')"><MsgList :items="[...aiRoi.assumptions, ...aiRoi.formulas]" /></el-collapse-item></el-collapse>
        </template>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { assetsApi } from '@/api/assets'
import type { Asset, AssetROI } from '@/api/types2'
import { useDeviceStore } from '@/stores/devices'
import { fmtNum } from '@/utils/format'
import FileImport from '@/components/FileImport.vue'
import MsgList from '@/components/MsgList.vue'
import { analysisApi } from '@/api/analysis'
import type { RoiResult } from '@/api/types3'
import AssetFormDialog from './AssetFormDialog.vue'

const { t, locale } = useI18n()
const devices = useDeviceStore()
const statuses = ['in_use', 'idle', 'scrapped']
const q = ref(''), status = ref('')
const rows = ref<Asset[]>([])
const loading = ref(false), error = ref('')
async function load() {
  loading.value = true; error.value = ''
  try { rows.value = await assetsApi.list({ q: q.value || undefined, status: status.value || undefined }) } catch (e: any) { error.value = e.message } finally { loading.value = false }
}
onMounted(() => { devices.load(); load() })
const totalPurchase = computed(() => rows.value.reduce((s, r) => s + (r.purchase_value ?? 0), 0))
const totalCurrent = computed(() => rows.value.reduce((s, r) => s + (r.current_value ?? 0), 0))

const formOpen = ref(false), editing = ref<Asset | null>(null)
const openForm = (a?: Asset) => { editing.value = a ?? null; formOpen.value = true }
const importOpen = ref(false)
async function remove(a: Asset) {
  await ElMessageBox.confirm(t('asset.confirmDelete', [a.asset_code]), t('common.delete'), { type: 'warning' })
  try { await assetsApi.remove(a.id); ElMessage.success(t('common.deleted')); load() } catch (e: any) { ElMessage.error(e.message) }
}

// ROI / 折旧（对应旧版 calcROI）
const roiOpen = ref(false), roiAsset = ref<Asset | null>(null), roi = ref<AssetROI | null>(null)
const roiMonths = ref(12), roiLoading = ref(false), roiErr = ref('')
function openRoi(a: Asset) { roiAsset.value = a; roi.value = null; aiRoi.value = null; roiOpen.value = true; loadRoi() }
// AI ROI（对应旧版 calcROI → /ai/roi/generate）：结合维修、报警、停机数据评估收益
const benefit = ref<number | null>(null), aiRoi = ref<RoiResult | null>(null), aiRoiBusy = ref(false)
async function runAiRoi() {
  aiRoiBusy.value = true
  try { aiRoi.value = await analysisApi.roi(roiAsset.value!.device_id!, roiMonths.value, benefit.value, locale.value) } catch (e: any) { ElMessage.error(e.message) } finally { aiRoiBusy.value = false }
}
async function loadRoi(persist = false) {
  if (!roiAsset.value) return
  roiLoading.value = true; roiErr.value = ''
  try {
    roi.value = await assetsApi.roi(roiAsset.value.id, roiMonths.value, persist === true)
    if (persist === true) { ElMessage.success(t('common.saved')); load() }
  } catch (e: any) { roiErr.value = e.message } finally { roiLoading.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.sum { color: var(--el-text-color-secondary); font-size: 13px; }
.mt { margin-top: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
</style>
