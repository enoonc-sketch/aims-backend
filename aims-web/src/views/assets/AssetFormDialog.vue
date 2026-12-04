<template>
  <el-dialog v-model="open" :title="asset ? t('common.edit') + ' · ' + asset.asset_code : t('asset.add')" width="520px" @open="reset">
    <el-form ref="formRef" :model="form" :rules="rules" label-width="100px">
      <el-form-item :label="t('asset.code')" prop="asset_code"><el-input v-model.trim="form.asset_code" :disabled="!!asset" /></el-form-item>
      <el-form-item :label="t('dev.name')" prop="name"><el-input v-model.trim="form.name" /></el-form-item>
      <el-form-item :label="t('asset.category')"><el-input v-model.trim="form.category" /></el-form-item>
      <el-form-item :label="t('dev.status')">
        <el-select v-model="form.status" style="width: 100%">
          <el-option v-for="s in ['in_use', 'idle', 'scrapped']" :key="s" :value="s" :label="t('asset.st.' + s)" />
        </el-select>
      </el-form-item>
      <template v-if="!asset">
        <el-form-item :label="t('asset.device')"><DevicePicker v-model="form.device_id" /></el-form-item>
        <el-form-item :label="t('asset.purchaseDate')"><el-date-picker v-model="form.purchase_date" type="date" value-format="YYYY-MM-DD" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('asset.purchaseValue')"><el-input-number v-model="form.purchase_value" :min="0" :controls="false" style="width: 100%" /></el-form-item>
        <el-form-item :label="t('asset.years')"><el-input-number v-model="form.depreciation_years" :min="1" :max="50" style="width: 100%" /></el-form-item>
      </template>
      <el-form-item v-else :label="t('asset.currentValue')"><el-input-number v-model="form.current_value" :min="0" :controls="false" style="width: 100%" /></el-form-item>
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
import { assetsApi } from '@/api/assets'
import type { Asset } from '@/api/types2'
import DevicePicker from '@/components/DevicePicker.vue'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ asset: Asset | null }>()
const emit = defineEmits<{ saved: [] }>()
const { t } = useI18n()
const formRef = ref<FormInstance>()
const saving = ref(false)
const blank = () => ({
  asset_code: '', name: '', category: '', status: 'in_use', device_id: null as number | null,
  purchase_date: null as string | null, purchase_value: null as number | null, depreciation_years: 10, current_value: null as number | null,
})
const form = reactive(blank())
const rules: FormRules = { asset_code: [{ required: true, message: () => t('common.required') }], name: [{ required: true, message: () => t('common.required') }] }
function reset() { Object.assign(form, blank(), props.asset ? { ...props.asset, category: props.asset.category ?? '' } : {}); formRef.value?.clearValidate() }
async function save() {
  if (!(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    if (props.asset) await assetsApi.update(props.asset.id, { name: form.name, category: form.category || null, status: form.status, current_value: form.current_value })
    else await assetsApi.create({
      asset_code: form.asset_code, name: form.name, category: form.category || null, status: form.status, device_id: form.device_id,
      purchase_date: form.purchase_date, purchase_value: form.purchase_value, depreciation_years: form.depreciation_years,
    })
    ElMessage.success(t('common.saved')); emit('saved'); open.value = false
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>
