<template>
  <el-tabs v-model="sub" tab-position="left">
    <el-tab-pane :label="t('ai.reco')" name="reco">
      <div v-loading="recoLoading">
        <el-descriptions v-if="reco" :column="4" size="small" border class="mb" :title="t('ai.system')">
          <el-descriptions-item v-for="(v, k) in reco.system" :key="k" :label="String(k)">{{ v }}</el-descriptions-item>
        </el-descriptions>
        <h4>LLM</h4>
        <ModelTable :rows="reco?.llm_recommendations ?? []" kind="llm" :busy="busyId" @download="download" @activate="activate" />
        <h4>Embedding</h4>
        <ModelTable :rows="reco?.embedding_recommendations ?? []" kind="embedding" :busy="busyId" @download="download" @activate="activate" />
      </div>
    </el-tab-pane>

    <el-tab-pane :label="t('ai.installed')" name="cores" lazy>
      <div class="toolbar"><el-button @click="loadCores">{{ t('common.refresh') }}</el-button><el-button :loading="scanning" @click="scan">{{ t('ai.scanLocal') }}</el-button></div>
      <el-table v-cards v-loading="coresLoading" :data="cores" border size="small">
        <el-table-column prop="name" :label="t('dev.name')" min-width="180" />
        <el-table-column prop="kind" :label="t('ai.kind')" width="100" />
        <el-table-column :label="t('ai.size')" width="100"><template #default="{ row }">{{ fmtBytes(row.size_bytes) }}</template></el-table-column>
        <el-table-column prop="license" :label="t('ai.license')" width="110" />
        <el-table-column :label="t('dev.status')" width="110">
          <template #default="{ row }"><el-tag v-if="row.active" type="success" size="small">{{ t('ai.active') }}</el-tag><el-tag v-else-if="row.in_db" size="small">{{ t('ai.ready') }}</el-tag><span v-else>—</span></template>
        </el-table-column>
        <el-table-column :label="t('common.actions')" width="240">
          <template #default="{ row }">
            <el-button v-if="!row.in_db" link type="primary" :loading="busyId === row.id" @click="download(row.id)">{{ t('ai.download') }}</el-button>
            <el-button v-if="row.in_db && !row.active && isModel(row.kind)" link type="success" :loading="busyId === row.id" @click="activate(asKind(row.kind), row.id)">{{ t('ai.activate') }}</el-button>
            <el-button v-if="row.active" link @click="unload(row.id)">{{ t('ai.unload') }}</el-button>
            <el-button v-if="row.in_db && !row.active" link type="danger" @click="del(row.id)">{{ t('common.delete') }}</el-button>
          </template>
        </el-table-column>
      </el-table>
    </el-tab-pane>

    <el-tab-pane :label="t('ai.engines')" name="engines" lazy>
      <el-alert type="info" :title="t('ai.enginesTip')" :closable="false" class="mb" />
      <el-row :gutter="12">
        <el-col v-for="e in engines" :key="e.id" :span="12">
          <el-card shadow="never" class="mb">
            <div class="hdr"><b>{{ zh ? e.name : e.name_en }}</b><el-tag :type="e.installed ? (e.verify_ok === false ? 'danger' : 'success') : 'info'" size="small">{{ e.installed ? (e.version ?? t('ai.installedTag')) : t('ai.notInstalled') }}</el-tag></div>
            <p class="sub">{{ zh ? e.description : e.description_en }}</p>
            <p class="sub">{{ e.requires }} · {{ fmtBytes(e.size_bytes ?? e.download_size_hint) }}</p>
            <p v-if="e.verify_error" class="err">{{ e.verify_error }}</p>
            <el-button v-if="!e.installed" size="small" type="primary" :loading="busyId === e.id" @click="installEngine(e.id)">{{ t('ai.install') }}</el-button>
            <el-button v-else size="small" @click="uninstallEngine(e.id)">{{ t('ai.uninstall') }}</el-button>
          </el-card>
        </el-col>
      </el-row>
      <h4>{{ t('ai.packages') }}</h4>
      <el-table v-cards :data="packages" size="small" border>
        <el-table-column :label="t('dev.name')" min-width="150"><template #default="{ row }">{{ zh ? row.name : row.name_en }}</template></el-table-column>
        <el-table-column :label="t('ai.desc')" min-width="240"><template #default="{ row }">{{ zh ? row.description : row.description_en }}</template></el-table-column>
        <el-table-column :label="t('dev.status')" width="130"><template #default="{ row }">{{ row.installed ? '✓ ' + (row.version ?? '') : (row.bundled ? t('ai.bundled') : '—') }}</template></el-table-column>
        <el-table-column width="100">
          <template #default="{ row }"><el-button v-if="!row.installed && row.installable" link type="primary" :loading="busyId === row.id" @click="installPkg(row.id)">{{ t('ai.install') }}</el-button></template>
        </el-table-column>
      </el-table>
    </el-tab-pane>
  </el-tabs>
