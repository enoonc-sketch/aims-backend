<template>
  <el-dialog v-model="open" :title="record ? t('common.edit') : t('calib.new')" width="600px" @open="reset">
    <el-form ref="formRef" :model="form" :rules="rules" label-width="110px">
      <el-row :gutter="12">
        <el-col :span="12">
          <el-form-item :label="t('dev.component')">
            <el-select v-model="form.component_name" clearable allow-create filterable style="width: 100%">
              <el-option v-for="c in components" :key="c" :value="c" />
            </el-select>
          </el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.time')">
            <el-date-picker v-model="form.calibrated_at" type="datetime" value-format="YYYY-MM-DDTHH:mm:ss" style="width: 100%" />
          </el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.gas')"><el-input v-model.trim="form.calibration_gas" /></el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.gasBatch')"><el-input v-model.trim="form.gas_batch" /></el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.gasConc')"><el-input-number v-model="form.gas_concentration" :controls="false" style="width: 100%" /></el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.gasExpires')" prop="gas_expires_at">
            <el-date-picker v-model="form.gas_expires_at" type="date" value-format="YYYY-MM-DD" style="width: 100%" data-testid="cal-gas-expires" />
          </el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.devBefore')"><el-input-number v-model="form.deviation_before" :controls="false" :precision="4" style="width: 100%" /></el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.devAfter')"><el-input-number v-model="form.deviation_after" :controls="false" :precision="4" style="width: 100%" data-testid="cal-dev-after" /></el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.result')" prop="result">
            <el-select v-model="form.result" style="width: 100%">
              <el-option v-for="r in ['pass', 'adjusted', 'fail']" :key="r" :value="r" :label="t('calib.res.' + r)" />
            </el-select>
          </el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.nextDue')">
            <el-date-picker v-model="form.next_due" type="date" value-format="YYYY-MM-DD" style="width: 100%" />
          </el-form-item>
        </el-col>
        <el-col :span="12">
          <el-form-item :label="t('calib.operator')"><el-input v-model.trim="form.operator" /></el-form-item>
        </el-col>
        <el-col :span="24">
          <el-form-item :label="t('calib.notes')"><el-input v-model="form.notes" type="textarea" :rows="2" /></el-form-item>
        </el-col>
      </el-row>
    </el-form>
    <template #footer>
      <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" data-testid="cal-save" @click="save">{{ t('common.save') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, type FormInstance, type FormRules } from 'element-plus'
import { calibrationApi } from '@/api/calibration'
import type { CalibrationCreate, CalibrationRecord } from '@/api/types'
import { useAuthStore } from '@/stores/auth'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ deviceId: number | null; components: string[]; record: CalibrationRecord | null }>()
const emit = defineEmits<{ saved: [] }>()
const { t } = useI18n()
const auth = useAuthStore()
const formRef = ref<FormInstance>()
const saving = ref(false)

type Form = Omit<CalibrationCreate, 'device_id'>
const blank = (): Form => ({
  component_name: null, calibrated_at: null, calibration_gas: null, gas_batch: null, gas_concentration: null,
  gas_expires_at: null, deviation_before: null, deviation_after: null, deviation: null, result: 'pass',
  operator: null, notes: null, next_due: null,
})
const form = reactive<Form>(blank())
const today = () => new Date().toISOString().slice(0, 10)
const rules: FormRules = {
  result: [{ required: true, message: () => t('common.required') }],
  // 后端会对过期标气返回 400，这里先在前端拦一次
  gas_expires_at: [{ validator: (_r, v, cb) => (!v || v >= today() ? cb() : cb(new Error(t('calib.gasExpired')))), trigger: 'change' }],
}
function reset() {
  Object.assign(form, blank(), props.record ? { ...props.record } : { operator: auth.user?.full_name || auth.user?.username || null })
  delete (form as any).id
  delete (form as any).device_id
  formRef.value?.clearValidate()
}
async function save() {
  if (!props.deviceId) return
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    const body = Object.fromEntries(Object.entries(form).filter(([, v]) => v !== '' && v !== undefined)) as Form
    if (props.record) await calibrationApi.update(props.record.id, body)
    else await calibrationApi.create({ ...body, device_id: props.deviceId })
    ElMessage.success(t('common.saved'))
    emit('saved')
    open.value = false
  } catch (e: any) {
    ElMessage.error(e.message)
  } finally {
    saving.value = false
  }
}
</script>
