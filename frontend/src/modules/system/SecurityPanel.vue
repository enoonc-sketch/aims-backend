<script setup lang="ts">
import { computed, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { downloadJson, errMsg } from '@/modules/shared/format';

/**
 * 安全检测面板（阶段 D 第五期，对应旧 sys「Security Check」页签）。
 * POST /system/security-check（超管，只读，数秒）→ 总分汇总（fail/warn/ok 计数）
 * + 逐项结果（fail→warn→ok 排序，可只看问题项，含风险与修复建议）+ JSON 导出。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));

interface SecItem {
  name: string;
  category: string;
  status: string;
  detail: string;
  risk?: string;
  fix?: string;
}

interface SecResult {
  score: number;
  fail: number;
  warn: number;
  ok: number;
  items: SecItem[];
}

const data = ref<SecResult | null>(null);
const running = ref(false);
const error = ref('');
const onlyIssues = ref(false);

const items = computed(() => {
  if (!data.value) return [];
  const order: Record<string, number> = { fail: 0, warn: 1, ok: 2 };
  return [...data.value.items]
    .filter((i) => !onlyIssues.value || i.status !== 'ok')
    .sort((a, b) => (order[a.status] ?? 3) - (order[b.status] ?? 3));
});

const summaryKind = computed(() => (!data.value ? 'normal' : data.value.fail ? 'critical' : data.value.warn ? 'warning' : 'normal'));

async function run(): Promise<void> {
  running.value = true;
  error.value = '';
  try {
    data.value = (await http.post('/system/security-check', {}, { timeout: 60000 })) as SecResult;
  } catch (e) {
    error.value = errMsg(e, '安全检测失败');
  } finally {
    running.value = false;
  }
}

function exportReport(): void {
  if (!data.value) return;
  downloadJson(data.value, `aims-security-check-${new Date().toISOString().slice(0, 10)}.json`);
}

function mark(s: string): string {
  return s === 'ok' ? '✔' : s === 'warn' ? '⚠' : '✘';
}
function markColor(s: string): string {
  return s === 'ok' ? '#52c41a' : s === 'warn' ? '#d48806' : '#f5222d';
}
</script>

<template>
  <div>
    <h3>安全检测</h3>
    <p class="muted">从内部检查本机安装：配置、账号、登录防护、网络、文件、外部接口。只读，约数秒。仅超级管理员。</p>
    <p v-if="!isSuper" class="muted">安全检测仅超级管理员可运行（后端 /system/security-check 为超管接口）。</p>
    <template v-else>
      <div class="toolbar">
        <button class="btn btn-primary" :disabled="running" @click="run">{{ running ? '检测中…' : '运行安全检测' }}</button>
        <label class="check-label"><input v-model="onlyIssues" type="checkbox" /> 只看问题项</label>
        <button class="btn" :disabled="!data" @click="exportReport">导出报告</button>
      </div>
      <p v-if="error" class="form-error">{{ error }}</p>
      <div v-if="data">
        <div class="alert-item" :class="`alert-${summaryKind}`">
          安全评分 {{ data.score }}：失败 {{ data.fail }} 项，警告 {{ data.warn }} 项，通过 {{ data.ok }} 项
        </div>
        <table v-if="items.length" class="table">
          <tbody>
            <tr v-for="(i, idx) in items" :key="idx">
              <td :style="{ color: markColor(i.status), width: '40px' }">{{ mark(i.status) }}</td>
              <td style="width: 26%">
                <strong>{{ i.name }}</strong>
                <div class="muted" style="font-size: 12px">{{ i.category }}</div>
              </td>
              <td>
                {{ i.detail }}
                <div v-if="i.risk" style="font-size: 12px; color: #a8071a">风险：{{ i.risk }}</div>
                <div v-if="i.fix" style="font-size: 12px; color: #2563eb">修复：{{ i.fix }}</div>
              </td>
            </tr>
          </tbody>
        </table>
        <p v-else class="muted">全部通过，没有问题项。</p>
      </div>
      <p v-else-if="!running" class="muted">尚未运行</p>
    </template>
  </div>
</template>
