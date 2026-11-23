<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue';
import { http, type HttpErrorInfo } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { blobDownload, errMsg } from '@/modules/shared/format';

/**
 * 高级设置面板（阶段 D 第五期，对应旧 sys「Advanced」页签，settings_registry 登记项）。
 * - GET /system/advanced（登录可读）→ groups + items（类型/范围/默认值/生效值）；
 *   非超管只读（输入禁用、无保存栏，与旧 advReadOnly 一致）。
 * - 编辑只收集改动项，前端按登记规则先校验（int 范围、url 格式），整批
 *   PUT /system/advanced {values}（超管）；后端整批校验，422 时 detail 为
 *   {message, errors:{key:原因}}，经 http.ts 解析后逐项标红展示（本期补 errors 透传）。
 * - 单项/全部恢复默认 POST /advanced/reset；导出 GET /advanced/export（blob）；
 *   导入先 dry_run 预览再确认 POST /advanced/import（格式 aims-settings）。
 * - 数据保留预览/执行：POST /advanced/retention/preview（可带未保存的保留天数
 *   改动）与 /run?confirm=true（有未保存改动时先拦截，与旧一致）。
 * - 有未保存改动时离开页面提示（beforeunload，与旧一致）。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));

interface AdvItem {
  key: string;
  group: string;
  label: string;
  label_en: string;
  type: string;
  default: unknown;
  min?: number | null;
  max?: number | null;
  unit?: string | null;
  help?: string | null;
  stored?: string | null;
  effective: unknown;
  is_default: boolean;
  stored_invalid: boolean;
}

interface AdvData {
  groups: { id: string; label: string; label_en: string }[];
  items: AdvItem[];
  changed?: string[];
  reset?: string[];
}

const data = ref<AdvData | null>(null);
const edits = ref<Record<string, string>>({});
const serverErrors = ref<Record<string, string>>({});
const loading = ref(true);
const loadError = ref('');
const msg = ref('');
const msgKind = ref<'normal' | 'warning' | 'critical'>('normal');
const search = ref('');
const onlyChanged = ref(false);
const saving = ref(false);

function show(kind: typeof msgKind.value, text: string): void {
  msgKind.value = kind;
  msg.value = text;
}

function curVal(it: AdvItem): string {
  return Object.prototype.hasOwnProperty.call(edits.value, it.key)
    ? edits.value[it.key]
    : String(it.effective ?? '');
}

function check(it: AdvItem, raw: string): string {
  const s = String(raw ?? '').trim();
  if (it.type === 'int') {
    if (!/^-?\d+$/.test(s)) return '必须是整数';
    const n = Number(s);
    if (it.min != null && n < it.min) return `不能小于 ${it.min}`;
    if (it.max != null && n > it.max) return `不能大于 ${it.max}`;
  } else if (it.type === 'url' && s) {
    if (!/^https?:\/\/[^\s/]+/i.test(s)) return '必须是 http(s):// 开头的完整地址';
  }
  return '';
}

function itemError(it: AdvItem): string {
  if (serverErrors.value[it.key]) return serverErrors.value[it.key];
  return Object.prototype.hasOwnProperty.call(edits.value, it.key) ? check(it, edits.value[it.key]) : '';
}

const dirtyCount = computed(() => Object.keys(edits.value).length);
const hasClientErrors = computed(() =>
  (data.value?.items ?? []).some(
    (it) => Object.prototype.hasOwnProperty.call(edits.value, it.key) && check(it, edits.value[it.key]),
  ),
);

function onEdit(it: AdvItem, value: string): void {
  const next = { ...edits.value };
  if (String(value).trim() === String(it.effective ?? '')) delete next[it.key];
  else next[it.key] = value;
  edits.value = next;
  if (serverErrors.value[it.key]) {
    const se = { ...serverErrors.value };
    delete se[it.key];
    serverErrors.value = se;
  }
}

const visibleGroups = computed(() => {
  if (!data.value) return [];
  const q = search.value.trim().toLowerCase();
  return data.value.groups
    .map((g) => ({
      group: g,
      items: data.value!.items.filter((it) => {
        if (it.group !== g.id) return false;
        if (onlyChanged.value && it.is_default && !Object.prototype.hasOwnProperty.call(edits.value, it.key)) return false;
        if (!q) return true;
        return `${it.key} ${it.label} ${it.label_en} ${it.help ?? ''}`.toLowerCase().includes(q);
      }),
    }))
    .filter((x) => x.items.length > 0);
});

async function load(): Promise<void> {
  loading.value = true;
  loadError.value = '';
  try {
    data.value = (await http.get('/system/advanced', { timeout: 15000 })) as AdvData;
    edits.value = {};
    serverErrors.value = {};
    if (!isSuper.value) show('warning', '只有超级管理员能修改高级设置，当前为只读。');
    else show('normal', '');
  } catch (e) {
    loadError.value = `高级设置加载失败：${errMsg(e)}`;
  } finally {
    loading.value = false;
  }
}

function applyResp(resp: AdvData, text: string): void {
  data.value = { groups: resp.groups, items: resp.items };
  edits.value = {};
  serverErrors.value = {};
  show('normal', text);
  for (const it of resp.items ?? []) {
    if (it.key === 'ui.refresh_interval') {
      try {
        localStorage.setItem('aims_refresh_interval', String(it.effective));
      } catch { /* ignore */ }
    }
    if (it.key === 'ui.api_endpoint') {
      try {
        localStorage.setItem('aims_api_endpoint', String(it.effective ?? ''));
      } catch { /* ignore */ }
    }
  }
}

