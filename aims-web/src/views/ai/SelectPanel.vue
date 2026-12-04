<template>
  <el-row :gutter="16">
    <el-col :lg="8" :span="24">
      <el-card :header="t('ai.selReq')">
        <el-form label-position="top">
          <el-form-item :label="t('ai.selQuery')"><el-input v-model="f.query" :placeholder="t('ai.selQueryPh')" /></el-form-item>
          <el-form-item :label="t('ai.selComps')">
            <el-select v-model="f.components" multiple filterable allow-create style="width: 100%"><el-option v-for="c in facets?.components ?? []" :key="c" :value="c" /></el-select>
          </el-form-item>
          <el-form-item :label="t('ai.selType')">
            <el-select v-model="f.analyzer_type" clearable style="width: 100%"><el-option v-for="c in facets?.analyzer_types ?? []" :key="c" :value="c" /></el-select>
          </el-form-item>
          <el-form-item :label="t('dev.protocol')">
            <el-select v-model="f.protocol" clearable style="width: 100%"><el-option v-for="c in facets?.protocols ?? []" :key="c" :value="c" /></el-select>
          </el-form-item>
          <el-form-item :label="t('dev.location')"><el-input v-model.trim="f.location" /></el-form-item>
          <el-form-item :label="t('ai.selMinHealth', [f.min_health])"><el-slider v-model="f.min_health" :max="100" /></el-form-item>
          <el-checkbox v-model="f.online_only">{{ t('ai.selOnline') }}</el-checkbox>
          <el-button type="primary" :loading="busy" style="width: 100%" class="mt" @click="run">{{ t('ai.selRun') }}</el-button>
        </el-form>
      </el-card>
    </el-col>
    <el-col :lg="16" :span="24">
      <el-alert v-if="error" type="error" :title="error" show-icon class="mb" />
      <template v-if="res">
        <div class="sub mb">{{ zh ? res.basis_zh : res.basis_en }} · {{ t('ai.selConsidered', [res.considered, res.total_devices]) }}</div>
        <el-card v-for="d in res.devices" :key="d.id" shadow="hover" class="mb">
          <div class="hdr">
            <span><b>{{ d.device_code }}</b> {{ d.name }} <StatusTag :status="d.status" /> <el-tag size="small" :type="fitType(d.fit)">{{ t('ai.fitL.' + d.fit, d.fit) }}</el-tag></span>
            <span><span class="sub">score {{ d.score.toFixed(1) }}</span>
              <el-button size="small" class="ml" @click="use(d)">{{ t('ai.selUse') }}</el-button></span>
          </div>
          <div class="sub mt">{{ d.model_name ?? '—' }} · {{ d.protocol ?? '—' }} · {{ d.location ?? '—' }} · {{ t('dev.health') }} {{ d.health_score.toFixed(0) }} · {{ t('ai.selAlarms', [d.active_alarms]) }} · {{ t('ai.selPoints', [d.points_24h]) }}</div>
          <div class="reasons"><span v-for="r in d.reasons" :key="r.code" :class="r.ok ? 'ok' : 'no'">{{ r.ok ? '✓' : '✗' }} {{ zh ? r.zh : r.en }}</span></div>
          <div v-if="d.missing_components.length" class="sub">{{ t('ai.selMissing', [d.missing_components.join(', ')]) }}</div>
        </el-card>
        <el-empty v-if="!res.devices.length" :description="t('ai.selNone')" />
        <el-card v-if="res.models.length" :header="t('ai.selModels')">
          <el-table v-cards :data="res.models" size="small">
            <el-table-column prop="model_name" :label="t('ai.selModel')" min-width="150" />
            <el-table-column prop="units" :label="t('ai.selUnits')" width="70" align="right" />
            <el-table-column :label="t('dev.health')" width="80" align="right"><template #default="{ row }">{{ row.avg_health.toFixed(0) }}</template></el-table-column>
            <el-table-column :label="t('ai.selOnlineRate')" width="90" align="right"><template #default="{ row }">{{ (row.online_rate * (row.online_rate <= 1 ? 100 : 1)).toFixed(0) }}%</template></el-table-column>
            <el-table-column :label="t('ai.selFit')" width="90"><template #default="{ row }"><el-tag size="small" :type="fitType(row.fit)">{{ t('ai.fitL.' + row.fit, row.fit) }}</el-tag></template></el-table-column>
            <el-table-column :label="t('ai.selWhy')" min-width="200"><template #default="{ row }">{{ row.reasons.map((r: any) => (r.ok ? '✓' : '✗') + (zh ? r.zh : r.en)).join('  ') }}</template></el-table-column>
          </el-table>
        </el-card>
      </template>
      <el-empty v-else-if="!busy" :description="t('ai.selEmpty')" />
    </el-col>
  </el-row>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { aiApi, type Facets, type SelectResult, type SelectedDevice } from '@/api/ai'
import { useSelectionStore } from '@/stores/aiSelection'
import StatusTag from '@/components/StatusTag.vue'

// 对应旧版 runSelection / aiRenderSelection：按需求挑设备 + 推荐型号
const emit = defineEmits<{ picked: [] }>()
const { t, locale } = useI18n()
const zh = computed(() => locale.value === 'zh')
const sel = useSelectionStore()
const facets = ref<Facets | null>(null)
const f = reactive({ query: '', components: [] as string[], analyzer_type: '', protocol: '', location: '', min_health: 0, online_only: false })
const busy = ref(false), error = ref(''), res = ref<SelectResult | null>(null)
const fitType = (x: string) => (x === 'full' ? 'success' : x === 'partial' ? 'warning' : 'danger')
onMounted(async () => { try { facets.value = await aiApi.facets() } catch { /* 忽略 */ } })
async function run() {
  busy.value = true; error.value = ''
  try {
    res.value = await aiApi.select({
      query: f.query || null, components: f.components, analyzer_type: f.analyzer_type || null, protocol: f.protocol || null,
      location: f.location || null, online_only: f.online_only, min_health: f.min_health, limit: 5,
    })
  } catch (e: any) { error.value = e.message } finally { busy.value = false }
}
function use(d: SelectedDevice) {
  sel.deviceId = d.id
  setTimeout(() => { if (d.components.length) sel.component = f.components.find(c => d.components.includes(c)) ?? d.components[0] })
  emit('picked')
}
</script>

<style scoped>
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; flex-wrap: wrap; }
.mb { margin-bottom: 12px; } .mt { margin-top: 8px; } .ml { margin-left: 8px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.reasons { display: flex; flex-wrap: wrap; gap: 10px; margin: 6px 0; font-size: 12px; }
.ok { color: var(--el-color-success); } .no { color: var(--el-color-danger); }
</style>
