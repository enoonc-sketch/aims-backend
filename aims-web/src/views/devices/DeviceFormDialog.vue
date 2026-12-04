<template>
  <el-dialog v-model="open" :title="device ? t('common.edit') + ' · ' + device.device_code : t('dev.add')" width="520px" @open="reset">
    <el-form ref="formRef" :model="form" :rules="rules" label-width="96px">
      <el-form-item :label="t('dev.code')" prop="device_code">
        <el-input v-model.trim="form.device_code" data-testid="dev-code" :disabled="!!device" />
      </el-form-item>
      <el-form-item :label="t('dev.name')" prop="name"><el-input v-model.trim="form.name" data-testid="dev-name" /></el-form-item>
      <el-form-item :label="t('dev.protocol')">
        <el-select v-model="form.protocol" allow-create filterable style="width: 100%">
          <el-option v-for="p in protocols" :key="p" :value="p" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('dev.ip')" prop="ip_address"><el-input v-model.trim="form.ip_address" data-testid="dev-ip" placeholder="192.168.1.10" /></el-form-item>
      <el-form-item :label="t('dev.location')"><el-input v-model.trim="form.location" /></el-form-item>
      <el-form-item :label="t('dev.status')">
        <el-select v-model="form.status" style="width: 100%">
          <el-option v-for="s in statuses" :key="s" :value="s" :label="t('status.' + s)" />
        </el-select>
      </el-form-item>
      <el-form-item v-if="!device" :label="t('dev.installed')">
        <el-date-picker v-model="form.installed_at" type="date" value-format="YYYY-MM-DD" style="width: 100%" />
      </el-form-item>
    </el-form>
    <template #footer>
      <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" data-testid="dev-save" @click="save">{{ t('common.save') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, type FormInstance, type FormRules } from 'element-plus'
import { devicesApi } from '@/api/devices'
import type { Device } from '@/api/types'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ device: Device | null }>()
const emit = defineEmits<{ saved: [Device] }>()
const { t } = useI18n()
const protocols = ['Modbus TCP', 'Modbus RTU', 'OPC UA', 'MQTT', 'HTTP', 'Serial']
const statuses = ['online', 'offline', 'warning', 'fault', 'calibrating', 'maintenance']
const formRef = ref<FormInstance>()
const saving = ref(false)
const empty = () => ({ device_code: '', name: '', protocol: 'Modbus TCP', ip_address: '', location: '', status: 'offline', installed_at: null as string | null })
const form = reactive(empty())
const ipRe = /^((25[0-5]|2[0-4]\d|1?\d?\d)\.){3}(25[0-5]|2[0-4]\d|1?\d?\d)$|^[a-zA-Z0-9.-]+$/
const rules: FormRules = {
  device_code: [{ required: true, message: () => t('common.required'), trigger: 'blur' }],
  name: [{ required: true, message: () => t('common.required'), trigger: 'blur' }],
  ip_address: [{ validator: (_r, v, cb) => (!v || ipRe.test(v) ? cb() : cb(new Error(t('dev.badIp')))), trigger: 'blur' }],
}
function reset() {
  Object.assign(form, empty(), props.device ? {
    device_code: props.device.device_code, name: props.device.name, protocol: props.device.protocol,
    ip_address: props.device.ip_address ?? '', location: props.device.location ?? '', status: props.device.status,
  } : {})
  formRef.value?.clearValidate()
}
async function save() {
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    const body = { name: form.name, protocol: form.protocol, ip_address: form.ip_address || null, location: form.location || null, status: form.status }
    const d = props.device
      ? await devicesApi.update(props.device.id, body)
      : await devicesApi.create({ ...body, device_code: form.device_code, installed_at: form.installed_at })
    ElMessage.success(t('common.saved'))
    emit('saved', d)
    open.value = false
  } catch (e: any) {
    ElMessage.error(e.message)
  } finally {
    saving.value = false
  }
}
</script>
