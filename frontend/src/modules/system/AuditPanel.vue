<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { blobDownload, errMsg, fmtTime } from '@/modules/shared/format';

/**
 * 审计日志面板（阶段 D 第五期，对应旧 sys「Audit Log」页签）。
 * - 保留期说明：GET /system/settings/audit_log_retention_days（读不到按 730 天）。
 * - 列表：GET /system/audit-logs（超管接口，skip/limit 分页，action/user_id
 *   过滤），列 时间/用户/动作/对象/详情。本期按任务要求做分页（旧页面固定
 *   最近 100 条，Vue 版每页 50 条可翻页，过滤参数走后端）。
 * - 导出：GET /system/audit/export?format=json|csv（audit.export 权限，
 *   fetch+blob 带 Bearer，与旧 sysExportAudit 一致）。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));
const canExport = computed(() => auth.hasPermission('audit.export'));

interface AuditRow {
  id: number;
  user_id?: number | null;
  action: string;
  entity?: string | null;
  entity_id?: string | null;
  detail?: unknown;
  ip_address?: string | null;
  created_at?: string | null;
}

const rows = ref<AuditRow[]>([]);
const loading = ref(true);
const error = ref('');
const retentionNote = ref('审计日志保留期加载中…');
const actionFilter = ref('');
const userIdFilter = ref('');
const page = ref(1);
const PAGE_SIZE = 50;
const hasMore = ref(false);

async function loadNote(): Promise<void> {
  try {
    const s = (await http.get('/system/settings/audit_log_retention_days')) as { value?: string };
    const days = s?.value || '730';
    retentionNote.value = `审计日志保留 ${days} 天（系统设置 audit_log_retention_days），到期由每日保留任务自动清理；审计记录不可修改、不可删除，只能导出。`;
  } catch {
    retentionNote.value = '审计日志默认保留 730 天（系统设置 audit_log_retention_days）；审计记录不可修改、不可删除，只能导出。';
  }
}

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const params: Record<string, unknown> = { skip: (page.value - 1) * PAGE_SIZE, limit: PAGE_SIZE };
    if (actionFilter.value.trim()) params.action = actionFilter.value.trim();
    if (userIdFilter.value.trim()) params.user_id = Number(userIdFilter.value);
    const r = (await http.get('/system/audit-logs', { params })) as AuditRow[];
    rows.value = Array.isArray(r) ? r : [];
    hasMore.value = rows.value.length === PAGE_SIZE;
  } catch (e) {
    error.value = errMsg(e, '审计日志加载失败');
  } finally {
    loading.value = false;
  }
}

function applyFilter(): void {
  page.value = 1;
  void load();
}

async function exportAudit(fmt: 'json' | 'csv'): Promise<void> {
  try {
    await blobDownload(`/system/audit/export?format=${fmt}`, `aims-audit-export-${new Date().toISOString().slice(0, 10)}.${fmt}`);
  } catch (e) {
    window.alert(`导出失败：${errMsg(e)}`);
  }
}

function detailText(d: unknown): string {
  if (d == null) return '-';
  try {
    return JSON.stringify(d);
  } catch {
    return String(d);
  }
}

onMounted(() => {
  void loadNote();
  if (isSuper.value) void load();
  else loading.value = false;
});
</script>

<template>
  <div>
    <h3>审计日志</h3>
    <p class="muted">{{ retentionNote }}</p>
    <div class="toolbar">
      <input v-model="actionFilter" class="input" placeholder="动作过滤，如 AUTH_LOGIN_FAILED" style="width: 260px" />
      <input v-model="userIdFilter" class="input" placeholder="用户 ID" style="width: 110px" />
      <button v-if="isSuper" class="btn" @click="applyFilter">查询</button>
      <button v-if="canExport" class="btn" @click="exportAudit('json')">导出 JSON</button>
      <button v-if="canExport" class="btn" @click="exportAudit('csv')">导出 CSV</button>
    </div>
    <p v-if="!isSuper" class="muted">审计列表仅超级管理员可查看（后端 /system/audit-logs 为超管接口）；导出需 audit.export 权限。</p>
    <template v-else>
      <p v-if="loading" class="muted">加载中…</p>
      <p v-else-if="error" class="form-error">{{ error }}</p>
      <table v-else class="table">
        <thead><tr><th>时间</th><th>用户</th><th>动作</th><th>对象</th><th>详情</th></tr></thead>
        <tbody>
          <tr v-for="a in rows" :key="a.id">
            <td>{{ fmtTime(a.created_at) }}</td>
            <td>{{ a.user_id ?? '-' }}</td>
            <td>{{ a.action || '-' }}</td>
            <td>{{ a.entity || '-' }}<span v-if="a.entity_id" class="muted"> #{{ a.entity_id }}</span></td>
            <td class="cell-msg">{{ detailText(a.detail) }}</td>
          </tr>
          <tr v-if="rows.length === 0"><td colspan="5" class="muted">暂无审计记录</td></tr>
        </tbody>
      </table>
      <div class="pager">
        <button class="btn btn-small" :disabled="page <= 1" @click="page--; load()">上一页</button>
        <span class="muted">第 {{ page }} 页</span>
        <button class="btn btn-small" :disabled="!hasMore" @click="page++; load()">下一页</button>
      </div>
    </template>
  </div>
</template>
