<template>
  <el-row :gutter="16">
    <el-col :lg="8" :span="24">
      <el-card :header="t('mt.pdf')">
        <el-form label-position="top">
          <el-form-item :label="t('dev.component') + '（' + t('mt.optional') + '）'"><el-input v-model.trim="component" :placeholder="t('mt.pdfCompPh')" /></el-form-item>
        </el-form>
        <el-upload drag :auto-upload="false" :show-file-list="false" accept=".pdf" :on-change="onPick" :disabled="busy">
          <div class="el-upload__text">{{ t('mt.pdfDrop') }}</div>
        </el-upload>
        <el-progress v-if="busy" :percentage="100" indeterminate :show-text="false" class="mt" />
        <el-alert v-if="res" type="info" :title="res.note" :closable="false" class="mt" />
      </el-card>
    </el-col>
    <el-col :lg="16" :span="24">
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <template v-if="res">
        <el-descriptions :column="4" border size="small" class="mb" :title="res.filename">
          <el-descriptions-item :label="t('mt.pdfPages')">{{ res.pages }}</el-descriptions-item>
          <el-descriptions-item :label="t('mt.pdfLines')">{{ res.line_count }}</el-descriptions-item>
          <el-descriptions-item :label="t('mt.pdfCodes')">{{ res.codes.length }}</el-descriptions-item>
          <el-descriptions-item :label="t('mt.pdfHits')">{{ res.patterns.length }}</el-descriptions-item>
        </el-descriptions>
        <el-alert v-for="(w, i) in res.warnings" :key="i" type="warning" :title="w" :closable="false" class="mb" />

        <el-card v-if="res.diagnosis_suggestions.length" :header="t('mt.pdfSuggest')" class="mb">
          <div v-for="(s, i) in res.diagnosis_suggestions" :key="i" class="sug">
            <el-tag size="small">{{ s.trigger }}</el-tag>
            <b class="ml">{{ s.rule.diagnosis ?? s.rule.name ?? '—' }}</b>
            <span v-if="s.rule.confidence != null" class="sub ml">{{ Math.round(Number(s.rule.confidence) * 100) }}%</span>
            <div v-if="s.rule.recommendation" class="sub pre">{{ s.rule.recommendation }}</div>
          </div>
        </el-card>

        <el-card v-if="Object.keys(res.keyword_counts).length" :header="t('mt.pdfKeywords')" class="mb">
          <el-tag v-for="(n, kw) in res.keyword_counts" :key="kw" class="kw" type="warning">{{ kw }} × {{ n }}</el-tag>
          <div v-if="res.codes.length" class="mt"><span class="sub">{{ t('mt.pdfCodes') }}：</span><el-tag v-for="c in res.codes" :key="c" size="small" class="kw" type="danger">{{ c }}</el-tag></div>
          <div v-if="res.tags.length" class="mt"><span class="sub">TAG：</span><el-tag v-for="c in res.tags" :key="c" size="small" class="kw">{{ c }}</el-tag></div>
        </el-card>

        <el-card :header="t('mt.pdfLinesHit', [res.patterns.length])" class="mb">
          <el-table v-cards :data="res.patterns" size="small" max-height="360">
            <el-table-column prop="line" :label="t('mt.pdfLine')" min-width="320" show-overflow-tooltip />
            <el-table-column :label="t('mt.pdfKw')" width="160"><template #default="{ row }">{{ row.keywords.join(', ') }}</template></el-table-column>
            <el-table-column :label="t('alarm.value')" width="140"><template #default="{ row }">{{ row.values.join(', ') }}</template></el-table-column>
          </el-table>
        </el-card>

        <el-collapse><el-collapse-item :title="t('mt.pdfText', [res.chars])"><div class="pre raw">{{ res.text_excerpt }}</div></el-collapse-item></el-collapse>
      </template>
      <el-empty v-else :description="t('mt.pdfEmpty')" />
    </el-col>
  </el-row>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useI18n } from 'vue-i18n'
import type { UploadFile } from 'element-plus'
import { http } from '@/api/http'
import { qs } from '@/api/devices'

// 与后端 app/services/fault_pdf.py analyze_pdf 的返回一致
interface FaultPdfResult {
  ok: boolean; filename: string; pages: number; chars: number; text_excerpt: string; line_count: number
  patterns: { line: string; keywords: string[]; codes: string[]; values: string[] }[]
  values: { value: number; unit: string }[]; tags: string[]; codes: string[]
  keyword_counts: Record<string, number>
  diagnosis_suggestions: { trigger: string; rule: Record<string, any> }[]
  warnings: string[]; note: string
}

const { t } = useI18n()
const component = ref('')
const busy = ref(false), error = ref('')
const res = ref<FaultPdfResult | null>(null)
async function onPick(uf: UploadFile) {
  const f = uf.raw
  if (!f) return
  if (!f.name.toLowerCase().endsWith('.pdf')) { error.value = t('import.errType', ['.pdf']); return }
  if (f.size > 50 * 1024 * 1024) { error.value = t('import.errSize', [50]); return }
  busy.value = true; error.value = ''; res.value = null
  try { res.value = await http.upload<FaultPdfResult>('/maintenance/fault-pdf/analyze' + qs({ component_name: component.value }), f, {}, { timeout: 180000 }) }
  catch (e: any) { error.value = e.message } finally { busy.value = false }
}
</script>

<style scoped>
.mb { margin-bottom: 12px; } .mt { margin-top: 10px; } .ml { margin-left: 6px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.6; }
.raw { font-size: 12px; max-height: 360px; overflow: auto; }
.sug { padding: 6px 0; border-bottom: 1px dashed var(--el-border-color-lighter); }
.kw { margin: 0 6px 6px 0; }
</style>
