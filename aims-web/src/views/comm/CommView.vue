<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('gw.list')" name="list">
      <div class="toolbar">
        <el-button @click="load">{{ t('common.refresh') }}</el-button>
        <div class="grow" />
        <el-button v-can="['admin', 'maintainer']" @click="importOpen = true">{{ t('dev.import') }}</el-button>
        <el-button v-can="['admin', 'maintainer']" type="primary" @click="openForm()">{{ t('gw.add') }}</el-button>
      </div>
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <el-table v-cards v-loading="loading" :data="rows" border stripe>
        <el-table-column prop="gateway_code" :label="t('gw.code')" width="150" sortable />
        <el-table-column prop="name" :label="t('dev.name')" min-width="140" />
        <el-table-column prop="protocol" :label="t('dev.protocol')" width="120" />
        <el-table-column :label="t('gw.address')" width="180">
          <template #default="{ row }">{{ row.ip_address ?? '—' }}{{ row.port ? ':' + row.port : '' }}</template>
        </el-table-column>
        <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><StatusTag :status="row.status" /></template></el-table-column>
        <el-table-column :label="t('gw.heartbeat')" width="170"><template #default="{ row }">{{ fmtTime(row.last_heartbeat) }}</template></el-table-column>
        <el-table-column :label="t('common.actions')" width="280" fixed="right">
          <template #default="{ row }">
            <el-button link :loading="testing === row.id" :disabled="!row.ip_address" @click="test(row)">{{ t('dev.test') }}</el-button>
            <el-button v-can="['admin', 'maintainer']" link type="primary" @click="openForm(row)">{{ t('common.edit') }}</el-button>
            <el-button v-can="['admin']" link type="warning" @click="rotate(row)">{{ t('gw.rotate') }}</el-button>
            <el-button v-can="'deleteData'" link type="danger" @click="remove(row)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('gw.sync')" name="sync" lazy>
      <div class="toolbar">
        <el-select v-model="syncHours" style="width: 120px" @change="loadSync">
          <el-option v-for="h in [1, 6, 24, 72, 168]" :key="h" :value="h" :label="h + 'h'" />
        </el-select>
        <el-button @click="loadSync">{{ t('common.refresh') }}</el-button>
        <div class="grow" />
        <el-button v-can="['admin', 'maintainer']" :loading="scanning" @click="scan">{{ t('gw.scanStale') }}</el-button>
      </div>
      <el-alert v-if="scanResult" type="info" :closable="true" show-icon class="mb" @close="scanResult = null"
        :title="t('gw.scanResult', [scanResult.checked_tags, scanResult.stale_tags.length, scanResult.comm_alarms_created, scanResult.gateways_marked_offline.length, scanResult.devices_marked_offline.length])" />
      <el-table v-cards v-loading="syncLoading" :data="sync" border size="small">
        <el-table-column prop="gateway_code" :label="t('gw.code')" width="140" />
        <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><StatusTag :status="row.gateway_status || 'offline'" /></template></el-table-column>
        <el-table-column prop="batches" :label="t('gw.batches')" width="90" />
        <el-table-column prop="points_accepted" :label="t('gw.points')" width="110" />
        <el-table-column prop="points_backfilled" :label="t('gw.backfilled')" width="100" />
        <el-table-column prop="duplicates_skipped" :label="t('gw.dups')" width="90" />
        <el-table-column :label="t('gw.lastIngest')" width="170"><template #default="{ row }">{{ fmtTime(row.last_ingest_at) }}</template></el-table-column>
        <el-table-column :label="t('gw.lag')" width="100">
          <template #default="{ row }"><span :class="{ bad: (row.lag_seconds ?? 0) > 600 }">{{ fmtLag(row.lag_seconds) }}</span></template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('gw.probe')" name="probe" lazy>
      <el-form inline @submit.prevent="probe">
        <el-form-item :label="t('gw.host')"><el-input v-model.trim="probeForm.host" placeholder="192.168.1.10" /></el-form-item>
        <el-form-item :label="t('gw.port')"><el-input-number v-model="probeForm.port" :min="1" :max="65535" :controls="false" /></el-form-item>
        <el-form-item :label="t('dev.protocol')">
          <el-select v-model="probeForm.protocol" clearable style="width: 140px"><el-option v-for="p in protocols" :key="p" :value="p" /></el-select>
        </el-form-item>
        <el-button type="primary" native-type="submit" :loading="probing" :disabled="!probeForm.host">{{ t('dev.test') }}</el-button>
      </el-form>
      <el-result v-if="probeResult" :icon="probeResult.success ? 'success' : 'error'" :title="probeResult.message"
        :sub-title="(probeResult.latency_ms != null ? probeResult.latency_ms.toFixed(0) + ' ms  ' : '') + (probeResult.detail ?? '')" />
    </el-tab-pane>
  </el-tabs>

  <GatewayFormDialog v-model="formOpen" :gateway="editing" @saved="onSaved" />
  <SecretOnce v-model="keyOpen" :title="keyTitle" :secret="keyValue" />
  <el-dialog v-model="importOpen" :title="t('dev.import')" width="600px">
    <FileImport :upload="gatewaysApi.importFile" :template-path="gatewaysApi.templateUrl" template-name="gateways_template.xlsx" @done="load" />
  </el-dialog>
