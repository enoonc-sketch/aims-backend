<template>
  <div v-loading="loading">
    <el-descriptions v-if="info" :column="2" border size="small" class="mb" :title="t('sys.about')">
      <el-descriptions-item :label="t('sys.version')">{{ info.app_version }}</el-descriptions-item>
      <el-descriptions-item label="Python">{{ info.python_version }}</el-descriptions-item>
      <el-descriptions-item :label="t('sys.platform')">{{ info.platform }}</el-descriptions-item>
      <el-descriptions-item :label="t('sys.webVersion')">{{ webVersion }}</el-descriptions-item>
    </el-descriptions>
    <el-table v-cards v-if="Array.isArray(info?.components)" :data="info!.components" size="small" border class="mb">
      <el-table-column v-for="c in cols(info!.components)" :key="c" :prop="c" :label="c" show-overflow-tooltip />
    </el-table>
    <el-descriptions v-if="info?.disk_usage" :column="2" border size="small" :title="t('sys.disk')">
      <el-descriptions-item v-for="(v, k) in info.disk_usage" :key="k" :label="String(k)">{{ typeof v === 'object' ? JSON.stringify(v) : v }}</el-descriptions-item>
    </el-descriptions>
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { sysApi } from '@/api/system'

const { t } = useI18n()
const webVersion = import.meta.env.VITE_APP_VERSION ?? 'dev'
const info = ref<Record<string, any> | null>(null), loading = ref(false)
const cols = (rows: Record<string, unknown>[]) => Object.keys(rows[0] ?? {}).filter(k => typeof rows[0][k] !== 'object').slice(0, 6)
onMounted(async () => { loading.value = true; try { info.value = await sysApi.components() } catch { /* 忽略 */ } finally { loading.value = false } })
</script>

<style scoped>.mb { margin-bottom: 16px; }</style>
