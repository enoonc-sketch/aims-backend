<template>
  <el-tabs v-model="tab">
    <el-tab-pane :label="t('tpl.browse')" name="browse">
      <div class="toolbar">
        <el-input v-model="kw" :placeholder="t('tpl.search')" clearable style="width: 220px" @keyup.enter="load" @clear="load" />
        <el-select v-model="category" clearable :placeholder="t('tpl.category')" style="width: 160px" @change="load"><el-option v-for="c in categories" :key="c" :value="c" /></el-select>
        <el-select v-model="source" clearable :placeholder="t('tpl.source')" style="width: 120px" @change="load">
          <el-option v-for="s in ['system', 'custom', 'imported']" :key="s" :value="s" :label="t('tpl.src.' + s)" />
        </el-select>
        <el-checkbox v-model="favOnly" @change="load">{{ t('tpl.favOnly') }}</el-checkbox>
        <div class="grow" />
        <el-button :loading="exporting" @click="exportCustom">{{ t('tpl.exportCustom') }}</el-button>
        <el-button type="primary" @click="openEditor()">{{ t('tpl.new') }}</el-button>
      </div>
      <el-table v-cards v-loading="loading" :data="rows" border stripe highlight-current-row height="calc(100vh - 240px)" @row-click="showDetail">
        <el-table-column width="40"><template #default="{ row }"><span class="star" role="button" tabindex="0" :aria-label="t('tpl.favOnly')" :aria-pressed="row.is_favorite" @click.stop="toggleFav(row)" @keydown.enter.stop="toggleFav(row)">{{ row.is_favorite ? '★' : '☆' }}</span></template></el-table-column>
        <el-table-column prop="name" :label="t('dev.name')" min-width="200">
          <template #default="{ row }">{{ row.name }} <el-tag v-if="row.is_default" size="small" type="success">{{ t('tpl.default') }}</el-tag></template>
        </el-table-column>
        <el-table-column prop="category" :label="t('tpl.category')" width="130" />
        <el-table-column :label="t('tpl.source')" width="90"><template #default="{ row }">{{ t('tpl.src.' + row.source, row.source) }}</template></el-table-column>
        <el-table-column prop="current_version" label="v" width="60" />
        <el-table-column prop="description" :label="t('tpl.desc')" min-width="200" show-overflow-tooltip />
        <el-table-column :label="t('tpl.lastUsed')" width="160"><template #default="{ row }">{{ fmtTime(row.last_used_at) }}</template></el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('tpl.import')" name="import" lazy>
      <el-alert type="info" :title="t('tpl.importTip')" :closable="false" class="mb" />
      <el-upload drag multiple :auto-upload="false" accept=".aimstpl,.zip" :file-list="files" :on-change="(_f: any, l: any) => (files = l)" :on-remove="(_f: any, l: any) => (files = l)">
        <div class="el-upload__text">{{ t('tpl.drop') }}</div>
      </el-upload>
      <div class="toolbar mt">
        <el-button :loading="previewing" :disabled="!files.length" @click="preview">{{ t('tpl.preview') }}</el-button>
        <el-button type="primary" :loading="importing" :disabled="!previewOk" @click="confirmImport">{{ t('tpl.confirmImport', [previewOk]) }}</el-button>
      </div>
      <el-table v-cards v-if="previewRows.length" :data="previewRows" border size="small">
        <el-table-column width="40"><template #default="{ row }">{{ row.ok ? '✅' : '❌' }}</template></el-table-column>
        <el-table-column prop="filename" :label="t('data.file')" min-width="200" />
        <el-table-column :label="t('dev.name')" min-width="140"><template #default="{ row }">{{ row.manifest?.name ?? '—' }}</template></el-table-column>
        <el-table-column :label="t('tpl.category')" width="120"><template #default="{ row }">{{ row.manifest?.category ?? '—' }}</template></el-table-column>
        <el-table-column :label="t('tpl.issues')" min-width="240">
          <template #default="{ row }">
            <span v-if="row.error" class="err">{{ row.error }}</span>
            <span v-if="row.conflicts?.length" class="warn">{{ t('tpl.conflicts', [row.conflicts.length]) }} </span>
            <span v-if="row.missing_dependencies?.length" class="warn">{{ t('tpl.missing', [row.missing_dependencies.join(', ')]) }} </span>
            <span v-if="row.scripts && Object.keys(row.scripts).length" class="warn">{{ t('tpl.scripts') }}</span>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('tpl.logs')" name="logs" lazy>
      <el-table v-cards :data="logs" border size="small">
        <el-table-column v-for="c in logCols" :key="c" :prop="c" :label="c" show-overflow-tooltip />
      </el-table>
    </el-tab-pane>
  </el-tabs>

  <el-drawer v-model="detailOpen" :title="detail?.name ?? ''" size="55%">
    <div v-if="detail" v-loading="detailLoading">
      <div class="toolbar">
        <el-button type="primary" :disabled="!applicable" @click="applyOpen = true">{{ t('tpl.apply') }}</el-button>
        <el-button @click="dup">{{ t('tpl.dup') }}</el-button>
        <el-button @click="downloadFile(tplApi.exportUrl(detail.id), detail.name + '.aimstpl')">{{ t('common.export') }}</el-button>
        <el-button v-if="detail.source !== 'system'" @click="openEditor(detail)">{{ t('common.edit') }}</el-button>
        <el-button v-if="!detail.is_default" @click="setDefault">{{ t('tpl.setDefault') }}</el-button>
        <el-button v-if="detail.source !== 'system'" type="danger" @click="remove">{{ t('common.delete') }}</el-button>
      </div>
      <el-alert v-if="!applicable" type="info" :title="t('tpl.notApplicable')" :closable="false" class="mb" />
      <el-alert v-if="detail.scripts_enabled" type="warning" :title="t('tpl.scriptsOn')" :closable="false" class="mb" />
      <el-descriptions :column="2" size="small" border class="mb">
        <el-descriptions-item :label="t('tpl.category')">{{ detail.category }}</el-descriptions-item>
        <el-descriptions-item :label="t('tpl.author')">{{ detail.author ?? '—' }}</el-descriptions-item>
        <el-descriptions-item :label="t('tpl.tags')">{{ (detail.tags ?? []).join(', ') || '—' }}</el-descriptions-item>
        <el-descriptions-item label="UID">{{ detail.template_uid }}</el-descriptions-item>
        <el-descriptions-item :label="t('tpl.desc')" :span="2">{{ detail.description ?? '—' }}</el-descriptions-item>
      </el-descriptions>
      <el-collapse>
        <el-collapse-item v-if="detail.readme" title="README"><div class="pre">{{ detail.readme }}</div></el-collapse-item>
        <el-collapse-item :title="t('tpl.content')"><pre class="raw">{{ JSON.stringify(detail.content, null, 2) }}</pre></el-collapse-item>
        <el-collapse-item :title="t('tpl.versions', [detail.versions.length])">
          <div v-for="v in [...detail.versions].reverse()" :key="v" class="ver">
            <b>v{{ v }}</b><el-tag v-if="v === detail.current_version" size="small" type="success">{{ t('tpl.current') }}</el-tag>
            <el-button v-else link type="primary" @click="restore(v)">{{ t('tpl.restore') }}</el-button>
            <el-button v-if="v !== detail.current_version" link @click="showDiff(v)">{{ t('tpl.diff') }}</el-button>
          </div>
          <pre v-if="diffText" class="raw">{{ diffText }}</pre>
        </el-collapse-item>
      </el-collapse>
    </div>
  </el-drawer>

  <el-dialog v-model="applyOpen" :title="t('tpl.apply')" width="460px">
    <el-form label-width="100px">
      <el-form-item :label="t('dev.code')"><DevicePicker v-model="ap.device_id" /></el-form-item>
      <el-form-item :label="t('tpl.count')"><el-input-number v-model="ap.count" :min="1" :max="500" /></el-form-item>
      <el-form-item :label="t('tpl.startIndex')"><el-input-number v-model="ap.start_index" :min="1" /></el-form-item>
    </el-form>
    <el-alert v-if="applyResult" type="success" :closable="false"><pre class="raw">{{ JSON.stringify(applyResult, null, 2) }}</pre></el-alert>
    <template #footer>
      <el-button @click="applyOpen = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :loading="applying" @click="apply">{{ t('tpl.apply') }}</el-button>
    </template>
  </el-dialog>

  <el-dialog v-model="editorOpen" :title="editing ? t('common.edit') : t('tpl.new')" width="720px">
    <el-form label-width="80px">
      <el-form-item :label="t('dev.name')" required><el-input v-model.trim="ed.name" /></el-form-item>
      <el-form-item :label="t('tpl.category')" required><el-select v-model="ed.category" style="width: 100%"><el-option v-for="c in categories" :key="c" :value="c" /></el-select></el-form-item>
      <el-form-item :label="t('tpl.desc')"><el-input v-model="ed.description" /></el-form-item>
      <el-form-item :label="t('tpl.tags')"><el-input v-model="ed.tags" :placeholder="t('tpl.tagsPh')" /></el-form-item>
      <el-form-item :label="t('tpl.content')"><el-input v-model="ed.content" type="textarea" :rows="12" class="mono" /><div v-if="jsonErr" class="err">{{ jsonErr }}</div></el-form-item>
      <el-form-item v-if="editing" :label="t('tpl.changelog')"><el-input v-model="ed.changelog" /></el-form-item>
    </el-form>
    <template #footer>
      <el-button @click="editorOpen = false">{{ t('common.cancel') }}</el-button>
      <el-button type="primary" :disabled="!ed.name || !ed.category || !!jsonErr" @click="saveTpl">{{ t('common.save') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox, type UploadUserFile } from 'element-plus'
import { tplApi } from '@/api/templates'
import { downloadFile, saveBlob } from '@/api/download'
import type { Template, TemplateDetail, TemplateImportPreview } from '@/api/types3'
import { fmtTime } from '@/utils/format'
import DevicePicker from '@/components/DevicePicker.vue'

const { t } = useI18n()
// 与后端 template_center._APPLICABLE 一致：只有这些分类能"一键应用"
const APPLICABLE = ['仪表管理', '在线分析仪', '气相色谱仪', '设备台账', 'TAG 点位', '通信配置', '报警配置', '资产管理', '维护管理', 'RAG 知识库']
const tab = ref('browse')
const categories = ref<string[]>([])
const kw = ref(''), category = ref(''), source = ref(''), favOnly = ref(false)
const rows = ref<Template[]>([]), loading = ref(false)
async function load() {
  loading.value = true
  try { rows.value = await tplApi.list({ q: kw.value || undefined, category: category.value || undefined, source: source.value || undefined, favorite: favOnly.value || undefined }) }
  catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
onMounted(async () => { try { categories.value = (await tplApi.categories()).categories } catch { /* 忽略 */ } ; load() })
async function toggleFav(r: Template) { try { const x = await tplApi.favorite(r.id); r.is_favorite = x.is_favorite } catch (e: any) { ElMessage.error(e.message) } }

// 详情
const detailOpen = ref(false), detail = ref<TemplateDetail | null>(null), detailLoading = ref(false), diffText = ref('')
const applicable = computed(() => !!detail.value && APPLICABLE.includes(detail.value.category))
async function showDetail(r: Template) {
  detailOpen.value = true; detailLoading.value = true; diffText.value = ''
  try { detail.value = await tplApi.get(r.id) } catch (e: any) { ElMessage.error(e.message) } finally { detailLoading.value = false }
}
const reloadDetail = async () => { if (detail.value) detail.value = await tplApi.get(detail.value.id); load() }
async function dup() { try { const d = await tplApi.duplicate(detail.value!.id); ElMessage.success(t('common.saved')); load(); showDetail(d) } catch (e: any) { ElMessage.error(e.message) } }
async function setDefault() { try { await tplApi.setDefault(detail.value!.id); reloadDetail() } catch (e: any) { ElMessage.error(e.message) } }
async function remove() {
  await ElMessageBox.confirm(t('tpl.confirmDelete', [detail.value!.name]), t('common.delete'), { type: 'warning' })
  try { await tplApi.remove(detail.value!.id); detailOpen.value = false; load() } catch (e: any) { ElMessage.error(e.message) }
}
async function restore(v: number) {
  await ElMessageBox.confirm(t('tpl.restoreConfirm', [v]), t('tpl.restore'), { type: 'warning' })
  try { await tplApi.restore(detail.value!.id, v); ElMessage.success(t('common.saved')); reloadDetail() } catch (e: any) { ElMessage.error(e.message) }
}
async function showDiff(v: number) {
  try { diffText.value = JSON.stringify(await tplApi.diff(detail.value!.id, v, detail.value!.current_version), null, 2) } catch (e: any) { ElMessage.error(e.message) }
}

// 应用
const applyOpen = ref(false), applying = ref(false), applyResult = ref<unknown>(null)
const ap = reactive({ device_id: null as number | null, count: 1, start_index: 1 })
watch(applyOpen, v => v && (applyResult.value = null))
async function apply() {
  applying.value = true
  try { const r = await tplApi.apply(detail.value!.id, ap); applyResult.value = r.result; ElMessage.success(t('tpl.applied')) } catch (e: any) { ElMessage.error(e.message) } finally { applying.value = false }
}

// 编辑器
const editorOpen = ref(false), editing = ref<TemplateDetail | null>(null)
const ed = reactive({ name: '', category: '', description: '', tags: '', content: '{}', changelog: '' })
const jsonErr = computed(() => { try { const v = JSON.parse(ed.content); return v && typeof v === 'object' && !Array.isArray(v) ? '' : t('tpl.jsonObj') } catch (e: any) { return e.message } })
function openEditor(d?: TemplateDetail) {
  editing.value = d ?? null
  Object.assign(ed, d ? { name: d.name, category: d.category, description: d.description ?? '', tags: (d.tags ?? []).join(', '), content: JSON.stringify(d.content, null, 2), changelog: '' }
    : { name: '', category: category.value || categories.value[0] || '', description: '', tags: '', content: '{}', changelog: '' })
  editorOpen.value = true
}
async function saveTpl() {
  const body = { name: ed.name, category: ed.category, description: ed.description || null, tags: ed.tags.split(/[,，]/).map(s => s.trim()).filter(Boolean), content: JSON.parse(ed.content) }
  try {
    if (editing.value) await tplApi.update(editing.value.id, { ...body, changelog: ed.changelog || undefined })
    else await tplApi.create(body)
    ElMessage.success(t('common.saved')); editorOpen.value = false
    editing.value ? reloadDetail() : load()
  } catch (e: any) { ElMessage.error(e.message) }
}

// 批量导出
const exporting = ref(false)
async function exportCustom() {
  exporting.value = true
  try { const r = await tplApi.exportBatch({ all_custom: true }); saveBlob(await r.blob(), `aims_templates_${new Date().toISOString().slice(0, 10)}.zip`) }
  catch (e: any) { ElMessage.error(e.message) } finally { exporting.value = false }
}

// 导入：先预览（confirm=false），再确认
const files = ref<UploadUserFile[]>([])
const previewRows = ref<TemplateImportPreview[]>([])
const previewOk = computed(() => previewRows.value.filter(r => r.ok).length)
const previewing = ref(false), importing = ref(false)
const raw = () => files.value.map(f => f.raw!).filter(Boolean)
async function preview() {
  previewing.value = true
  try { previewRows.value = (await tplApi.importFiles(raw(), false)).results } catch (e: any) { ElMessage.error(e.message) } finally { previewing.value = false }
}
async function confirmImport() {
  importing.value = true
  try {
    const r = await tplApi.importFiles(raw(), true)
    ElMessage.success(t('tpl.imported', [r.ok_count, r.total]))
    files.value = []; previewRows.value = []; load()
  } catch (e: any) { ElMessage.error(e.message) } finally { importing.value = false }
}

// 导入日志
const logs = ref<Record<string, any>[]>([])
const logCols = computed(() => Object.keys(logs.value[0] ?? {}).filter(k => typeof logs.value[0][k] !== 'object').slice(0, 8))
watch(tab, async v => { if (v === 'logs') { try { logs.value = await tplApi.logs() } catch (e: any) { ElMessage.error(e.message) } } })
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.star { cursor: pointer; color: #faad14; font-size: 16px; }
.raw { font-size: 12px; max-height: 360px; overflow: auto; background: var(--el-fill-color-light); padding: 8px; }
.ver { display: flex; gap: 8px; align-items: center; padding: 4px 0; }
.err { color: var(--el-color-danger); font-size: 12px; }
.warn { color: var(--el-color-warning-dark-2); font-size: 12px; }
.mono :deep(textarea) { font-family: ui-monospace, Consolas, monospace; font-size: 12px; }
</style>
