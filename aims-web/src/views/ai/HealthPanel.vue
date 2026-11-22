<template>
  <div v-loading="busy">
    <el-alert v-if="!sel.deviceId" type="info" :title="t('calib.pickDevice')" :closable="false" />
    <el-alert v-if="error" type="error" :title="error" show-icon />
    <el-row v-if="res" :gutter="16">
      <el-col :span="8">
        <el-card class="center">
          <el-progress type="dashboard" :percentage="Math.round(res.score)" :width="180" :color="colors" />
          <div class="sub">{{ devices.byId(res.device_id)?.device_code }}</div>
        </el-card>
      </el-col>
      <el-col :span="16">
        <el-card :header="t('ai.factors')">
          <el-descriptions :column="1" border size="small">
            <el-descriptions-item v-for="(v, k) in res.factors" :key="k" :label="String(k)">
              <template v-if="typeof v === 'number'">{{ fmtNum(v, 3) }}</template>
              <template v-else-if="typeof v === 'object'"><code>{{ JSON.stringify(v) }}</code></template>
              <template v-else>{{ v }}</template>
            </el-descriptions-item>
          </el-descriptions>
        </el-card>
      </el-col>
    </el-row>
  </div>
</template>

<script setup lang="ts">
import { ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { aiApi } from '@/api/ai'
import type { HealthScore } from '@/api/types2'
import { useSelectionStore } from '@/stores/aiSelection'
import { useDeviceStore } from '@/stores/devices'
import { fmtNum } from '@/utils/format'

const { t } = useI18n()
const sel = useSelectionStore()
const devices = useDeviceStore()
const colors = [{ color: '#f5222d', percentage: 60 }, { color: '#fa8c16', percentage: 80 }, { color: '#52c41a', percentage: 100 }]
const res = ref<HealthScore | null>(null)
const busy = ref(false), error = ref('')
watch(() => sel.deviceId, async id => {
  res.value = null; error.value = ''
  if (!id) return
  busy.value = true
  try { res.value = await aiApi.health(id) } catch (e: any) { error.value = e.message } finally { busy.value = false }
}, { immediate: true })
</script>

<style scoped>
.center { text-align: center; }
.sub { color: var(--el-text-color-secondary); margin-top: 8px; }
</style>
