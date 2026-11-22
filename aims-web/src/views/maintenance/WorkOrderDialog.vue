<template>
  <el-dialog v-model="open" :title="order ? t('common.edit') + ' #' + order.id : t('mt.newOrder')" width="560px" @open="reset">
    <el-form ref="formRef" :model="form" :rules="rules" label-width="90px">
      <el-form-item :label="t('kb.title')" prop="title"><el-input v-model.trim="form.title" /></el-form-item>
      <el-form-item :label="t('dev.code')"><DevicePicker v-model="form.device_id" /></el-form-item>
      <el-form-item :label="t('mt.type')">
        <el-select v-model="form.order_type" style="width: 100%"><el-option v-for="x in ['corrective', 'preventive', 'calibration', 'inspection']" :key="x" :value="x" :label="t('mt.types.' + x)" /></el-select>
      </el-form-item>
      <el-form-item :label="t('mt.priority')">
        <el-radio-group v-model="form.priority"><el-radio-button v-for="p in ['low', 'medium', 'high', 'urgent']" :key="p" :value="p">{{ t('mt.pr.' + p) }}</el-radio-button></el-radio-group>
      </el-form-item>
      <el-form-item :label="t('mt.due')"><el-date-picker v-model="form.due_date" type="date" value-format="YYYY-MM-DD" style="width: 100%" /></el-form-item>
      <el-form-item v-if="!order" :label="t('mt.desc')"><el-input v-model="form.description" type="textarea" :rows="3" /></el-form-item>
      <el-alert v-if="form.diagnosis_id" type="info" :title="t('mt.fromDiag', [form.diagnosis_id])" :closable="false" />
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
import { maintApi } from '@/api/maintenance'
import type { WorkOrder } from '@/api/types3'
import { useAuthStore } from '@/stores/auth'
import DevicePicker from '@/components/DevicePicker.vue'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ order: WorkOrder | null; preset?: Record<string, unknown> }>()
const emit = defineEmits<{ saved: [] }>()
const { t } = useI18n()
const auth = useAuthStore()
const formRef = ref<FormInstance>(), saving = ref(false)
const blank = () => ({ title: '', device_id: null as number | null, order_type: 'corrective', priority: 'medium', due_date: null as string | null, description: '', diagnosis_id: null as number | null, alarm_id: null as number | null })
const form = reactive(blank())
const rules: FormRules = { title: [{ required: true, message: () => t('common.required') }] }
function reset() {
  Object.assign(form, blank(), props.order ? { ...props.order } : { ...(props.preset ?? {}) })
  if (!props.order && form.diagnosis_id && !form.title) form.title = t('mt.diagTitle', [form.diagnosis_id])
  formRef.value?.clearValidate()
}
async function save() {
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    if (props.order) await maintApi.updateOrder(props.order.id, { title: form.title, order_type: form.order_type, priority: form.priority, due_date: form.due_date })
    else await maintApi.createOrder({
      title: form.title, device_id: form.device_id, order_type: form.order_type, priority: form.priority, status: 'open', due_date: form.due_date,
      description: form.description || null, diagnosis_id: form.diagnosis_id, alarm_id: form.alarm_id, created_by: auth.user?.id,
    } as any)
    ElMessage.success(t('common.saved')); emit('saved'); open.value = false
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>