</template>

<script setup lang="ts">
import { computed, onMounted, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { aiApi } from '@/api/ai'
import type { CorePack, ModelRecoResponse, NativeEngine, PyPackage } from '@/api/types2'
import { fmtBytes } from '@/utils/format'
import ModelTable from './ModelTable.vue'

const emit = defineEmits<{ changed: [] }>()
const { t, locale } = useI18n()
const zh = computed(() => locale.value === 'zh')
const sub = ref('reco')
const busyId = ref<string | null>(null)
const isModel = (k?: string | null) => k === 'llm' || k === 'embedding'
const asKind = (k?: string | null) => (k === 'embedding' ? 'embedding' : 'llm') as 'llm' | 'embedding'

const reco = ref<ModelRecoResponse | null>(null)
const recoLoading = ref(false)
async function loadReco() { recoLoading.value = true; try { reco.value = await aiApi.recommend() } catch (e: any) { ElMessage.error(e.message) } finally { recoLoading.value = false } }
const cores = ref<CorePack[]>([])
const coresLoading = ref(false)
async function loadCores() { coresLoading.value = true; try { cores.value = await aiApi.cores() } catch (e: any) { ElMessage.error(e.message) } finally { coresLoading.value = false } }
const engines = ref<NativeEngine[]>([])
const packages = ref<PyPackage[]>([])
async function loadEngines() { try { [engines.value, packages.value] = await Promise.all([aiApi.engines(), aiApi.packages()]) } catch (e: any) { ElMessage.error(e.message) } }
onMounted(loadReco)
watch(sub, v => { if (v === 'cores') loadCores(); if (v === 'engines') loadEngines() })

async function guard(id: string, fn: () => Promise<unknown>, okMsg?: string) {
  busyId.value = id
  try { await fn(); if (okMsg) ElMessage.success(okMsg); emit('changed') } catch (e: any) { ElMessage.error(e.message) } finally { busyId.value = null }
}
const refreshAll = () => { loadReco(); if (cores.value.length) loadCores() }
const download = (id: string) => guard(id, () => aiApi.downloadCore(id), t('ai.downloaded')).then(refreshAll)
const activate = (kind: 'llm' | 'embedding', id: string) => guard(id, () => aiApi.setActive(kind, id), t('ai.activated')).then(refreshAll)
const unload = (id: string) => guard(id, () => aiApi.unload(id)).then(refreshAll)
async function del(id: string) {
  await ElMessageBox.confirm(t('ai.confirmDeleteCore'), t('common.delete'), { type: 'warning' })
  guard(id, () => aiApi.deleteCore(id), t('common.deleted')).then(refreshAll)
}
const scanning = ref(false)
async function scan() { scanning.value = true; try { await aiApi.scanLocal(); loadCores() } catch (e: any) { ElMessage.error(e.message) } finally { scanning.value = false } }
const installEngine = (id: string) => guard(id, () => aiApi.installEngine(id), t('ai.installedMsg')).then(loadEngines)
async function uninstallEngine(id: string) {
  await ElMessageBox.confirm(t('ai.confirmUninstall'), t('ai.uninstall'), { type: 'warning' })
  guard(id, () => aiApi.uninstallEngine(id)).then(loadEngines)
}
const installPkg = (id: string) => guard(id, () => aiApi.installPackage(id), t('ai.installedMsg')).then(loadEngines)
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; margin-bottom: 12px; }
.mb { margin-bottom: 12px; }
.hdr { display: flex; justify-content: space-between; align-items: center; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; margin: 6px 0; }
.err { color: var(--el-color-danger); font-size: 12px; }
</style>
