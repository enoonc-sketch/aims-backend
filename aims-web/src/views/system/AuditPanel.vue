<template>
  <div>
    <div class="toolbar">
      <el-input v-model.trim="action" :placeholder="t('sys.actionPh')" clearable style="width: 220px" @keyup.enter="reload" @clear="reload" />
      <el-button @click="reload">{{ t('common.refresh') }}</el-button>
      <div class="grow" />
      <el-date-picker v-model="range" type="datetimerange" style="width: 340px" />
      <el-button :loading="exporting" @click="exportCsv">{{ t('sys.exportCsv') }}</el-button>
    </div>
    <el-table v-cards v-if="auth.user?.is_superuser" v-loading="loading" :data="rows" border size="small" height="calc(100vh - 260px)">
      <el-table-column :label="t('alarm.time')" width="165"><template #default="{ row }">{{ fmtTime(row.created_at) }}</template></el-table-column>
      <el-table-column prop="user_id" :label="t('login.user')" width="80" />
      <el-table-column prop="action" :label="t('sys.action')" width="220" />
      <el-table-column :label="t('sys.entity')" width="200"><template #default="{ row }">{{ row.entity }}{{ row.entity_id ? ' #' + row.entity_id : '' }}</template></el-table-column>
      <el-table-column prop="ip_address" label="IP" width="130" />
      <el-table-column :label="t('sys.detail')" min-width="240" show-overflow-tooltip><template #default="{ row }">{{ typeof row.detail === 'string' ? row.detail : JSON.stringify(row.detail) }}</template></el-table-column>
    </el-table>
    <el-alert v-else type="info" :title="t('sys.auditExportOnly')" :closable="false" />
    <el-pagination v-if="auth.user?.is_superuser" v-model:current-page="page" :page-size="size" :total="rows.length < size ? (page - 1) * size + rows.length : page * size + 1"
      layout="prev, pager, next" class="mt" @current-change="load" />
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { sysApi } from '@/api/system'
import { saveBlob } from '@/api/download'
import type { AuditLog } from '@/api/types3'
import { useAuthStore } from '@/stores/auth'
import { fmtTime, toIso } from '@/utils/format'

// 列表仅超管；审计员只能导出（后端 audit.export 权限）
const { t } = useI18n()
const auth = useAuthStore()
const rows = ref<AuditLog[]>([]), loading = ref(false)
const action = ref(''), page = ref(1), size = 50
const range = ref<[Date, Date] | null>(null)
async function load() {
  if (!auth.user?.is_superuser) return
  loading.value = true
  try { rows.value = await sysApi.auditLogs({ skip: (page.value - 1) * size, limit: size, action: action.value || undefined }) } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
function reload() { page.value = 1; load() }
onMounted(load)
const exporting = ref(false)
async function exportCsv() {
  exporting.value = true
  try {
    const r = await sysApi.auditExport({ action: action.value || undefined, start: range.value ? toIso(range.value[0]) : undefined, end: range.value ? toIso(range.value[1]) : undefined, limit: 10000 })
    saveBlob(await r.blob(), `aims_audit_${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '')}.csv`)
  } catch (e: any) { ElMessage.error(e.message) } finally { exporting.value = false }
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
</style>
