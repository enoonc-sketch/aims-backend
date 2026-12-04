<template>
  <el-dialog v-model="open" :title="title" width="520px" :close-on-click-modal="false">
    <el-alert type="warning" :title="t('gw.keyOnce')" :closable="false" show-icon />
    <el-input :model-value="secret" readonly class="mt">
      <template #append><el-button @click="copy">{{ t('common.copy') }}</el-button></template>
    </el-input>
    <template #footer><el-button type="primary" @click="open = false">{{ t('common.done') }}</el-button></template>
  </el-dialog>
</template>

<script setup lang="ts">
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
const open = defineModel<boolean>({ default: false })
const props = defineProps<{ title: string; secret: string }>()
const { t } = useI18n()
async function copy() {
  try { await navigator.clipboard.writeText(props.secret); ElMessage.success(t('common.copied')) } catch { ElMessage.warning(t('common.copyFail')) }
}
</script>

<style scoped>.mt { margin-top: 12px; }</style>
