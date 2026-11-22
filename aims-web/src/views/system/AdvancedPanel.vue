<template>
  <div v-loading="loading">
    <div class="toolbar">
      <el-button type="primary" :disabled="!changedKeys.length || hasErrors" :loading="saving" @click="save">{{ t('sys.saveN', [changedKeys.length]) }}</el-button>
      <el-button :disabled="!changedKeys.length" @click="discard">{{ t('sys.discard') }}</el-button>
      <div class="grow" />
      <el-button @click="exportCfg">{{ t('common.export') }}</el-button>
      <el-upload :auto-upload="false" :show-file-list="false" accept=".json" :on-change="importCfg"><el-button>{{ t('sys.importCfg') }}</el-button></el-upload>
      <el-button type="danger" plain @click="resetAll">{{ t('sys.resetAll') }}</el-button>
    </div>
    <el-alert v-if="restartPending.length" type="warning" :title="t('sys.restartNeeded', [restartPending.join(', ')])" :closable="false" class="mb" />
    <el-card v-for="g in snap?.groups ?? []" :key="g.id" :header="zh ? g.label : g.label_en" shadow="never" class="mb">
      <el-form label-width="240px">
        <el-form-item v-for="it in itemsOf(g.id)" :key="it.key" :error="errors[it.key]">
          <template #label>
            <span>{{ zh ? it.label : it.label_en }}</span>
            <el-tooltip v-if="it.help" :content="it.help"><span class="q">?</span></el-tooltip>
          </template>
          <el-switch v-if="it.type === 'bool'" :model-value="val(it) === 'true'" @change="(v: any) => edit(it, v ? 'true' : 'false')" />
          <el-input-number v-else-if="it.type === 'int'" :model-value="Number(val(it))" :min="it.min ?? undefined" :max="it.max ?? undefined" @change="(v: any) => edit(it, v == null ? '' : String(v))" />
          <el-input v-else :model-value="val(it)" style="max-width: 420px" @update:model-value="(v: string) => edit(it, v)" />
          <span class="sub ml">{{ it.unit }}</span>
          <el-tag v-if="!it.is_default" size="small" class="ml">{{ t('sys.custom') }}</el-tag>
          <el-tag v-if="it.stored_invalid" size="small" type="danger" class="ml">{{ t('sys.invalidStored') }}</el-tag>
          <el-tag v-if="it.restart_required" size="small" type="warning" class="ml">{{ t('sys.restart') }}</el-tag>
          <el-button v-if="!it.is_default" link class="ml" @click="resetOne(it.key)">{{ t('sys.resetOne') }}</el-button>
          <span class="sub ml">{{ t('sys.defaultIs', [String(it.default)]) }}</span>
        </el-form-item>
      </el-form>
      <div v-if="g.id === 'retention'" class="toolbar">
        <el-button @click="previewRetention">{{ t('sys.retPreview') }}</el-button>
        <el-button type="danger" @click="runRetention">{{ t('sys.retRun') }}</el-button>
      </div>
      <el-table v-cards v-if="g.id === 'retention' && retention.length" :data="retention" size="small" border>
        <el-table-column v-for="c in Object.keys(retention[0])" :key="c" :prop="c" :label="c" />
      </el-table>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox, type UploadFile } from 'element-plus'
import { sysApi } from '@/api/system'
import { saveBlob } from '@/api/download'
import type { AdvItem, AdvSnapshot } from '@/api/types3'

