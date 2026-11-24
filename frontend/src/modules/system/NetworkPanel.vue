<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { errMsg } from '@/modules/shared/format';

/**
 * 网络面板（阶段 D 第五期，对应旧 sys「Network」页签）。
 * - 网络配置：GET /system/network（超管）→ HOST（127.0.0.1/0.0.0.0）/PORT/
 *   ALLOWED_HOSTS/CORS_ORIGINS/TRUSTED_PROXY_IPS/HTTP_PROXY/HTTPS_PROXY/NO_PROXY，
 *   写入 aims.env，重启后生效；改到局域网（0.0.0.0）需 confirm_lan 确认；
 *   pending_restart 的键标黄点；422 逐项 errors 展示（经 http.ts 透传）。
 * - 网络工具：一键诊断 POST /system/network/test（可带当前未保存值与目标
 *   主机:端口）、检测全部网关 POST /network/gateways、DNS 查询 POST /network/dns。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));

interface NetworkData {
  values: Record<string, string>;
  pending_restart?: string[];
  access_urls?: string[];
  env_file?: string;
  changed?: string[];
}

const TEXT_KEYS = ['ALLOWED_HOSTS', 'CORS_ORIGINS', 'TRUSTED_PROXY_IPS', 'HTTP_PROXY', 'HTTPS_PROXY', 'NO_PROXY'] as const;
const KEY_LABEL: Record<string, string> = {
  HOST: '监听地址', PORT: '端口', ALLOWED_HOSTS: '允许的主机名', CORS_ORIGINS: '跨域来源',
  TRUSTED_PROXY_IPS: '可信代理 IP', HTTP_PROXY: 'HTTP 代理', HTTPS_PROXY: 'HTTPS 代理', NO_PROXY: '不走代理',
};
const KEY_HELP: Record<string, string> = {
  ALLOWED_HOSTS: 'aims.local,192.168.1.20（留空不限制）', CORS_ORIGINS: 'https://ui.example.com（留空不允许跨域）',
  TRUSTED_PROXY_IPS: '127.0.0.1,10.0.0.0/8', HTTP_PROXY: 'http://10.0.0.1:8080',
  HTTPS_PROXY: 'http://10.0.0.1:8080', NO_PROXY: '本机地址会自动加入',
};

const data = ref<NetworkData | null>(null);
const form = ref<Record<string, string>>({});
const loading = ref(true);
const msg = ref('');
const msgKind = ref<'normal' | 'warning' | 'critical'>('normal');
const fieldErrors = ref<Record<string, string>>({});

function show(kind: typeof msgKind.value, text: string): void {
  msgKind.value = kind;
  msg.value = text;
}

async function load(): Promise<void> {
  loading.value = true;
  try {
    const d = (await http.get('/system/network', { timeout: 15000 })) as NetworkData;
    data.value = d;
    form.value = { HOST: d.values.HOST || '127.0.0.1', PORT: d.values.PORT || '8000' };
    for (const k of TEXT_KEYS) form.value[k] = d.values[k] || '';
    if (d.pending_restart?.length) show('warning', `以下改动需重启 AIMS 后生效：${d.pending_restart.join(', ')}`);
    else show('normal', '');
  } catch (e) {
    show('critical', `网络配置加载失败：${errMsg(e)}`);
  } finally {
    loading.value = false;
  }
}

function collect(): Record<string, string> {
  const out: Record<string, string> = {};
  const v = data.value?.values ?? {};
  for (const [k, val] of Object.entries(form.value)) {
    if (String(val).trim() !== String(v[k] ?? '')) out[k] = String(val).trim();
  }
  return out;
}

async function save(): Promise<void> {
  fieldErrors.value = {};
  const vals = collect();
  if (!Object.keys(vals).length) {
    show('normal', '没有改动。');
    return;
  }
  const lan = vals.HOST === '0.0.0.0' && data.value?.values.HOST !== '0.0.0.0';
  if (lan && !window.confirm('改为监听 0.0.0.0 后，局域网内其他设备也能访问 AIMS。确认继续？')) return;
  try {
    const r = (await http.put('/system/network', { values: vals, confirm_lan: lan }, { timeout: 20000 })) as NetworkData;
    data.value = r;
    form.value = { HOST: r.values.HOST || '127.0.0.1', PORT: r.values.PORT || '8000' };
    for (const k of TEXT_KEYS) form.value[k] = r.values[k] || '';
    show('warning', `已保存 ${(r.changed ?? []).length} 项，重启 AIMS 后生效（托盘 → 重启服务）。`);
  } catch (e) {
    const info = (e as Error & { httpInfo?: { errors?: Record<string, string> } }).httpInfo;
    if (info?.errors) fieldErrors.value = info.errors;
    show('critical', `保存失败：${errMsg(e)}`);
  }
}

// ---------- 网络工具 ----------
interface ToolRow {
  name: string;
  status: 'ok' | 'warn' | 'fail';
  detail: string;
}

const toolTitle = ref('');
const toolRows = ref<ToolRow[]>([]);
const toolBusy = ref(false);
const toolError = ref('');
const dnsName = ref('');
const target = ref('');

function mark(s: string): string {
  return s === 'ok' ? '✔' : s === 'warn' ? '⚠' : '✘';
}
function markColor(s: string): string {
  return s === 'ok' ? '#52c41a' : s === 'warn' ? '#d48806' : '#f5222d';
}

async function diagnose(withTarget: boolean): Promise<void> {
  toolBusy.value = true;
  toolError.value = '';
  toolRows.value = [];
  try {
    const body: Record<string, unknown> = { values: collect() };
    if (withTarget) body.target = target.value.trim();
    const r = (await http.post('/system/network/test', body, { timeout: 30000 })) as {
      checks: { name: string; status: string; detail: string }[];
    };
    toolTitle.value = '一键诊断';
    toolRows.value = (r.checks ?? []).map((c) => ({ name: c.name, status: c.status as ToolRow['status'], detail: c.detail }));
  } catch (e) {
    toolError.value = errMsg(e, '诊断失败');
  } finally {
    toolBusy.value = false;
  }
}

async function checkGateways(): Promise<void> {
  toolBusy.value = true;
  toolError.value = '';
  toolRows.value = [];
  try {
    const r = (await http.post('/system/network/gateways', {}, { timeout: 60000 })) as {
      total: number;
      reachable: number;
      results: { code: string; name?: string; ok: boolean; host?: string; ip_address?: string; port?: number; protocol?: string; detail: string }[];
    };
    if (!r.total) {
      toolTitle.value = '检测全部网关';
      toolRows.value = [{ name: '暂无网关', status: 'warn', detail: '' }];
      return;
    }
    toolTitle.value = `网关连通性：${r.reachable}/${r.total} 可达`;
    toolRows.value = (r.results ?? []).map((g) => ({
      name: `${g.code} ${g.name ?? ''}`,
      status: g.ok ? 'ok' : 'fail',
      detail: `${g.host || g.ip_address || '-'}${g.port ? `:${g.port}` : ''}  ${g.protocol ?? ''}  ${g.detail}`,
    }));
  } catch (e) {
    toolError.value = errMsg(e, '网关检测失败');
  } finally {
    toolBusy.value = false;
  }
}

async function dnsLookup(): Promise<void> {
  toolBusy.value = true;
  toolError.value = '';
  toolRows.value = [];
  try {
    const r = (await http.post('/system/network/dns', { name: dnsName.value.trim() || 'github.com' }, { timeout: 15000 })) as {
      results: { name: string; ok: boolean; addresses?: string[]; kinds?: string[]; ms?: number; error?: string }[];
    };
    toolTitle.value = 'DNS 查询';
    toolRows.value = (r.results ?? []).map((x) => ({
      name: x.name,
      status: x.ok ? 'ok' : 'fail',
      detail: x.ok ? `${(x.addresses ?? []).map((a, i) => `${a}（${(x.kinds ?? [])[i] ?? ''}）`).join(', ')}  ${x.ms} ms` : (x.error ?? ''),
    }));
  } catch (e) {
    toolError.value = errMsg(e, 'DNS 查询失败');
  } finally {
    toolBusy.value = false;
  }
}

onMounted(() => {
  if (isSuper.value) void load();
  else loading.value = false;
});
</script>

<template>
  <div>
    <h3>网络配置</h3>
    <p class="muted">写入 aims.env，重启 AIMS 后生效（托盘 → 重启服务）。仅超级管理员；每次改动都记审计。</p>
    <p v-if="!isSuper" class="muted">网络配置仅超级管理员可查看与修改（后端 /system/network 为超管接口）。</p>
    <template v-else>
      <p v-if="loading" class="muted">加载中…</p>
      <template v-else-if="data">
        <table class="table">
          <tbody>
            <tr>
              <td style="width: 34%">
                <strong>{{ KEY_LABEL.HOST }}</strong>
                <div class="muted" style="font-size: 12px"><code>HOST</code><span v-if="data.pending_restart?.includes('HOST')" style="color: #d48806"> ●</span></div>
              </td>
              <td>
                <select v-model="form.HOST" class="input">
                  <option value="127.0.0.1">仅本机（127.0.0.1）</option>
                  <option value="0.0.0.0">局域网（0.0.0.0）</option>
                </select>
                <div v-if="fieldErrors.HOST" style="font-size: 12px; color: #f5222d">{{ fieldErrors.HOST }}</div>
              </td>
            </tr>
            <tr>
              <td>
                <strong>{{ KEY_LABEL.PORT }}</strong>
                <div class="muted" style="font-size: 12px"><code>PORT</code><span v-if="data.pending_restart?.includes('PORT')" style="color: #d48806"> ●</span></div>
              </td>
              <td>
                <input v-model="form.PORT" class="input" type="number" min="1024" max="65535" style="width: 120px" />
                <div v-if="fieldErrors.PORT" style="font-size: 12px; color: #f5222d">{{ fieldErrors.PORT }}</div>
              </td>
            </tr>
            <tr v-for="k in TEXT_KEYS" :key="k">
              <td>
                <strong>{{ KEY_LABEL[k] }}</strong>
                <div class="muted" style="font-size: 12px"><code>{{ k }}</code><span v-if="data.pending_restart?.includes(k)" style="color: #d48806"> ●</span></div>
              </td>
              <td>
                <input v-model="form[k]" class="input" style="width: 100%; max-width: 420px" :placeholder="KEY_HELP[k]" />
                <div v-if="fieldErrors[k]" style="font-size: 12px; color: #f5222d">{{ fieldErrors[k] }}</div>
              </td>
            </tr>
          </tbody>
        </table>
        <p v-if="data.access_urls?.length" class="muted" style="font-size: 12px">访问地址：{{ data.access_urls.join('  ') }}</p>
        <p v-if="data.env_file" class="muted" style="font-size: 12px">配置文件：{{ data.env_file }}</p>
        <div class="panel-actions">
          <button class="btn btn-primary" @click="save">保存</button>
          <button class="btn" @click="load">重新加载</button>
        </div>
      </template>
      <div v-if="msg" class="alert-item" :class="`alert-${msgKind}`" style="margin-top: 12px">{{ msg }}</div>

      <hr style="margin: 20px 0; border: 0; border-top: 1px solid #eee" />
      <h3>网络工具</h3>
      <div class="toolbar">
        <button class="btn btn-primary" :disabled="toolBusy" @click="diagnose(false)">一键诊断</button>
        <button class="btn" :disabled="toolBusy" @click="checkGateways">检测全部网关</button>
        <input v-model="dnsName" class="input" placeholder="DNS: github.com" style="width: 180px" />
        <button class="btn" :disabled="toolBusy" @click="dnsLookup">DNS 查询</button>
        <input v-model="target" class="input" placeholder="192.168.1.10:502" style="width: 180px" />
        <button class="btn" :disabled="toolBusy" @click="diagnose(true)">测试目标</button>
      </div>
      <p v-if="toolBusy" class="muted">运行中…</p>
      <p v-else-if="toolError" class="form-error">{{ toolError }}</p>
      <div v-else-if="toolRows.length">
        <h3>{{ toolTitle }}</h3>
        <table class="table">
          <tbody>
            <tr v-for="(r, i) in toolRows" :key="i">
              <td style="width: 30%">{{ r.name }}</td>
              <td :style="{ color: markColor(r.status), width: '40px' }">{{ mark(r.status) }}</td>
              <td class="cell-msg">{{ r.detail }}</td>
            </tr>
          </tbody>
        </table>
      </div>
    </template>
  </div>
</template>
