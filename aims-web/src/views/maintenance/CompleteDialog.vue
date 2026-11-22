<template>
  <el-dialog v-model="open" :title="t('mt.complete') + ' #' + (order?.id ?? '')" width="560px" @open="reset">
    <el-alert type="info" :title="t('mt.completeTip')" :closable="false" class="mb" />
    <el-form ref="formRef" :model="form" :rules="rules" label-width="100px">
      <el-form-item :label="t('mt.action')" prop="action_taken"><el-input v-model="form.action_taken" type="textarea" :rows="3" /></el-form-item>
      <el-form-item :label="t('mt.outcome')">
        <el-select v-model="form.outcome" style="width: 100%"><el-option v-for="o in outcomes" :key="o" :value="o" :label="t('mt.oc.' + o)" /></el-select>
      </el-form-item>
      <el-form-item :label="t('mt.rootCause')"><el-input v-model="form.root_cause" /></el-form-item>
      <el-form-item :label="t('mt.partsUsed')"><el-input v-model="form.parts_used" /></el-form-item>
      <el-form-item :label="t('mt.cost')"><el-input-number v-model="form.cost" :min="0" :controls="false" style="width: 100%" /></el-form-item>
      <el-form-item v-if="order?.diagnosis_id" :label="t('mt.verdict')">
        <el-radio-group v-model="form.diagnosis_verdict">
          <el-radio-button v-for="v in ['correct', 'partially_correct', 'incorrect']" :key="v" :value="v">{{ t('mt.vd.' + v) }}</el-radio-button>
        </el-radio-group>
      </el-form-item>
    </el-form>
    <template #footer>
      <el-button @click="open = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" @click="save">{{ t('mt.complete') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElNotification, type FormInstance, type FormRules } from 'element-plus'
import { maintApi } from '@/api/maintenance'
import type { Outcome, WorkOrder, WorkOrderComplete } from '@/api/types3'

const open = defineModel<boolean>({ default: false })
const props = defineProps<{ order: WorkOrder | null }>()
const emit = defineEmits<{ saved: [] }>()
const { t } = useI18n()
const outcomes: Outcome[] = ['fixed', 'partially_fixed', 'not_fixed', 'no_fault_found']
const formRef = ref<FormInstance>(), saving = ref(false)
const blank = (): WorkOrderComplete => ({ action_taken: '', outcome: 'fixed', root_cause: '', parts_used: '', cost: null, diagnosis_verdict: null })
const form = reactive<WorkOrderComplete>(blank())
const rules: FormRules = { action_taken: [{ required: true, message: () => t('common.required') }] }
function reset() { Object.assign(form, blank()); formRef.value?.clearValidate() }
async function save() {
  if (!props.order || !(await formRef.value?.validate().catch(() => false))) return
  saving.value = true
  try {
    const body = Object.fromEntries(Object.entries(form).filter(([, v]) => v !== '' && v !== null)) as unknown as WorkOrderComplete
    const r = await maintApi.completeOrder(props.order.id, body)
    // 闭环结果：报警状态 / AI 反馈 / 沉淀到知识库
    const bits = [r.alarm_id ? t('mt.loopAlarm', [r.alarm_id, r.alarm_status ?? '']) : '', r.feedback_id ? t('mt.loopFeedback') : '', r.knowledge_document_id ? t('mt.loopKb', [r.knowledge_document_id]) : ''].filter(Boolean)
    ElNotification({ type: 'success', title: t('mt.completed'), message: bits.join('；') || undefined })
    emit('saved'); open.value = false
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>

<style scoped>.mb { margin-bottom: 12px; }</style>
