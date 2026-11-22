<template>
  <div>
    <div class="toolbar">
      <el-button type="primary" :loading="busy" @click="run">{{ t('sys.secRun') }}</el-button>
      <el-button :disabled="!res" @click="exportRes">{{ t('common.export') }}</el-button>
      <span v-if="res" class="sub">{{ t('sys.checkedAt', [fmtTime(res.checked_at)]) }}</span>
    </div>
    <template v-if="res">
      <el-row :gutter="16" class="mb">
        <el-col :span="6"><el-card class="center"><el-progress type="dashboard" :percentage="Math.round(res.score)" :color="colors" /><div>{{ t('sys.score') }}</div></el-card></el-col>
        <el-col :span="6"><StatCard :label="t('sys.fail')" :value="res.fail" color="#f5222d" /></el-col>
        <el-col :span="6"><StatCard :label="t('sys.warn')" :value="res.warn" color="#fa8c16" /></el-col>
        <el-col :span="6"><StatCard :label="t('sys.ok')" :value="res.ok" color="#52c41a" /></el-col>
      </el-row>
      <el-table v-cards :data="sorted" border size="small">
        <el-table-column width="50"><template #default="{ row }">{{ row.status === 'fail' ? '❌' : row.status === 'warn' ? '⚠️' : '✅' }}</template></el-table-column>
        <el-table-column prop="category" :label="t('tpl.category')" width="110" />
        <el-table-column prop="name" :label="t('lab.check')" min-width="180" />
        <el-table-column prop="detail" :label="t('sys.detail')" min-width="200" show-overflow-tooltip />
        <el-table-column prop="risk" :label="t('sys.risk')" min-width="160" show-overflow-tooltip />
        <el-table-column prop="fix" :label="t('sys.fix')" min-width="200" show-overflow-tooltip />
      </el-table>
    </template>
  </div>
</template>

<script setup lang="ts">
import { computed, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { sysApi } from '@/api/system'
import { saveBlob, toCsv } from '@/api/download'
import type { SecResult } from '@/api/types3'
import { fmtTime } from '@/utils/format'
import StatCard from '@/components/StatCard.vue'

const { t } = useI18n()
const colors = [{ color: '#f5222d', percentage: 60 }, { color: '#fa8c16', percentage: 85 }, { color: '#52c41a', percentage: 100 }]
const res = ref<SecResult | null>(null), busy = ref(false)
const order = { fail: 0, warn: 1, ok: 2 } as Record<string, number>
const sorted = computed(() => [...(res.value?.items ?? [])].sort((a, b) => (order[a.status] ?? 3) - (order[b.status] ?? 3)))
async function run() { busy.value = true; try { res.value = await sysApi.securityCheck() } catch (e: any) { ElMessage.error(e.message) } finally { busy.value = false } }
function exportRes() {
  const cols = ['status', 'category', 'name', 'detail', 'risk', 'fix'].map(k => ({ key: k, label: k }))
  saveBlob(toCsv(sorted.value as any, cols), `aims_security_${new Date().toISOString().slice(0, 10)}.csv`)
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
.center { text-align: center; }
</style>
