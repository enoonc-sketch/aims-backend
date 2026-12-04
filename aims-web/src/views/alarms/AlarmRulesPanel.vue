<template>
  <div>
    <div class="toolbar">
      <el-button @click="load">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <el-button v-if="auth.can.ruleWrite()" type="primary" @click="open = true">{{ t('alarm.addRule') }}</el-button>
    </div>
    <el-table v-cards v-loading="loading" :data="rows" border size="small">
      <el-table-column :label="t('dev.code')" width="120"><template #default="{ row }">{{ devices.byId(row.device_id)?.device_code ?? t('alarm.allDevices') }}</template></el-table-column>
      <el-table-column prop="component_name" :label="t('dev.component')" width="110" />
      <el-table-column prop="rule_type" :label="t('alarm.ruleType')" width="100" />
      <el-table-column :label="t('alarm.limits')" width="150"><template #default="{ row }">{{ fmtNum(row.low_limit, 3) }} ~ {{ fmtNum(row.high_limit, 3) }}</template></el-table-column>
      <el-table-column :label="t('alarm.severity')" width="90"><template #default="{ row }">{{ t('alarm.sev.' + row.severity, row.severity) }}</template></el-table-column>
      <el-table-column prop="deadband" :label="t('alarm.deadband')" width="80" />
      <el-table-column prop="delay_seconds" :label="t('alarm.delay')" width="90" />
      <el-table-column :label="t('alarm.chatter')" width="120"><template #default="{ row }">{{ row.chatter_limit ? row.chatter_limit + ' / ' + row.chatter_window_seconds + 's' : '—' }}</template></el-table-column>
      <el-table-column :label="t('alarm.enabled')" width="80"><template #default="{ row }"><el-tag size="small" :type="row.is_enabled ? 'success' : 'info'">{{ row.is_enabled ? '✓' : '—' }}</el-tag></template></el-table-column>
      <el-table-column width="90">
        <template #default="{ row }"><el-button v-if="auth.can.ruleWrite()" link type="warning" @click="openShelf(row)">{{ t('alarm.shelve') }}</el-button></template>
      </el-table-column>
    </el-table>

    <h4>{{ t('alarm.shelves') }}</h4>
    <el-table v-cards :data="shelves" border size="small">
      <el-table-column :label="t('alarm.rule')" width="200"><template #default="{ row }">{{ ruleLabel(row.rule_id) }}</template></el-table-column>
      <el-table-column prop="component_name" :label="t('dev.component')" width="120" />
      <el-table-column prop="reason" :label="t('alarm.reason')" min-width="160" />
      <el-table-column :label="t('alarm.expires')" width="160"><template #default="{ row }">{{ row.expires_at ? fmtTime(row.expires_at) : t('alarm.never') }}</template></el-table-column>
      <el-table-column width="90"><template #default="{ row }"><el-button v-if="auth.can.ruleWrite()" link type="primary" @click="unshelve(row)">{{ t('alarm.unshelve') }}</el-button></template></el-table-column>
    </el-table>

    <el-dialog v-model="shelfOpen" :title="t('alarm.shelve')" width="460px">
      <el-alert type="warning" :title="t('alarm.shelveTip')" :closable="false" class="mb" />
      <el-form label-width="80px">
        <el-form-item :label="t('alarm.reason')" required><el-input v-model="shelf.reason" /></el-form-item>
        <el-form-item :label="t('alarm.expires')"><el-date-picker v-model="shelf.expires_at" type="datetime" style="width: 100%" /></el-form-item>
      </el-form>
      <template #footer><el-button @click="shelfOpen = false">{{ t('common.cancel') }}</el-button><el-button type="primary" :disabled="shelf.reason.trim().length < 2" @click="saveShelf">{{ t('common.save') }}</el-button></template>
    </el-dialog>

    <el-dialog v-model="open" :title="t('alarm.addRule')" width="520px" @open="reset">
      <el-form ref="formRef" :model="form" :rules="rules" label-width="110px">
        <el-form-item :label="t('dev.code')" prop="device_id"><DevicePicker v-model="form.device_id" /></el-form-item>
        <el-form-item :label="t('dev.component')" prop="component_name"><ComponentPicker v-model="form.component_name" :device-id="form.device_id" /></el-form-item>
        <el-form-item :label="t('alarm.low')"><el-input-number v-model="form.low_limit" :controls="false" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('alarm.high')" prop="high_limit"><el-input-number v-model="form.high_limit" :controls="false" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('alarm.severity')">
          <el-radio-group v-model="form.severity"><el-radio-button v-for="s in ['warning', 'critical']" :key="s" :value="s">{{ t('alarm.sev.' + s) }}</el-radio-button></el-radio-group>
        </el-form-item>
        <el-form-item :label="t('alarm.deadband')"><el-input-number v-model="form.deadband" :min="0" :controls="false" /></el-form-item>
        <el-form-item :label="t('alarm.delay')"><el-input-number v-model="form.delay_seconds" :min="0" /></el-form-item>
        <el-form-item :label="t('alarm.chatter')">
          <el-input-number v-model="form.chatter_limit" :min="0" style="width: 110px" /> / <el-input-number v-model="form.chatter_window_seconds" :min="10" style="width: 120px" /> s
        </el-form-item>
      </el-form>
      <template #footer>
        <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
        <el-button type="primary" :loading="saving" @click="save">{{ t('common.save') }}</el-button>
      </template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, type FormInstance, type FormRules } from 'element-plus'
