<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('kb.ask')" name="ask">
      <div class="toolbar">
        <el-input v-model="question" :placeholder="t('kb.askPh')" style="flex: 1; min-width: 300px" @keyup.enter="ask" />
        <DevicePicker v-model="deviceId" :placeholder="t('kb.anyDevice')" />
        <el-button type="primary" :loading="asking" :disabled="!question.trim()" @click="ask">{{ t('kb.askBtn') }}</el-button>
      </div>
      <el-alert v-if="askErr" type="error" :title="askErr" show-icon class="mb" />
      <el-card v-if="answer" v-loading="asking">
        <template #header>
          <div class="hdr">
            <span>{{ t('kb.answer') }}</span>
            <span>
              <el-tag :type="answer.grounded ? 'success' : 'warning'" size="small">{{ answer.grounded ? t('kb.grounded') : t('kb.ungrounded') }}</el-tag>
              <el-tag v-if="answer.live_context_used" size="small" class="ml">{{ t('kb.live') }}</el-tag>
              <span class="sub ml">{{ answer.generated_by }}</span>
            </span>
          </div>
        </template>
        <div class="pre">{{ answer.answer }}</div>
        <ul v-if="answer.notes.length" class="sub"><li v-for="(n, i) in answer.notes" :key="i">{{ n }}</li></ul>
        <SourceList :sources="answer.sources" />
      </el-card>
    </el-tab-pane>

    <el-tab-pane :label="t('kb.search')" name="search" lazy>
      <div class="toolbar">
        <el-input v-model="kw" :placeholder="t('kb.searchPh')" style="width: 360px" @keyup.enter="search" />
        <el-button :loading="searching" @click="search">{{ t('kb.searchBtn') }}</el-button>
      </div>
      <el-card v-for="h in hits" :key="h.chunk_id" shadow="never" class="mb">
        <div class="hdr"><b>{{ h.document_title ?? '#' + h.document_id }}</b><span class="sub">score {{ h.score.toFixed(3) }}</span></div>
        <div class="pre sub">{{ h.content }}</div>
      </el-card>
      <el-empty v-if="searched && !hits.length" :image-size="60" />
    </el-tab-pane>

    <el-tab-pane :label="t('kb.docs')" name="docs" lazy>
      <div class="toolbar">
        <el-button @click="loadDocs">{{ t('common.refresh') }}</el-button>
        <div class="grow" />
        <el-button v-can="['admin', 'maintainer']" @click="importOpen = true">{{ t('dev.import') }}</el-button>
        <el-button v-can="['admin', 'maintainer']" type="primary" @click="newOpen = true">{{ t('kb.newDoc') }}</el-button>
      </div>
      <el-table v-cards v-loading="docsLoading" :data="docs" border stripe @expand-change="onExpand">
        <el-table-column type="expand">
          <template #default="{ row }">
            <div v-loading="chunkLoading[row.id]" class="chunks">
              <div v-for="c in chunks[row.id] ?? []" :key="c.id" class="chunk"><span class="sub">#{{ c.chunk_index }}</span> {{ c.content }}</div>
              <el-empty v-if="(chunks[row.id] ?? []).length === 0 && !chunkLoading[row.id]" :image-size="40" :description="t('kb.noChunks')" />
            </div>
          </template>
        </el-table-column>
        <el-table-column prop="title" :label="t('kb.title')" min-width="240" />
        <el-table-column prop="doc_type" :label="t('kb.type')" width="120" />
        <el-table-column prop="status" :label="t('dev.status')" width="100" />
        <el-table-column :label="t('alarm.time')" width="170"><template #default="{ row }">{{ fmtTime(row.created_at) }}</template></el-table-column>
        <el-table-column :label="t('common.actions')" width="90">
          <template #default="{ row }"><el-button v-can="'deleteData'" link type="danger" @click="removeDoc(row)">{{ t('common.delete') }}</el-button></template>
        </el-table-column>
      </el-table>
    </el-tab-pane>
  </el-tabs>

  <el-dialog v-model="importOpen" :title="t('dev.import')" width="600px">
    <FileImport :upload="knowledgeApi.importFile" :template-path="knowledgeApi.templateUrl" template-name="knowledge_template.xlsx" @done="loadDocs" />
  </el-dialog>

  <el-dialog v-model="newOpen" :title="t('kb.newDoc')" width="640px">
    <el-form label-width="80px">
      <el-form-item :label="t('kb.title')" required><el-input v-model.trim="nd.title" /></el-form-item>
      <el-form-item :label="t('kb.type')"><el-select v-model="nd.doc_type" allow-create filterable style="width: 100%"><el-option v-for="x in ['manual', 'sop', 'case', 'faq']" :key="x" :value="x" :label="t('kb.types.' + x)" /></el-select></el-form-item>
      <el-form-item :label="t('kb.content')"><el-input v-model="nd.content" type="textarea" :rows="10" :placeholder="t('kb.contentPh')" /></el-form-item>
      <div class="sub">{{ t('kb.chunkTip', [chunksOf(nd.content).length]) }}</div>
    </el-form>
    <template #footer>
      <el-button @click="newOpen = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="saving" :disabled="!nd.title" @click="saveDoc">{{ t('common.save') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { knowledgeApi } from '@/api/knowledge'