</template>

<script setup lang="ts">
import { onMounted, reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { gatewaysApi, commApi } from '@/api/gateways'
import type { CommTestResult } from '@/api/types'
import type { Gateway, GatewayCreateOut, GatewaySyncStatus, StaleScan } from '@/api/types2'
import { fmtTime, fmtLag } from '@/utils/format'
import StatusTag from '@/components/StatusTag.vue'
import FileImport from '@/components/FileImport.vue'
import SecretOnce from '@/components/SecretOnce.vue'
import GatewayFormDialog from './GatewayFormDialog.vue'

const { t } = useI18n()
const tab = ref('list')
const protocols = ['Modbus TCP', 'OPC UA', 'MQTT', 'HTTP']
const rows = ref<Gateway[]>([])
const loading = ref(false)
const error = ref('')
async function load() {
  loading.value = true; error.value = ''
  try { rows.value = await gatewaysApi.list() } catch (e: any) { error.value = e.message } finally { loading.value = false }
}
onMounted(load)

const formOpen = ref(false)
const editing = ref<Gateway | null>(null)
const openForm = (g?: Gateway) => { editing.value = g ?? null; formOpen.value = true }
const keyOpen = ref(false), keyTitle = ref(''), keyValue = ref('')
function showKey(code: string, key: string) { keyTitle.value = t('gw.keyFor', [code]); keyValue.value = key; keyOpen.value = true }
function onSaved(g: Gateway | GatewayCreateOut) {
  load()
  if ('ingest_key' in g && g.ingest_key) showKey(g.gateway_code, g.ingest_key) // 采集密钥只在创建时返回一次
}
async function rotate(g: Gateway) {
  await ElMessageBox.confirm(t('gw.rotateConfirm', [g.gateway_code]), t('gw.rotate'), { type: 'warning' })
  try { const r = await gatewaysApi.rotateKey(g.id); showKey(r.gateway_code, r.ingest_key) } catch (e: any) { ElMessage.error(e.message) }
}
async function remove(g: Gateway) {
  await ElMessageBox.confirm(t('gw.confirmDelete', [g.gateway_code]), t('common.delete'), { type: 'warning' })
  try { await gatewaysApi.remove(g.id); ElMessage.success(t('common.deleted')); load() } catch (e: any) { ElMessage.error(e.message) }
}
const testing = ref<number | null>(null)
async function test(g: Gateway) {
  testing.value = g.id
  try { const r = await gatewaysApi.test(g.id); r.success ? ElMessage.success(r.message) : ElMessage.error(r.message + (r.detail ? ': ' + r.detail : '')); load() }
  catch (e: any) { ElMessage.error(e.message) } finally { testing.value = null }
}
const importOpen = ref(false)

// 同步状态
const syncHours = ref(24)
const sync = ref<GatewaySyncStatus[]>([])
const syncLoading = ref(false)
async function loadSync() {
  syncLoading.value = true
  try { sync.value = await commApi.syncStatus(syncHours.value) } catch (e: any) { ElMessage.error(e.message) } finally { syncLoading.value = false }
}
watch(tab, v => v === 'sync' && !sync.value.length && loadSync())
const scanning = ref(false)
const scanResult = ref<StaleScan | null>(null)
async function scan() {
  scanning.value = true
  try { scanResult.value = await commApi.scanStale(); loadSync(); load() } catch (e: any) { ElMessage.error(e.message) } finally { scanning.value = false }
}

// 任意地址探测
const probeForm = reactive({ host: '', port: null as number | null, protocol: '' })
const probing = ref(false)
const probeResult = ref<CommTestResult | null>(null)
async function probe() {
  probing.value = true; probeResult.value = null
  try { probeResult.value = await commApi.test({ host: probeForm.host, port: probeForm.port, protocol: probeForm.protocol || null }) }
  catch (e: any) { ElMessage.error(e.message) } finally { probing.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.bad { color: var(--el-color-danger); font-weight: 600; }
</style>
