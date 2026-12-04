<template>
  <el-row :gutter="16">
    <el-col :lg="9" :span="24">
      <el-card>
        <el-form label-position="top">
          <el-form-item :label="t('ai.symptom')">
            <el-input v-model="symptom" type="textarea" :rows="4" :placeholder="t('ai.symptomPh')" />
          </el-form-item>
          <el-tag v-if="alarmId" closable class="mb" @close="$emit('update:alarmId', null)">{{ t('ai.fromAlarm', [alarmId]) }}</el-tag>
          <el-button type="primary" :loading="busy" :disabled="!ready" style="width: 100%" @click="run">{{ t('ai.runDiagnose') }}</el-button>
          <p v-if="!ready" class="hint">{{ t('ai.needDevice') }}</p>
        </el-form>
      </el-card>
    </el-col>
    <el-col :lg="15" :span="24">
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <el-card v-if="res" v-loading="busy">
        <template #header>
          <div class="hdr">
            <b>{{ res.diagnosis }}</b>
            <el-progress type="dashboard" :percentage="Math.round(res.confidence * (res.confidence <= 1 ? 100 : 1))" :width="70" />
          </div>
        </template>
        <el-descriptions :column="1" border size="small">
          <el-descriptions-item :label="t('ai.symptom')">{{ res.symptom }}<el-tag v-if="res.symptom_auto_detected" size="small" class="ml">{{ t('ai.auto') }}</el-tag></el-descriptions-item>
          <el-descriptions-item :label="t('ai.recommend')"><div class="pre">{{ res.recommendation }}</div></el-descriptions-item>
          <el-descriptions-item :label="t('ai.version')">{{ res.model_version ?? '—' }} / {{ res.rule_pack_version ?? '—' }}</el-descriptions-item>
        </el-descriptions>
        <template v-if="res.references.length">
          <h4>{{ t('ai.refs') }}</h4>
          <el-card v-for="r in res.references" :key="r.chunk_id" shadow="never" class="ref">
            <div class="ref-h">{{ r.document_title }} <span class="sub">score {{ r.score.toFixed(2) }}</span></div>
            <div class="sub">{{ r.excerpt }}</div>
          </el-card>
        </template>
        <el-collapse v-if="res.evidence" class="mt">
          <el-collapse-item :title="t('ai.evidence')"><pre class="raw">{{ JSON.stringify(res.evidence, null, 2) }}</pre></el-collapse-item>
        </el-collapse>
        <div class="mt">
          <el-button @click="router.push({ path: '/maintenance', query: { device: res.device_id, from_diagnosis: res.id ?? undefined } })">{{ t('ai.toWorkOrder') }}</el-button>
        </div>
      </el-card>
      <el-empty v-else-if="!busy" :description="t('ai.diagEmpty')" />
    </el-col>
  </el-row>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { aiApi } from '@/api/ai'
import type { Diagnosis } from '@/api/types2'
import { useSelectionStore } from '@/stores/aiSelection'

const props = defineProps<{ alarmId: number | null }>()
defineEmits<{ 'update:alarmId': [number | null] }>()
const { t } = useI18n()
const router = useRouter()
const sel = useSelectionStore()
const symptom = ref('')
const busy = ref(false), error = ref('')
const res = ref<Diagnosis | null>(null)
const ready = computed(() => !!sel.deviceId && !!sel.component)
async function run() {
  busy.value = true; error.value = ''
  try { res.value = await aiApi.diagnose({ device_id: sel.deviceId!, component_name: sel.component, symptom: symptom.value || null, alarm_id: props.alarmId }) }
  catch (e: any) { error.value = e.message } finally { busy.value = false }
}
</script>

<style scoped>
.hdr { display: flex; justify-content: space-between; align-items: center; }
.mb { margin-bottom: 12px; } .mt { margin-top: 12px; } .ml { margin-left: 6px; }
.hint, .sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; }
.ref { margin-bottom: 8px; } .ref-h { font-weight: 600; margin-bottom: 4px; }
.raw { font-size: 12px; max-height: 300px; overflow: auto; }
</style>
