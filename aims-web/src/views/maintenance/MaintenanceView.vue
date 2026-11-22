<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('mt.orders')" name="orders">
      <div class="toolbar">
        <DevicePicker v-model="deviceId" />
        <el-select v-model="status" clearable :placeholder="t('dev.status')" style="width: 130px">
          <el-option v-for="s in statuses" :key="s" :value="s" :label="t('mt.st.' + s)" />
        </el-select>
        <el-select v-model="priority" clearable :placeholder="t('mt.priority')" style="width: 120px">
          <el-option v-for="p in priorities" :key="p" :value="p" :label="t('mt.pr.' + p)" />
        </el-select>
        <el-button @click="loadOrders">{{ t('common.refresh') }}</el-button>
        <div class="grow" />
        <el-button v-can="['admin', 'maintainer']" @click="importOpen = true">{{ t('dev.import') }}</el-button>
        <el-button v-can="['admin', 'maintainer', 'operator']" type="primary" @click="openOrder()">{{ t('mt.newOrder') }}</el-button>
      </div>
      <el-table v-cards v-loading="loading" :data="orders" border stripe height="calc(100vh - 240px)">
        <el-table-column prop="id" label="#" width="70" />
        <el-table-column prop="title" :label="t('kb.title')" min-width="200" show-overflow-tooltip />
        <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? '—' }}</template></el-table-column>
        <el-table-column :label="t('mt.type')" width="100"><template #default="{ row }">{{ t('mt.types.' + row.order_type, row.order_type) }}</template></el-table-column>
        <el-table-column :label="t('mt.priority')" width="90"><template #default="{ row }"><el-tag size="small" :type="prType(row.priority)">{{ t('mt.pr.' + row.priority, row.priority) }}</el-tag></template></el-table-column>
        <el-table-column :label="t('dev.status')" width="100"><template #default="{ row }"><el-tag size="small" :type="stType(row.status)">{{ t('mt.st.' + row.status, row.status) }}</el-tag></template></el-table-column>
        <el-table-column prop="due_date" :label="t('mt.due')" width="110" />
        <el-table-column :label="t('mt.source')" width="120">
          <template #default="{ row }">
            <span v-if="row.alarm_id" class="sub">{{ t('mt.fromAlarm', [row.alarm_id]) }}</span>
            <span v-else-if="row.diagnosis_id" class="sub">{{ t('mt.fromDiag', [row.diagnosis_id]) }}</span>
          </template>
        </el-table-column>
        <el-table-column :label="t('alarm.time')" width="160"><template #default="{ row }">{{ fmtTime(row.created_at) }}</template></el-table-column>
        <el-table-column :label="t('common.actions')" width="220" fixed="right">
          <template #default="{ row }">
            <template v-if="!['done', 'cancelled'].includes(row.status)">
              <el-button v-if="row.status === 'open'" v-can="['admin', 'maintainer']" link @click="setStatus(row, 'in_progress')">{{ t('mt.start') }}</el-button>
              <el-button v-can="['admin', 'maintainer']" link type="success" @click="openComplete(row)">{{ t('mt.complete') }}</el-button>
              <el-button v-can="['admin', 'maintainer']" link @click="openOrder(row)">{{ t('common.edit') }}</el-button>
              <el-button v-can="['admin', 'maintainer']" link type="danger" @click="close(row)">{{ t('mt.close') }}</el-button>
            </template>
            <el-button v-else link @click="showRecords(row)">{{ t('mt.records') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('mt.sop')" name="sop" lazy><SopPanel /></el-tab-pane>
    <el-tab-pane :label="t('mt.parts')" name="parts" lazy><SparePartsPanel /></el-tab-pane>
    <el-tab-pane :label="t('mt.pdf')" name="pdf" lazy><FaultPdfPanel /></el-tab-pane>
  </el-tabs>

  <WorkOrderDialog v-model="orderOpen" :order="editing" :preset="preset" @saved="loadOrders" />
  <CompleteDialog v-model="completeOpen" :order="completing" @saved="loadOrders" />
  <el-dialog v-model="importOpen" :title="t('dev.import')" width="600px">
    <FileImport :upload="maintApi.importOrders" :template-path="maintApi.ordersTemplateUrl" template-name="work_orders_template.xlsx" @done="loadOrders" />
  </el-dialog>
  <el-drawer v-model="recOpen" :title="t('mt.records')" size="45%">
    <el-timeline>
      <el-timeline-item v-for="r in records" :key="r.id" :timestamp="fmtTime(r.performed_at)">
        <el-tag size="small" :type="r.outcome === 'fixed' ? 'success' : 'warning'">{{ t('mt.oc.' + (r.outcome ?? 'fixed')) }}</el-tag>
        <div class="pre">{{ r.action_taken }}</div>
        <div v-if="r.root_cause" class="sub">{{ t('mt.rootCause') }}: {{ r.root_cause }}</div>
        <div v-if="r.parts_used" class="sub">{{ t('mt.partsUsed') }}: {{ r.parts_used }}</div>
        <div v-if="r.cost != null" class="sub">{{ t('mt.cost') }}: {{ fmtNum(r.cost) }}</div>
      </el-timeline-item>
    </el-timeline>
    <el-empty v-if="!records.length" :image-size="60" />
  </el-drawer>
</template>

<script setup lang="ts">
import { onMounted, ref, watch } from 'vue'
import { useRoute } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { maintApi } from '@/api/maintenance'
import type { MaintRecord, WorkOrder } from '@/api/types3'
import { useDeviceStore } from '@/stores/devices'
import { fmtNum, fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import FileImport from '@/components/FileImport.vue'
import WorkOrderDialog from './WorkOrderDialog.vue'
import CompleteDialog from './CompleteDialog.vue'
import SopPanel from './SopPanel.vue'
import SparePartsPanel from './SparePartsPanel.vue'
import FaultPdfPanel from './FaultPdfPanel.vue'

const { t } = useI18n()
const route = useRoute()
const devices = useDeviceStore()
const statuses = ['open', 'in_progress', 'done', 'cancelled']
const priorities = ['low', 'medium', 'high', 'urgent']
const prType = (p: string) => (p === 'urgent' ? 'danger' : p === 'high' ? 'warning' : 'info')
const stType = (s: string) => (s === 'open' ? 'danger' : s === 'in_progress' ? 'warning' : s === 'done' ? 'success' : 'info')
const tab = ref((route.query.tab as string) || 'orders')
const deviceId = ref<number | null>(Number(route.query.device) || null)
const status = ref(''), priority = ref('')
const orders = ref<WorkOrder[]>([]), loading = ref(false)
async function loadOrders() {
  loading.value = true
  try { orders.value = await maintApi.orders({ device_id: deviceId.value ?? undefined, status: status.value || undefined, priority: priority.value || undefined }) }
  catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
watch([deviceId, status, priority], loadOrders)

const orderOpen = ref(false), editing = ref<WorkOrder | null>(null)
const preset = ref<Record<string, unknown>>({})
function openOrder(o?: WorkOrder) { editing.value = o ?? null; orderOpen.value = true }
onMounted(() => {
  devices.load(); loadOrders()
  // 从 AI 诊断跳转：?device=&from_diagnosis=
  if (route.query.from_diagnosis || route.query.alarm) {
    preset.value = { device_id: deviceId.value, diagnosis_id: Number(route.query.from_diagnosis) || null, alarm_id: Number(route.query.alarm) || null, order_type: 'corrective' }
    orderOpen.value = true
  }
})
async function setStatus(o: WorkOrder, s: string) {
  try { await maintApi.updateOrder(o.id, { status: s }); loadOrders() } catch (e: any) { ElMessage.error(e.message) }
}
async function close(o: WorkOrder) {
  await ElMessageBox.confirm(t('mt.closeConfirm'), t('mt.close'), { type: 'warning' })
  try { await maintApi.closeOrder(o.id); loadOrders() } catch (e: any) { ElMessage.error(e.message) }
}
const completeOpen = ref(false), completing = ref<WorkOrder | null>(null)
function openComplete(o: WorkOrder) { completing.value = o; completeOpen.value = true }
const recOpen = ref(false), records = ref<MaintRecord[]>([])
async function showRecords(o: WorkOrder) { recOpen.value = true; try { records.value = await maintApi.records({ work_order_id: o.id }) } catch (e: any) { ElMessage.error(e.message) } }
const importOpen = ref(false)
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
