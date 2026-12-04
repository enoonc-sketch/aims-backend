<template>
  <el-row :gutter="16">
    <el-col :lg="9" :span="24">
      <el-card :header="t('mt.sopGen')">
        <el-form label-position="top">
          <el-form-item :label="t('dev.code')"><DevicePicker v-model="deviceId" /></el-form-item>
          <el-form-item :label="t('dev.component')"><ComponentPicker v-model="component" :device-id="deviceId" /></el-form-item>
          <el-form-item :label="t('mt.sopType')">
            <el-radio-group v-model="sopType"><el-radio-button v-for="s in sopTypes" :key="s" :value="s">{{ t('mt.sopTypes.' + s) }}</el-radio-button></el-radio-group>
          </el-form-item>
          <el-button type="primary" :loading="busy" :disabled="!deviceId" style="width: 100%" @click="generate">{{ t('mt.generate') }}</el-button>
        </el-form>
      </el-card>
      <el-card :header="t('mt.sopSaved')" class="mt">
        <el-table v-cards :data="sops" size="small" highlight-current-row max-height="360" @row-click="(r: Sop) => (viewing = r)">
          <el-table-column prop="title" :label="t('kb.title')" show-overflow-tooltip />
          <el-table-column :label="t('mt.sopType')" width="90"><template #default="{ row }">{{ t('mt.sopTypes.' + row.sop_type, row.sop_type) }}</template></el-table-column>
          <el-table-column prop="version" label="v" width="60" />
        </el-table>
      </el-card>
    </el-col>
    <el-col :lg="15" :span="24">
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <el-card v-if="draft" v-loading="busy">
        <template #header>
          <div class="hdr">
            <el-input v-model="draft.title" style="max-width: 420px" />
            <span><span class="sub">{{ draft.generated_by }}</span>
              <el-button v-can="['admin', 'maintainer']" type="primary" size="small" :loading="saving" class="ml" @click="save">{{ t('common.save') }}</el-button></span>
          </div>
        </template>
        <el-input v-model="draft.content" type="textarea" :autosize="{ minRows: 16, maxRows: 40 }" />
        <ul v-if="draft.notes.length" class="sub"><li v-for="(n, i) in draft.notes" :key="i">{{ n }}</li></ul>
        <SourceList :sources="draft.sources" />
      </el-card>
      <el-card v-else-if="viewing" :header="viewing.title">
        <div class="pre">{{ viewing.content }}</div>
      </el-card>
      <el-empty v-else :description="t('mt.sopEmpty')" />
    </el-col>
  </el-row>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { maintApi } from '@/api/maintenance'
import type { Sop, SopGenerate } from '@/api/types3'
import { useDeviceStore } from '@/stores/devices'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'
import SourceList from '@/components/SourceList.vue'

const { t, locale } = useI18n()
const devices = useDeviceStore()
const sopTypes = ['Calibration', 'Replacement', 'Maintenance']
const deviceId = ref<number | null>(null), component = ref(''), sopType = ref('Maintenance')
const busy = ref(false), saving = ref(false), error = ref('')
const draft = ref<SopGenerate | null>(null)
const viewing = ref<Sop | null>(null)
const sops = ref<Sop[]>([])
async function loadSops() { try { sops.value = await maintApi.sops() } catch { /* 无权限时留空 */ } }
onMounted(loadSops)
async function generate() {
  busy.value = true; error.value = ''; viewing.value = null
  try { draft.value = await maintApi.generateSop({ device_id: deviceId.value!, sop_type: sopType.value, component_name: component.value || null, lang: locale.value, save: false }) }
  catch (e: any) { error.value = e.message } finally { busy.value = false }
}
async function save() {
  if (!draft.value) return
  saving.value = true
  try {
    await maintApi.saveSop({ device_model_id: devices.byId(deviceId.value)?.model_id ?? null, sop_type: draft.value.sop_type, title: draft.value.title, content: draft.value.content, version: '1.0' })
    ElMessage.success(t('common.saved')); loadSops()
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
.ml { margin-left: 8px; }
</style>