import { alarmsApi } from '@/api/alarms'
import type { AlarmRule, AlarmShelf } from '@/api/types2'
import { useDeviceStore } from '@/stores/devices'
import { useAuthStore } from '@/stores/auth'
import { fmtNum, fmtTime, toIso } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'

const { t } = useI18n()
const devices = useDeviceStore()
const auth = useAuthStore()
const rows = ref<AlarmRule[]>([])
const loading = ref(false)
const shelves = ref<AlarmShelf[]>([])
async function load() {
  loading.value = true
  try { [rows.value, shelves.value] = await Promise.all([alarmsApi.rules(), alarmsApi.shelves().catch(() => [])]) } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
const ruleLabel = (id?: number | null) => { const r = rows.value.find(x => x.id === id); return r ? (devices.byId(r.device_id)?.device_code ?? '') + ' ' + (r.component_name ?? '') + ' #' + r.id : id ? '#' + id : '—' }
// 屏蔽（搁置）：抑制某条规则的报警，必须写原因，可设到期时间
const shelfOpen = ref(false), shelfRule = ref<AlarmRule | null>(null)
const shelf = reactive({ reason: '', expires_at: null as Date | null })
function openShelf(r: AlarmRule) { shelfRule.value = r; Object.assign(shelf, { reason: '', expires_at: new Date(Date.now() + 8 * 3600_000) }); shelfOpen.value = true }
async function saveShelf() {
  try {
    await alarmsApi.createShelf({ rule_id: shelfRule.value!.id, component_name: shelfRule.value!.component_name ?? null, reason: shelf.reason.trim(), expires_at: shelf.expires_at ? toIso(shelf.expires_at) : null })
    shelfOpen.value = false; load()
  } catch (e: any) { ElMessage.error(e.message) }
}
async function unshelve(s: AlarmShelf) { try { await alarmsApi.removeShelf(s.id); load() } catch (e: any) { ElMessage.error(e.message) } }
onMounted(load)

const open = ref(false), saving = ref(false), formRef = ref<FormInstance>()
const blank = () => ({ device_id: null as number | null, component_name: '', low_limit: null as number | null, high_limit: null as number | null, severity: 'warning', deadband: 0, delay_seconds: 0, chatter_window_seconds: 60, chatter_limit: 0 })
const form = reactive(blank())
const rules: FormRules = {
  device_id: [{ required: true, message: () => t('common.required') }],
  component_name: [{ required: true, message: () => t('common.required') }],
  high_limit: [{ validator: (_r, v, cb) => {
    if (form.low_limit == null && v == null) return cb(new Error(t('alarm.needLimit')))
    if (form.low_limit != null && v != null && v <= form.low_limit) return cb(new Error(t('alarm.badLimit')))
    cb()
  } }],
}
function reset() { Object.assign(form, blank()); formRef.value?.clearValidate() }
async function save() {
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try { await alarmsApi.createRule({ ...form, device_id: form.device_id!, rule_type: 'threshold' }); ElMessage.success(t('common.saved')); open.value = false; load() }
  catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
</style>
