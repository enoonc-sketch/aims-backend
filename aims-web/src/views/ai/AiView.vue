<template>
  <div>
    <div class="toolbar">
      <DevicePicker v-model="sel.deviceId" />
      <ComponentPicker v-model="sel.component" :device-id="sel.deviceId" auto-select />
      <el-tag v-if="models" :type="models.llm_loaded ? 'success' : 'info'">LLM: {{ models.active_llm ?? t('ai.none') }}</el-tag>
      <el-tag v-if="models" :type="models.embedding_loaded ? 'success' : 'info'">Embedding: {{ models.active_embedding ?? t('ai.none') }}</el-tag>
    </div>
    <el-alert v-if="models && !models.llm_backend_available" type="warning" :closable="false" show-icon class="mb"
      :title="t('ai.noEngine')" :description="models.llm_unavailable_reason ?? ''">
      <el-button v-if="auth.isAdmin" size="small" @click="tab = 'models'">{{ t('ai.goModels') }}</el-button>
    </el-alert>
    <el-tabs v-model="tab">
      <el-tab-pane :label="t('ai.diagnose')" name="diagnose"><DiagnosePanel :alarm-id="alarmId" /></el-tab-pane>
      <el-tab-pane :label="t('ai.predict')" name="predict" lazy><PredictPanel /></el-tab-pane>
      <el-tab-pane :label="t('ai.health')" name="health" lazy><HealthPanel /></el-tab-pane>
      <el-tab-pane :label="t('ai.chat')" name="chat" lazy><ChatPanel /></el-tab-pane>
      <el-tab-pane :label="t('ai.select')" name="select" lazy><SelectPanel @picked="tab = 'diagnose'" /></el-tab-pane>
      <el-tab-pane :label="t('ai.feedback')" name="feedback" lazy><FeedbackPanel /></el-tab-pane>
      <el-tab-pane v-if="auth.isAdmin" :label="t('ai.models')" name="models" lazy><ModelsPanel @changed="loadModels" /></el-tab-pane>
    </el-tabs>
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { aiApi } from '@/api/ai'
import type { ActiveModel } from '@/api/types2'
import { useSelectionStore } from '@/stores/aiSelection'
import { useAuthStore } from '@/stores/auth'
import DevicePicker from '@/components/DevicePicker.vue'
import ComponentPicker from '@/components/ComponentPicker.vue'
import DiagnosePanel from './DiagnosePanel.vue'
import PredictPanel from './PredictPanel.vue'
import HealthPanel from './HealthPanel.vue'
import ChatPanel from './ChatPanel.vue'
import ModelsPanel from './ModelsPanel.vue'
import SelectPanel from './SelectPanel.vue'
import FeedbackPanel from './FeedbackPanel.vue'

const { t } = useI18n()
const route = useRoute()
const router = useRouter()
const sel = useSelectionStore()
const auth = useAuthStore()
// 从报警页跳转过来：?tab=diagnose&device=&component=&alarm=
if (route.query.device) sel.deviceId = Number(route.query.device)
if (route.query.component) setTimeout(() => (sel.component = String(route.query.component)))
const alarmId = ref<number | null>(Number(route.query.alarm) || null)
const tab = ref((route.query.tab as string) || 'diagnose')
watch(tab, v => router.replace({ query: { tab: v } }))
const models = ref<ActiveModel | null>(null)
async function loadModels() { try { models.value = await aiApi.models() } catch { models.value = null } }
onMounted(loadModels)
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.mb { margin-bottom: 12px; }
</style>
