<template>
  <div v-loading="loading">
    <el-alert type="info" :title="t('ai.fbTip')" :closable="false" class="mb" />
    <div class="toolbar">
      <el-select v-model="family" clearable :placeholder="t('ai.fbFamily')" style="width: 160px" @change="loadStats">
        <el-option v-for="x in ['drift', 'noise', 'level', 'comm', 'quality']" :key="x" :value="x" />
      </el-select>
      <span class="sub">{{ t('ai.fbScope') }}</span>
    </div>
    <el-table v-cards :data="stats" border size="small" class="mb">
      <el-table-column prop="component_name" :label="t('dev.component')" width="140" />
      <el-table-column prop="symptom_family" :label="t('ai.fbFamily')" min-width="140" />
      <el-table-column prop="total" :label="t('ai.fbTotal')" width="80" align="right" />
      <el-table-column prop="rated" :label="t('ai.fbRated')" width="80" align="right" />
      <el-table-column prop="correct" :label="t('mt.vd.correct')" width="80" align="right" />
      <el-table-column prop="partially_correct" :label="t('mt.vd.partially_correct')" width="90" align="right" />
      <el-table-column prop="incorrect" :label="t('mt.vd.incorrect')" width="80" align="right" />
      <el-table-column :label="t('ai.fbAccuracy')" width="160">
        <template #default="{ row }">
          <el-progress v-if="row.accuracy != null" :percentage="Math.round(row.accuracy * (row.accuracy <= 1 ? 100 : 1))" :status="row.accuracy < 0.6 ? 'exception' : undefined" />
          <span v-else class="sub">—</span>
        </template>
      </el-table-column>
    </el-table>
    <h4>{{ t('ai.fbPending', [pending.length]) }}</h4>
    <el-table v-cards :data="pending" size="small" border>
      <el-table-column v-for="c in pendingCols" :key="c" :prop="c" :label="c" show-overflow-tooltip />
      <el-table-column :label="t('common.actions')" width="250" fixed="right">
        <template #default="{ row }">
          <el-button v-for="v in ['correct', 'partially_correct', 'incorrect']" :key="v" link :type="v === 'correct' ? 'success' : v === 'incorrect' ? 'danger' : 'warning'" @click="rate(row, v)">{{ t('mt.vd.' + v) }}</el-button>
        </template>
      </el-table-column>
    </el-table>
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { aiApi, type FeedbackStat } from '@/api/ai'
import { feedbackApi } from '@/api/maintenance'
import { useSelectionStore } from '@/stores/aiSelection'
import { useDeviceStore } from '@/stores/devices'

const { t } = useI18n()
const stats = ref<FeedbackStat[]>([]), pending = ref<Record<string, any>[]>([]), loading = ref(false)
const family = ref('')
const sel = useSelectionStore()
const devices = useDeviceStore()
const pendingCols = ['diagnosis_id', 'work_order_id', 'component_name', 'symptom', 'ai_diagnosis', 'outcome', 'actual_root_cause']
// 统计接口按组分查询：取当前设备的组分 + 待评价里出现过的组分，逐个查
async function loadStats() {
  await devices.load()
  const comps = new Set<string>([...(devices.byId(sel.deviceId)?.components.map(c => c.component_name) ?? []), ...pending.value.map(p => p.component_name).filter(Boolean)])
  const res = await Promise.allSettled([...comps].slice(0, 20).map(c => aiApi.feedbackStats(c, family.value || undefined)))
  stats.value = res.flatMap(r => (r.status === 'fulfilled' && r.value.total ? [r.value] : []))
}
async function load() {
  loading.value = true
  try { pending.value = await aiApi.feedbackPending().catch(() => []); await loadStats() } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
onMounted(load)
async function rate(row: Record<string, any>, verdict: string) {
  const id = row.diagnosis_id
  try { await feedbackApi.rate(id, verdict, undefined, row.work_order_id ?? undefined); ElMessage.success(t('common.saved')); load() } catch (e: any) { ElMessage.error(e.message) }
}
</script>

<style scoped>.mb { margin-bottom: 12px; } .sub { color: var(--el-text-color-secondary); font-size: 12px; }
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; }</style>