function errText(e: unknown): string {
  const info = (e as Error & { httpInfo?: HttpErrorInfo }).httpInfo;
  if (info?.status === 403) return '只有超级管理员能修改高级设置。';
  return `保存失败：${errMsg(e)}`;
}

async function save(): Promise<void> {
  if (!dirtyCount.value) {
    show('normal', '没有改动。');
    return;
  }
  if (hasClientErrors.value) return;
  saving.value = true;
  try {
    const r = (await http.put('/system/advanced', { values: edits.value }, { timeout: 20000 })) as AdvData;
    applyResp(r, `已保存 ${(r.changed ?? []).length} 项改动。`);
  } catch (e) {
    const info = (e as Error & { httpInfo?: HttpErrorInfo }).httpInfo;
    if (info?.errors) {
      serverErrors.value = info.errors;
      show('critical', `${info.message}（${Object.keys(info.errors).length} 项不合法，已逐项标出）`);
    } else {
      show('critical', errText(e));
    }
  } finally {
    saving.value = false;
  }
}

async function reset(keys: string[], ask: string): Promise<void> {
  if (!window.confirm(ask)) return;
  try {
    const r = (await http.post('/system/advanced/reset', { keys }, { timeout: 20000 })) as AdvData;
    applyResp(r, `已恢复默认：${(r.reset ?? []).join(', ') || '—'}`);
  } catch (e) {
    show('critical', errText(e));
  }
}

async function exportSettings(): Promise<void> {
  try {
    await blobDownload('/system/advanced/export', `aims-settings-${new Date().toISOString().slice(0, 10)}.json`);
  } catch (e) {
    show('critical', errText(e));
  }
}

const importInput = ref<HTMLInputElement | null>(null);