import type { KnowledgeAsk, KnowledgeChunk, KnowledgeDoc, KnowledgeHit } from '@/api/types3'
import { fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'
import FileImport from '@/components/FileImport.vue'
import SourceList from '@/components/SourceList.vue'

const { t, locale } = useI18n()
const tab = ref('ask')

// 问答（对应旧版 askRAG）
const question = ref('')
const deviceId = ref<number | null>(null)
const asking = ref(false), askErr = ref('')
const answer = ref<KnowledgeAsk | null>(null)
async function ask() {
  if (!question.value.trim()) return
  asking.value = true; askErr.value = ''
  try { answer.value = await knowledgeApi.ask(question.value.trim(), deviceId.value, locale.value) } catch (e: any) { askErr.value = e.message } finally { asking.value = false }
}

// 检索（对应旧版 searchKB）
const kw = ref(''), hits = ref<KnowledgeHit[]>([]), searching = ref(false), searched = ref(false)
async function search() {
  if (!kw.value.trim()) return
  searching.value = true
  try { hits.value = await knowledgeApi.search(kw.value.trim(), 20); searched.value = true } catch (e: any) { ElMessage.error(e.message) } finally { searching.value = false }
}

// 文档
const docs = ref<KnowledgeDoc[]>([]), docsLoading = ref(false)
const chunks = reactive<Record<number, KnowledgeChunk[]>>({}), chunkLoading = reactive<Record<number, boolean>>({})
async function loadDocs() { docsLoading.value = true; try { docs.value = await knowledgeApi.docs() } catch (e: any) { ElMessage.error(e.message) } finally { docsLoading.value = false } }
watch(tab, v => v === 'docs' && !docs.value.length && loadDocs())
async function onExpand(row: KnowledgeDoc) {
  if (chunks[row.id]) return
  chunkLoading[row.id] = true
  try { chunks[row.id] = await knowledgeApi.chunks(row.id) } catch (e: any) { ElMessage.error(e.message) } finally { chunkLoading[row.id] = false }
}
async function removeDoc(d: KnowledgeDoc) {
  await ElMessageBox.confirm(t('kb.confirmDelete', [d.title]), t('common.delete'), { type: 'warning' })
  try { await knowledgeApi.removeDoc(d.id); ElMessage.success(t('common.deleted')); loadDocs() } catch (e: any) { ElMessage.error(e.message) }
}
const importOpen = ref(false)

// 新建文档：按空行分段，逐段写入（后端写入时生成向量）
const newOpen = ref(false), saving = ref(false)
const nd = reactive({ title: '', doc_type: 'manual', content: '' })
const chunksOf = (s: string) => s.split(/\n\s*\n/).map(x => x.trim()).filter(Boolean).flatMap(p => (p.length > 1200 ? p.match(/[\s\S]{1,1000}/g) ?? [] : [p]))
async function saveDoc() {
  saving.value = true
  try {
    const d = await knowledgeApi.createDoc({ title: nd.title, doc_type: nd.doc_type })
    const parts = chunksOf(nd.content)
    for (let i = 0; i < parts.length; i++) await knowledgeApi.addChunk(d.id, i, parts[i])
    ElMessage.success(t('common.saved')); newOpen.value = false
    Object.assign(nd, { title: '', doc_type: 'manual', content: '' }); loadDocs()
  } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.ml { margin-left: 6px; }
.chunks { padding: 0 24px; max-height: 360px; overflow: auto; }
.chunk { padding: 6px 0; border-bottom: 1px dashed var(--el-border-color-lighter); white-space: pre-wrap; }
</style>
