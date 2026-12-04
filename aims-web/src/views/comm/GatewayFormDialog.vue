<template>
  <el-dialog v-model="open" :title="gateway ? t('common.edit') + ' · ' + gateway.gateway_code : t('gw.add')" width="500px" @open="reset">
    <el-form ref="formRef" :model="form" :rules="rules" label-width="90px">
      <el-form-item :label="t('gw.code')" prop="gateway_code"><el-input v-model.trim="form.gateway_code" :disabled="!!gateway" /></el-form-item>
      <el-form-item :label="t('dev.name')" prop="name"><el-input v-model.trim="form.name" /></el-form-item>
      <el-form-item :label="t('dev.protocol')">
        <el-select v-model="form.protocol" allow-create filterable style="width: 100%">
          <el-option v-for="p in ['MQTT', 'Modbus TCP', 'OPC UA', 'HTTP']" :key="p" :value="p" />
        </el-select>
      </el-form-item>
      <el-form-item :label="t('dev.ip')"><el-input v-model.trim="form.ip_address" /></el-form-item>
      <el-form-item :label="t('gw.port')"><el-input-number v-model="form.port" :min="1" :max="65535" :controls="false" style="width: 100%" /></el-form-item>
    </el-form>
    <template #footer>
      <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" @click="save">{{ t('common.save') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, type FormInstance, type FormRules } from 'element-plus'
import { gatewaysApi } from '@/api/gateways'
import type { Gateway, GatewayCreateOut } from '@/api/types2'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ gateway: Gateway | null }>()
const emit = defineEmits<{ saved: [Gateway | GatewayCreateOut] }>()
const { t } = useI18n()
const formRef = ref<FormInstance>()
const saving = ref(false)
const blank = () => ({ gateway_code: '', name: '', protocol: 'MQTT', ip_address: '', port: null as number | null })
const form = reactive(blank())
const rules: FormRules = {
  gateway_code: [{ required: true, message: () => t('common.required') }],
  name: [{ required: true, message: () => t('common.required') }],
}
function reset() {
  Object.assign(form, blank(), props.gateway ? { ...props.gateway, ip_address: props.gateway.ip_address ?? '' } : {})
  formRef.value?.clearValidate()
}
async function save() {
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    const body = { name: form.name, protocol: form.protocol, ip_address: form.ip_address || null, port: form.port }
    const g = props.gateway ? await gatewaysApi.update(props.gateway.id, body) : await gatewaysApi.create({ ...body, gateway_code: form.gateway_code })
    ElMessage.success(t('common.saved')); emit('saved', g); open.value = false
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>