async function importSettings(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  if (file.size > 1024 * 1024) {
    show('critical', '导入文件不合法（超过 1MB）。');
    return;
  }
  let body: { format?: string; values?: Record<string, unknown> };
  try {
    body = JSON.parse(await file.text()) as typeof body;
  } catch {
    show('critical', '导入文件不是合法 JSON。');
    return;
  }
  if (!body || body.format !== 'aims-settings' || typeof body.values !== 'object') {
    show('critical', '导入文件格式不对（应为 aims-settings 导出文件）。');
    return;
  }
  try {
    const p = (await http.post('/system/advanced/import?dry_run=true', body, { timeout: 20000 })) as {
      errors?: Record<string, string>;
      would_change?: string[];
    };
    const errs = Object.keys(p.errors ?? {});
    if (errs.length) {
      show('critical', `导入校验失败：${errs.map((k) => `${k}：${p.errors![k]}`).join('；')}`);
      return;
    }
    if (!(p.would_change ?? []).length) {
      show('normal', '导入内容与当前设置一致，没有需要改动的项。');
      return;
    }
    if (!window.confirm(`将改动 ${p.would_change!.length} 项：${p.would_change!.join(', ')}。确认导入？`)) return;
    const r = (await http.post('/system/advanced/import', body, { timeout: 20000 })) as AdvData;
    applyResp(r, `已导入并保存 ${(r.changed ?? []).length} 项改动。`);
  } catch (e) {
    show('critical', errText(e));
  }
}

// ---------- 数据保留 ----------
interface RetentionItem {
  table: string;
  setting: string;
  days: number;
  rows_to_delete: number;
  rows_total: number;
}

const retentionItems = ref<RetentionItem[] | null>(null);
const retentionBusy = ref(false);

async function retentionPreview(): Promise<void> {
  const over: Record<string, string> = {};
  for (const [k, v] of Object.entries(edits.value)) {
    if (/_retention_days$/.test(k)) over[k] = v;
  }
  retentionBusy.value = true;
  try {
    const r = (await http.post('/system/advanced/retention/preview', over, { timeout: 60000 })) as { items: RetentionItem[] };
    retentionItems.value = r.items ?? [];
  } catch (e) {
    show('critical', errText(e));
  } finally {
    retentionBusy.value = false;
  }
}

async function retentionRun(): Promise<void> {
  if (Object.keys(edits.value).some((k) => /_retention_days$/.test(k))) {
    show('warning', '保留天数有未保存的改动，请先保存再执行清理。');
    return;
  }
  if (!window.confirm('立即按当前保留天数执行一次清理？过期数据将被删除。')) return;
  try {
    const r = (await http.post('/system/advanced/retention/run?confirm=true', null, { timeout: 300000 })) as { total?: number };
    show('normal', `清理完成，共删除 ${Number(r.total ?? 0)} 行。`);
    await retentionPreview();
  } catch (e) {
    show('critical', errText(e));
  }
}

function beforeUnload(ev: BeforeUnloadEvent): void {
  if (Object.keys(edits.value).length) {
    ev.preventDefault();
    ev.returnValue = '高级设置有未保存的改动，确定离开？';
  }
}

onMounted(() => {
  window.addEventListener('beforeunload', beforeUnload);
  void load();
});
onBeforeUnmount(() => window.removeEventListener('beforeunload', beforeUnload));
</script>

