<template>
  <div>
    <div class="toolbar">
      <DevicePicker v-model="sel.deviceId" />
      <ComponentPicker v-model="sel.component" :device-id="sel.deviceId" auto-select />
    </div>
    <el-tabs v-model="tab">
      <el-tab-pane :label="t('lab.samples')" name="samples">
        <div class="toolbar">
          <el-button @click="loadSamples">{{ t('common.refresh') }}</el-button>
          <div class="grow" />
          <el-button v-can="['admin', 'maintainer', 'operator']" @click="importOpen = true">{{ t('dev.import') }}</el-button>
          <el-button v-can="['admin', 'maintainer', 'operator']" type="primary" :disabled="!sel.deviceId" @click="openSample">{{ t('lab.newSample') }}</el-button>
        </div>
        <el-table v-cards v-loading="sLoading" :data="samples" border stripe size="small" height="calc(100vh - 300px)">
          <el-table-column prop="sample_no" :label="t('lab.sampleNo')" width="140" />
          <el-table-column :label="t('lab.sampledAt')" width="170"><template #default="{ row }">{{ fmtTime(row.sampled_at) }}</template></el-table-column>
          <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? '—' }}</template></el-table-column>
          <el-table-column prop="component_name" :label="t('dev.component')" width="120" />
          <el-table-column :label="t('lab.labValue')" width="120" align="right"><template #default="{ row }">{{ fmtNum(row.lab_value, 4) }}</template></el-table-column>
          <el-table-column :label="t('lab.onlineValue')" width="120" align="right"><template #default="{ row }">{{ fmtNum(row.online_value, 4) }}</template></el-table-column>
          <el-table-column :label="t('lab.diff')" width="110" align="right">
            <template #default="{ row }">{{ row.lab_value != null && row.online_value != null ? fmtNum(row.online_value - row.lab_value, 4) : '—' }}</template>
          </el-table-column>
          <el-table-column width="80"><template #default="{ row }"><el-button v-can="'deleteData'" link type="danger" @click="removeSample(row)">{{ t('common.delete') }}</el-button></template></el-table-column>
        </el-table>
      </el-tab-pane>

      <el-tab-pane :label="t('lab.compare')" name="compare" lazy>
        <div class="toolbar">
          {{ t('lab.window') }} <el-input-number v-model="cmp.window_minutes" :min="1" :max="1440" style="width: 120px" /> min
          <el-select v-model="cmp.aggregate" style="width: 120px"><el-option v-for="a in ['mean', 'median', 'nearest']" :key="a" :value="a" :label="t('lab.agg.' + a)" /></el-select>
          <el-date-picker v-model="cmp.range" type="daterange" style="width: 260px" />
          <el-button :loading="cmpBusy" :disabled="!ready" @click="compare">{{ t('lab.runCompare') }}</el-button>
          <el-button v-can="['admin', 'maintainer']" type="primary" :loading="certBusy" :disabled="!ready" @click="certify">{{ t('lab.certify') }}</el-button>
        </div>
        <el-alert v-if="cmpErr" type="error" :title="cmpErr" show-icon class="mb" />
        <el-row v-if="result" :gutter="16">
          <el-col :lg="10" :span="24">
            <el-card :header="t('lab.scatter')"><TrendChart kind="category" :series="scatter" :height="320" /></el-card>
            <el-descriptions :column="2" size="small" border class="mt">
              <el-descriptions-item v-for="(v, k) in result.stats" :key="k" :label="String(k)">{{ typeof v === 'number' ? fmtNum(v, 4) : String(v) }}</el-descriptions-item>
            </el-descriptions>
          </el-col>
          <el-col :lg="14" :span="24">
            <el-card v-if="cert" class="mb">
              <template #header>
                <div class="hdr">
                  <span><el-tag :type="certType(cert.status)" effect="dark">{{ t('lab.cs.' + cert.status, cert.status) }}</el-tag>
                    <b class="ml">{{ fmtNum(cert.score, 1) }}</b></span>
                  <span class="sub">{{ cert.valid_until ? t('lab.validUntil', [fmtTime(cert.valid_until)]) : '' }}</span>
                </div>
              </template>
              <el-table v-cards :data="cert.checks" size="small">
                <el-table-column width="40"><template #default="{ row }">{{ row.ok ? '✅' : row.hard ? '❌' : '⚠️' }}</template></el-table-column>
                <el-table-column :label="t('lab.check')"><template #default="{ row }">{{ zh ? row.zh : row.en }}</template></el-table-column>
                <el-table-column :label="t('lab.value')" width="110"><template #default="{ row }">{{ fmtVal(row.value) }}</template></el-table-column>
                <el-table-column :label="t('lab.threshold')" width="110"><template #default="{ row }">{{ fmtVal(row.threshold) }}</template></el-table-column>
              </el-table>
              <div class="pre mt">{{ cert.narrative }}</div>
              <div class="sub mt">{{ zh ? cert.disclaimer.zh : cert.disclaimer.en }}</div>
            </el-card>
            <el-card :header="t('lab.pairs', [result.pairs.length, result.sample_count])">
              <el-table v-cards :data="result.pairs" size="small" max-height="320">
                <el-table-column prop="sample_no" :label="t('lab.sampleNo')" width="110" />
                <el-table-column prop="sampled_at" :label="t('lab.sampledAt')" width="150" />
                <el-table-column :label="t('lab.labValue')" width="90" align="right"><template #default="{ row }">{{ fmtNum(row.lab, 4) }}</template></el-table-column>
                <el-table-column :label="t('lab.onlineValue')" width="90" align="right"><template #default="{ row }">{{ fmtNum(row.online, 4) }}</template></el-table-column>
                <el-table-column :label="t('lab.diffPct')" width="90" align="right"><template #default="{ row }">{{ fmtNum(row.diff_pct, 2) }}</template></el-table-column>
                <el-table-column prop="n_points" :label="t('lab.points')" width="70" align="right" />
              </el-table>
              <div v-if="result.unmatched.length" class="sub mt">{{ t('lab.unmatched', [result.unmatched.length]) }}: {{ result.unmatched.slice(0, 5).map(u => (u.sample_no ?? '?') + ' ' + u.reason).join('；') }}</div>
            </el-card>
          </el-col>
        </el-row>
        <el-empty v-else-if="!cmpBusy" :description="t('lab.cmpEmpty')" />
      </el-tab-pane>

      <el-tab-pane :label="t('lab.certs')" name="certs" lazy>
        <el-table v-cards v-loading="certsLoading" :data="certs" border size="small">
          <el-table-column prop="device_code" :label="t('dev.code')" width="120" />
          <el-table-column prop="component_name" :label="t('dev.component')" width="120" />
          <el-table-column :label="t('dev.status')" width="110">
            <template #default="{ row }"><el-tag size="small" :type="row.expired ? 'info' : certType(row.status)">{{ row.expired ? t('lab.expired') : t('lab.cs.' + row.status, row.status) }}</el-tag></template>
          </el-table-column>
          <el-table-column :label="t('lab.score')" width="80" align="right"><template #default="{ row }">{{ fmtNum(row.score, 1) }}</template></el-table-column>
          <el-table-column label="R²" width="80" align="right"><template #default="{ row }">{{ fmtNum(row.r_squared, 4) }}</template></el-table-column>
          <el-table-column label="Bias %" width="80" align="right"><template #default="{ row }">{{ fmtNum(row.bias_pct, 2) }}</template></el-table-column>
          <el-table-column label="MAPE %" width="80" align="right"><template #default="{ row }">{{ fmtNum(row.mape_pct, 2) }}</template></el-table-column>
          <el-table-column :label="t('lab.pairsN')" width="80" align="right"><template #default="{ row }">{{ row.pair_count }}/{{ row.sample_count }}</template></el-table-column>
          <el-table-column :label="t('lab.certifiedAt')" width="160"><template #default="{ row }">{{ fmtTime(row.certified_at) }}</template></el-table-column>
          <el-table-column :label="t('lab.validTo')" width="160"><template #default="{ row }">{{ fmtTime(row.valid_until) }}</template></el-table-column>
          <el-table-column width="100">
            <template #default="{ row }"><el-button link type="primary" @click="recert(row)">{{ t('lab.recert') }}</el-button></template>
          </el-table-column>
        </el-table>
      </el-tab-pane>
    </el-tabs>

    <el-dialog v-model="importOpen" :title="t('dev.import')" width="600px">
      <FileImport :upload="labApi.importFile" :template-path="labApi.templateUrl" template-name="lab_samples_template.xlsx" @done="loadSamples" />
    </el-dialog>
    <el-dialog v-model="sampleOpen" :title="t('lab.newSample')" width="460px">
      <el-form label-width="100px">
        <el-form-item :label="t('lab.sampleNo')"><el-input v-model.trim="ns.sample_no" /></el-form-item>
        <el-form-item :label="t('lab.sampledAt')"><el-date-picker v-model="ns.sampled_at" type="datetime" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('lab.labValue')" required><el-input-number v-model="ns.lab_value" :controls="false" :precision="4" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('lab.onlineValue')"><el-input-number v-model="ns.online_value" :controls="false" :precision="4" style="width: 100%" /><div class="sub">{{ t('lab.onlineTip') }}</div></el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="sampleOpen = false">{{ t('common.cancel') }}</el-button>
        <el-button type="primary" :disabled="ns.lab_value == null || !sel.component" @click="saveSample">{{ t('common.save') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { labApi, type CompareReq } from '@/api/lab'
import type { LabCertification, LabCertify, LabCompare, LabSample } from '@/api/types3'
import { useSelectionStore } from '@/stores/aiSelection'
import { useDeviceStore } from '@/stores/devices'
import { fmtNum, fmtTime, toIso } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'
import FileImport from '@/components/FileImport.vue'
import TrendChart from '@/components/TrendChart.vue'

const { t, locale } = useI18n()
const zh = computed(() => locale.value === 'zh')
const sel = useSelectionStore()
const devices = useDeviceStore()
const tab = ref('samples')
const ready = computed(() => !!sel.deviceId && !!sel.component)
// 后端 lab_analysis：certified 通过 / conditional 有条件（只有软指标不达标）/ failed 硬指标不达标 / insufficient 数据不足
const certType = (st: string) => (st === 'certified' ? 'success' : st === 'conditional' ? 'warning' : st === 'failed' ? 'danger' : 'info')
const fmtVal = (v: unknown) => (typeof v === 'number' ? fmtNum(v, 4) : typeof v === 'boolean' ? (v ? '✓' : '✗') : v == null ? '—' : String(v))

// 样品
const samples = ref<LabSample[]>([]), sLoading = ref(false)
async function loadSamples() {
  sLoading.value = true
  try { samples.value = await labApi.samples({ device_id: sel.deviceId ?? undefined, component_name: sel.component || undefined }) } catch (e: any) { ElMessage.error(e.message) } finally { sLoading.value = false }
}
watch(() => [sel.deviceId, sel.component], loadSamples)
onMounted(() => { devices.load(); loadSamples() })
async function removeSample(s: LabSample) {
  await ElMessageBox.confirm(t('lab.confirmDelete'), t('common.delete'), { type: 'warning' })
  try { await labApi.removeSample(s.id); loadSamples() } catch (e: any) { ElMessage.error(e.message) }
}
const importOpen = ref(false), sampleOpen = ref(false)
const ns = reactive({ sample_no: '', sampled_at: new Date() as Date | null, lab_value: null as number | null, online_value: null as number | null })
function openSample() { Object.assign(ns, { sample_no: '', sampled_at: new Date(), lab_value: null, online_value: null }); sampleOpen.value = true }
async function saveSample() {
  try {
    await labApi.createSample({ device_id: sel.deviceId, component_name: sel.component, sample_no: ns.sample_no || null, lab_value: ns.lab_value, online_value: ns.online_value, sampled_at: ns.sampled_at ? toIso(ns.sampled_at) : null } as any)
    ElMessage.success(t('common.saved')); sampleOpen.value = false; loadSamples()
  } catch (e: any) { ElMessage.error(e.message) }
}

// 比对 / 认证（在线值取自分析数据，见后端 analysis-compare）
const cmp = reactive({ window_minutes: 30, aggregate: 'mean' as CompareReq['aggregate'], range: null as [Date, Date] | null })
const req = (): CompareReq => ({
  device_id: sel.deviceId!, component_name: sel.component, window_minutes: cmp.window_minutes, aggregate: cmp.aggregate,
  date_from: cmp.range ? toIso(cmp.range[0]) : null, date_to: cmp.range ? toIso(new Date(cmp.range[1].getTime() + 86399_000)) : null,
})
const result = ref<LabCompare | null>(null), cert = ref<LabCertify | null>(null)
const cmpBusy = ref(false), certBusy = ref(false), cmpErr = ref('')
async function compare() {
  cmpBusy.value = true; cmpErr.value = ''; cert.value = null
  try { result.value = await labApi.compare(req()) } catch (e: any) { cmpErr.value = e.message } finally { cmpBusy.value = false }
}
async function certify() {
  certBusy.value = true; cmpErr.value = ''
  try { cert.value = await labApi.certify({ ...req(), lang: locale.value, persist: true }); result.value = cert.value; loadCerts() } catch (e: any) { cmpErr.value = e.message } finally { certBusy.value = false }
}
const scatter = computed(() => result.value ? [
  { label: t('lab.pair'), points: result.value.pairs.map(p => ({ x: fmtNum(p.lab, 3), y: p.online })) },
  { label: 'y = x', points: result.value.pairs.map(p => ({ x: fmtNum(p.lab, 3), y: p.lab })), dashed: true, color: '#999' },
] : [])

// 认证记录
const certs = ref<LabCertification[]>([]), certsLoading = ref(false)
async function loadCerts() { certsLoading.value = true; try { certs.value = await labApi.certifications({ latest: true }) } catch (e: any) { ElMessage.error(e.message) } finally { certsLoading.value = false } }
watch(tab, v => v === 'certs' && loadCerts())
function recert(c: LabCertification) { sel.deviceId = c.device_id; setTimeout(() => { sel.component = c.component_name; tab.value = 'compare' }) }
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
