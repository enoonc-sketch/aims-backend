<template>
  <div>
    <el-upload drag :auto-upload="false" :show-file-list="false" :accept="accept" :on-change="onPick" :disabled="busy">
      <div class="el-upload__text">{{ t('import.drop') }} <em>{{ t('import.click') }}</em></div>
      <template #tip>
        <div class="tip">
          {{ t('import.tip', [maxMb]) }}
          <el-button v-if="templatePath" link type="primary" @click.stop="downloadFile(templatePath!, templateName)">
            {{ t('import.template') }}
          </el-button>
        </div>
      </template>
    </el-upload>
    <el-progress v-if="busy" :percentage="100" :indeterminate="true" :show-text="false" class="mt" />
    <el-alert v-if="error" type="error" :title="error" :closable="false" show-icon class="mt" />
    <template v-if="result">
      <el-alert :type="result.status === 'done' ? 'success' : 'error'" :closable="false" show-icon class="mt"
        :title="t('import.result', [result.file_name, result.row_count, result.inserted, result.updated, result.skipped])" />
      <el-descriptions v-if="Object.keys(result.columns_detected).length" :column="3" size="small" border class="mt" :title="t('import.columns')">
        <el-descriptions-item v-for="(col, field) in result.columns_detected" :key="field" :label="String(field)">{{ col }}</el-descriptions-item>
      </el-descriptions>
      <ul v-if="result.warnings.length" class="warn">
        <li v-for="(w, i) in result.warnings.slice(0, 50)" :key="i">{{ w }}</li>
        <li v-if="result.warnings.length > 50">… +{{ result.warnings.length - 50 }}</li>
      </ul>
    </template>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
import type { UploadFile } from 'element-plus'
import type { TableImportResult } from '@/api/types'
import { downloadFile } from '@/api/download'

/** 通用表格导入（替代 aimsPrecheckFile / handleTableImport / renderImportResult） */
const props = withDefaults(defineProps<{
  upload: (f: File) => Promise<TableImportResult>
  templatePath?: string
  templateName?: string
  accept?: string
  maxMb?: number
}>(), { accept: '.csv,.xlsx,.xls', maxMb: 50, templateName: 'template.xlsx' })
const emit = defineEmits<{ done: [TableImportResult] }>()
const { t } = useI18n()
const busy = ref(false)
const error = ref('')
const result = ref<TableImportResult | null>(null)

function precheck(f: File): string {
  const ext = '.' + (f.name.split('.').pop() || '').toLowerCase()
  if (!props.accept.split(',').includes(ext)) return t('import.errType', [props.accept])
  if (f.size === 0) return t('import.errEmpty')
  if (f.size > props.maxMb * 1024 * 1024) return t('import.errSize', [props.maxMb])
  return ''
}
async function onPick(uf: Pick<UploadFile, 'raw' | 'name'>) {
  const f = uf.raw
  if (!f || busy.value) return
  error.value = precheck(f)
  result.value = null
  if (error.value) return
  busy.value = true
  try {
    result.value = await props.upload(f)
    emit('done', result.value)
  } catch (e: any) {
    error.value = e?.message || String(e)
  } finally {
    busy.value = false
  }
}
defineExpose({ onPick })
</script>

<style scoped>
.tip { font-size: 12px; color: var(--el-text-color-secondary); }
.mt { margin-top: 10px; }
.warn { max-height: 160px; overflow: auto; font-size: 12px; color: var(--el-color-warning-dark-2); }
</style>