<template>
  <div>
    <h3>高级设置</h3>
    <p class="muted">带类型、范围和默认值的登记项。只有超级管理员能修改；每次改动都会记审计（新旧值）。</p>
    <div class="toolbar">
      <input v-model="search" class="input" placeholder="搜索设置项" style="flex: 1; min-width: 180px" />
      <label class="check-label"><input v-model="onlyChanged" type="checkbox" /> 只看已改动</label>
      <button class="btn" @click="load">重新加载</button>
    </div>
    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="loadError" class="form-error">{{ loadError }}</p>
    <template v-else-if="data">
      <div v-for="{ group, items } in visibleGroups" :key="group.id">
        <h3>{{ group.label }}</h3>
        <table class="table">
          <tbody>
            <tr v-for="it in items" :key="it.key">
              <td style="width: 42%">
                <div>
                  <strong>{{ it.label }}</strong>
                  <span v-if="!it.is_default" style="font-size: 11px; color: #2563eb"> ●</span>
                </div>
                <div class="muted" style="font-size: 12px">
                  <code>{{ it.key }}</code>
                  <span v-if="it.min != null || it.max != null"> [{{ it.min ?? '' }}–{{ it.max ?? '' }}]</span>
                </div>
                <div v-if="it.help" class="muted" style="font-size: 12px">{{ it.help }}</div>
                <div v-if="it.stored_invalid" style="font-size: 12px; color: #d48806">已存值不合法（{{ it.stored }}），当前按默认值生效</div>
              </td>
              <td>
                <input
                  class="input"
                  :type="it.type === 'int' ? 'number' : 'text'"
                  :value="curVal(it)"
                  :min="it.min ?? undefined"
                  :max="it.max ?? undefined"
                  :disabled="!isSuper"
                  :style="{
                    width: '180px',
                    borderColor: itemError(it) ? '#f5222d' : Object.prototype.hasOwnProperty.call(edits, it.key) ? '#2563eb' : undefined,
                  }"
                  @input="onEdit(it, ($event.target as HTMLInputElement).value)"
                />
                {{ it.unit || '' }}
                <div v-if="itemError(it)" style="font-size: 12px; color: #f5222d">{{ itemError(it) }}</div>
                <div class="muted" style="font-size: 12px">默认：{{ it.default === '' ? '—' : it.default }}</div>
              </td>
              <td style="width: 90px">
                <button v-if="isSuper && !it.is_default" class="btn btn-small" @click="reset([it.key], `恢复该项为默认值？\n${it.key}`)">恢复默认</button>
              </td>
            </tr>
          </tbody>
        </table>
      </div>
      <p v-if="visibleGroups.length === 0" class="muted">没有匹配的设置项</p>

      <div v-if="isSuper" class="panel-actions" style="border-top: 1px solid #eee; padding-top: 12px">
        <span v-if="dirtyCount" class="muted">{{ dirtyCount }} 项未保存改动</span>
        <button class="btn btn-primary" :disabled="!dirtyCount || hasClientErrors || saving" @click="save">保存改动</button>
        <button class="btn" @click="edits = {}; serverErrors = {}; show('normal', '')">放弃改动</button>
        <button class="btn" @click="reset([], '恢复全部登记项为默认值？')">全部恢复默认</button>
        <button class="btn" @click="exportSettings">导出</button>
        <button class="btn" @click="importInput?.click()">导入</button>
        <input ref="importInput" type="file" accept=".json,application/json" style="display: none" @change="importSettings" />
      </div>
      <div v-if="msg" class="alert-item" :class="`alert-${msgKind}`" style="margin-top: 12px">{{ msg }}</div>

      <div v-if="isSuper" style="margin-top: 20px">
        <h3>数据保留预览</h3>
        <p class="muted">按表单里当前的值（含未保存改动）统计会被删的行数；点「立即清理」之前不会删任何数据。</p>
        <div class="toolbar">
          <button class="btn" :disabled="retentionBusy" @click="retentionPreview">预览清理</button>
          <button class="btn" @click="retentionRun">立即清理</button>
        </div>
        <table v-if="retentionItems" class="table">
          <thead><tr><th>表</th><th>保留天数</th><th>将删除行数</th><th>总行数</th></tr></thead>
          <tbody>
            <tr v-for="x in retentionItems" :key="x.table">
              <td>{{ x.table }}<div class="muted" style="font-size: 12px"><code>{{ x.setting }}</code></div></td>
              <td>
                {{ Number(x.days) }}
                <span v-if="Object.prototype.hasOwnProperty.call(edits, x.setting)" style="color: #d48806; font-size: 12px">（含未保存改动）</span>
              </td>
              <td :style="x.rows_to_delete ? { color: '#f5222d', fontWeight: '600' } : {}">{{ Number(x.rows_to_delete) }}</td>
              <td>{{ Number(x.rows_total) }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </template>
  </div>
</template>
