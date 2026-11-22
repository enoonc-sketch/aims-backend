<template>
  <div>
    <el-alert type="info" :title="t('alarm.windowTip')" :closable="false" show-icon class="mb" />
    <div class="toolbar">
      <el-button @click="load">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <el-button v-can="['admin', 'maintainer']" type="primary" @click="open = true">{{ t('alarm.addWindow') }}</el-button>
    </div>
    <el-table v-cards v-loading="loading" :data="rows" border size="small">
      <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ row.device_code ?? devices.byId(row.device_id)?.device_code ?? row.device_id }}</template></el-table-column>
      <el-table-column prop="component_name" :label="t('dev.component')" width="110" />
      <el-table-column :label="t('alarm.kind')" width="100"><template #default="{ row }">{{ t('alarm.kinds.' + row.kind, row.kind) }}</template></el-table-column>
      <el-table-column :label="t('alarm.start')" width="160"><template #default="{ row }">{{ fmtTime(row.start_time) }}</template></el-table-column>
      <el-table-column :label="t('alarm.end')" width="160"><template #default="{ row }">{{ fmtTime(row.ended_at ?? row.end_time) }}</template></el-table-column>
      <el-table-column :label="t('dev.status')" width="90"><template #default="{ row }"><el-tag size="small" :type="isActive(row) ? 'warning' : 'info'">{{ isActive(row) ? t('alarm.wActive') : t('alarm.wEnded') }}</el-tag></template></el-table-column>
      <el-table-column prop="suppressed_breaches" :label="t('alarm.suppressed')" width="90" align="right" />
      <el-table-column prop="reason" :label="t('alarm.reason')" min-width="140" show-overflow-tooltip />
      <el-table-column :label="t('common.actions')" width="90">
        <template #default="{ row }"><el-button v-if="isActive(row)" v-can="['admin', 'maintainer']" link type="danger" @click="end(row)">{{ t('alarm.endNow') }}</el-button></template>
      </el-table-column>
    </el-table>

    <el-dialog v-model="open" :title="t('alarm.addWindow')" width="520px" @open="reset">
      <el-form label-width="100px">
        <el-form-item :label="t('dev.code')" required><DevicePicker v-model="form.device_id" /></el-form-item>
        <el-form-item :label="t('dev.component')"><ComponentPicker v-model="form.component_name" :device-id="form.device_id" /><span class="hint">{{ t('alarm.wholeDevice') }}</span></el-form-item>
        <el-form-item :label="t('alarm.kind')">
          <el-radio-group v-model="form.kind"><el-radio-button v-for="k in ['maintenance', 'calibration', 'other']" :key="k" :value="k">{{ t('alarm.kinds.' + k) }}</el-radio-button></el-radio-group>
        </el-form-item>
        <el-form-item :label="t('alarm.range')">
          <el-date-picker v-model="form.range" type="datetimerange" style="width: 100%" />
        </el-form-item>
        <el-form-item :label="t('alarm.reason')" required><el-input v-model="form.reason" :placeholder="t('alarm.reasonPh')" /></el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
        <el-button type="primary" :loading="saving" :disabled="!canSave" @click="save">{{ t('common.save') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { windowsApi } from '@/api/alarms'
import type { MaintWindow } from '@/api/types2'
import { useDeviceStore } from '@/stores/devices'
import { fmtTime, toIso } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'

const { t } = useI18n()
const devices = useDeviceStore()
const rows = ref<MaintWindow[]>([])
const loading = ref(false)
const isActive = (w: MaintWindow) => !w.ended_at && new Date(w.end_time) > new Date() && new Date(w.start_time) <= new Date()
async function load() { loading.value = true; try { rows.value = await windowsApi.list() } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false } }
onMounted(load)

const open = ref(false), saving = ref(false)
const form = reactive({ device_id: null as number | null, component_name: '', kind: 'maintenance', range: null as [Date, Date] | null, reason: '' })
const canSave = computed(() => !!form.device_id && !!form.range && form.reason.trim().length >= 2)
function reset() {
  const now = new Date()
  Object.assign(form, { device_id: null, component_name: '', kind: 'maintenance', range: [now, new Date(now.getTime() + 2 * 3600_000)], reason: '' })
}
async function save() {
  if (!form.range) return
  saving.value = true
  try {
    await windowsApi.create({
      device_id: form.device_id!, component_name: form.component_name || null, kind: form.kind,
      start_time: toIso(form.range[0]), end_time: toIso(form.range[1]), reason: form.reason.trim(),
    })
    ElMessage.success(t('common.saved')); open.value = false; load()
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
async function end(w: MaintWindow) {
  await ElMessageBox.confirm(t('alarm.endConfirm'), t('alarm.endNow'), { type: 'warning' })
  try { await windowsApi.end(w.id); load() } catch (e: any) { ElMessage.error(e.message) }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.hint { margin-left: 8px; color: var(--el-text-color-secondary); font-size: 12px; }
</style>