// 对应旧版 adv*：草稿 → 前端预校验 → 一次提交；后端 settings_registry 是最终校验
const { t, locale } = useI18n()
const zh = computed(() => locale.value === 'zh')
const snap = ref<AdvSnapshot | null>(null), loading = ref(false), saving = ref(false)
const draft = reactive<Record<string, string>>({})
const errors = reactive<Record<string, string>>({})
const restartPending = ref<string[]>([])
const itemsOf = (g: string) => snap.value?.items.filter(i => i.group === g) ?? []
const val = (it: AdvItem) => (it.key in draft ? draft[it.key] : String(it.effective ?? ''))
const changedKeys = computed(() => Object.keys(draft))
const hasErrors = computed(() => Object.values(errors).some(Boolean))
async function load() { loading.value = true; try { snap.value = await sysApi.advanced() } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false } }
onMounted(load)
function check(it: AdvItem, v: string): string {
  if (it.type === 'int') {
    if (!/^-?\d+$/.test(v)) return t('sys.errInt')
    const n = Number(v)
    if (it.min != null && n < it.min) return t('sys.errMin', [it.min])
    if (it.max != null && n > it.max) return t('sys.errMax', [it.max])
  }
  if (it.type === 'url' && v && !/^https?:\/\/[^\s]+$/.test(v)) return t('sys.errUrl')
  return ''
}
function edit(it: AdvItem, v: string) {
  if (v === String(it.effective ?? '')) { delete draft[it.key]; delete errors[it.key]; return }
  draft[it.key] = v
  errors[it.key] = check(it, v)
}
function discard() { Object.keys(draft).forEach(k => delete draft[k]); Object.keys(errors).forEach(k => delete errors[k]) }
function afterWrite(r: Record<string, any>) {
  if (r.errors && Object.keys(r.errors).length) Object.assign(errors, r.errors)
  const keys = changedKeys.value.filter(k => snap.value?.items.find(i => i.key === k)?.restart_required)
  if (keys.length) restartPending.value = [...new Set([...restartPending.value, ...keys])]
}
async function save() {
  saving.value = true
  try { const r = await sysApi.saveAdvanced({ ...draft }); afterWrite(r); ElMessage.success(t('common.saved')); discard(); load() }
  catch (e: any) { const d = e.detail as any; if (d?.errors) Object.assign(errors, d.errors); ElMessage.error(e.message) } finally { saving.value = false }
}
async function resetOne(key: string) { try { await sysApi.resetAdvanced([key]); delete draft[key]; load() } catch (e: any) { ElMessage.error(e.message) } }
async function resetAll() {
  await ElMessageBox.confirm(t('sys.resetAllConfirm'), t('sys.resetAll'), { type: 'warning' })
  try { await sysApi.resetAdvanced([]); discard(); load() } catch (e: any) { ElMessage.error(e.message) }
}
async function exportCfg() {
  try { const d = await sysApi.exportAdvanced(); saveBlob(new Blob([JSON.stringify(d, null, 2)], { type: 'application/json' }), `aims_settings_${new Date().toISOString().slice(0, 10)}.json`) }
  catch (e: any) { ElMessage.error(e.message) }
}
async function importCfg(uf: UploadFile) {
  try {
    const payload = JSON.parse(await uf.raw!.text())
    const dry = await sysApi.importAdvanced(payload, true)
    const n = (dry.would_change ?? []).length
    await ElMessageBox.confirm(t('sys.importConfirm', [n]) + (dry.errors && Object.keys(dry.errors).length ? '\n' + JSON.stringify(dry.errors) : ''), t('sys.importCfg'), { type: 'warning' })
    await sysApi.importAdvanced(payload, false); ElMessage.success(t('common.saved')); load()
  } catch (e: any) { if (e !== 'cancel') ElMessage.error(e?.message ?? String(e)) }
}
const retention = ref<Record<string, any>[]>([])
async function previewRetention() {
  const overrides = Object.fromEntries(Object.entries(draft).filter(([k]) => k.endsWith('_retention_days')).map(([k, v]) => [k, Number(v)]))
  try { retention.value = (await sysApi.retentionPreview(overrides)).items } catch (e: any) { ElMessage.error(e.message) }
}
async function runRetention() {
  await ElMessageBox.confirm(t('sys.retRunConfirm'), t('sys.retRun'), { type: 'error', confirmButtonText: t('sys.retRunBtn') })
  try { const r = await sysApi.retentionRun(); ElMessage.success(t('sys.retDone', [r.total])); previewRetention() } catch (e: any) { ElMessage.error(e.message) }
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
.ml { margin-left: 8px; }
.q { margin-left: 4px; color: var(--el-color-info); cursor: help; }
</style>
