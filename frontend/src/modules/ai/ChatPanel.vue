<script setup lang="ts">
import { computed, nextTick, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import type { ChatResponse, CorePackOut, DeviceHit, NativeEngineOut, PyPackageOut } from './types';

/**
 * 模型状态 + 对话面板（阶段 D 第四期）。
 * 旧页面（12-ai-studio/04-cert-and-chat.js）行为：进入页签调 loadChatModelOptions——
 * 模型状态面板由 GET /ai/cores + /ai/packages + /ai/engines 拼出（推理引擎装没装、
 * 当前对话/向量模型、已下载数）；模型下拉只列已下载的 llm，切换调
 * POST /ai/models/active（ai.admin）；对话 POST /ai/chat（ai.run，180s 超时），
 * 勾选「围绕所选设备对话」时带 device_id；三个快捷问题一键发送。
 */

const props = defineProps<{
  device: DeviceHit | null;
}>();

const emit = defineEmits<{
  (e: 'go-models'): void;
}>();

const auth = useAuthStore();

const cores = ref<CorePackOut[]>([]);
const pkgs = ref<PyPackageOut[]>([]);
const engines = ref<NativeEngineOut[]>([]);
const statusLoaded = ref(false);
const statusError = ref('');
const modelHint = ref('');

const downloadedLlms = computed(() => cores.value.filter((c) => c.kind === 'llm' && c.in_db));
const activeLlm = computed(() => cores.value.find((c) => c.kind === 'llm' && c.active));
const activeEmb = computed(() => cores.value.find((c) => c.kind === 'embedding' && c.active));
const downloadedCount = computed(() => cores.value.filter((c) => c.in_db).length);

const enginePkg = computed(() => pkgs.value.find((p) => /^llama-/.test(p.id) && p.installed));
const nativeEngine = computed(() => engines.value.find((e) => e.installed));

function coreName(c: CorePackOut | undefined): string {
  if (!c) return '未设置';
  return (c.name ?? c.id) + (c.in_db ? '' : '（未下载）');
}

async function loadStatus(): Promise<void> {
  statusError.value = '';
  const [c, p, e] = await Promise.all([
    http.get('/ai/cores', { timeout: 15000 }).catch(() => null),
    http.get('/ai/packages', { timeout: 15000 }).catch(() => null),
    http.get('/ai/engines', { timeout: 15000 }).catch(() => null),
  ]);
  cores.value = Array.isArray(c) ? (c as CorePackOut[]) : [];
  pkgs.value = Array.isArray(p) ? (p as PyPackageOut[]) : [];
  engines.value = Array.isArray(e) ? (e as NativeEngineOut[]) : [];
  statusLoaded.value = true;
  if (!c && !p && !e) statusError.value = '状态不可用：后端连不上，或尚未登录。';
  if (downloadedLlms.value.length === 0) {
    modelHint.value = '尚未下载本地大模型——请到“模型下载”页下载一个；没有模型时，对话会回退为规则/离线回复。';
  } else if (activeLlm.value) {
    modelHint.value = `当前使用：${activeLlm.value.name ?? activeLlm.value.id}`;
  } else {
    modelHint.value = '选择一个模型以激活用于对话。';
  }
}

async function setChatModel(coreId: string): Promise<void> {
  if (!coreId) return;
  modelHint.value = '切换模型中…';
  try {
    await http.post('/ai/models/active', { kind: 'llm', core_id: coreId }, { timeout: 15000 });
    await loadStatus();
  } catch (e) {
    modelHint.value = `切换失败：${e instanceof Error ? e.message : e}`;
  }
}

// ---------- 对话 ----------
interface ChatMsg {
  role: 'user' | 'bot';
  text: string;
}

const messages = ref<ChatMsg[]>([]);
const input = ref('');
const sessionId = ref<number | null>(null);
const scopeChecked = ref(true);
const sending = ref(false);
const chatBox = ref<HTMLElement | null>(null);

const QUICK = ['推荐一台能测 H2S 的在线设备', '这台设备有什么问题？', '有哪些设备离线？'];

async function scrollChat(): Promise<void> {
  await nextTick();
  if (chatBox.value) chatBox.value.scrollTop = chatBox.value.scrollHeight;
}

async function sendChat(text?: string): Promise<void> {
  const msg = (text ?? input.value).trim();
  if (!msg || sending.value) return;
  messages.value.push({ role: 'user', text: msg });
  input.value = '';
  const pendingIdx = messages.value.length;
  messages.value.push({ role: 'bot', text: '…' });
  sending.value = true;
  await scrollChat();
  try {
    const res = (await http.post(
      '/ai/chat',
      {
        message: msg,
        session_id: sessionId.value,
        device_id: scopeChecked.value && props.device ? props.device.id : null,
      },
      { timeout: 180000 },
    )) as ChatResponse;
    sessionId.value = res.session_id;
    messages.value[pendingIdx] = { role: 'bot', text: res.answer || res.reply || '(无回答)' };
  } catch (e) {
    const err = e as Error & { httpInfo?: { status: number } };
    const status = err.httpInfo?.status ?? 0;
    let reply: string;
    if (status === 401) reply = '未登录或登录已过期，请先登录后再使用 AI 对话。(HTTP 401)';
    else if (status === 429) reply = '请求过于频繁，请稍后再试。(HTTP 429)';
    else if (status) reply = `AI 对话请求失败（HTTP ${status}）：${err.message}`;
    else reply = `无法连接后端：${err.message}`;
    messages.value[pendingIdx] = { role: 'bot', text: reply };
  } finally {
    sending.value = false;
    await scrollChat();
  }
}

onMounted(loadStatus);
</script>

<template>
  <div>
    <div class="panel" style="margin-top: 0">
      <div class="page-head">
        <strong style="font-size: 14px">模型状态</strong>
        <button class="btn btn-small" @click="loadStatus">刷新</button>
      </div>
      <p v-if="!statusLoaded" class="muted">加载中…</p>
      <p v-else-if="statusError" class="muted">{{ statusError }}</p>
      <div v-else style="font-size: 13px; line-height: 1.9">
        <div>
          推理引擎：
          <span v-if="enginePkg" class="tag tag-g">✔ 已安装 (llama.cpp{{ enginePkg.version ? ` v${enginePkg.version}` : '' }})</span>
          <span v-else-if="nativeEngine" class="tag tag-g">
            ✔ 已安装 (llama.cpp{{ nativeEngine.tag ? ` ${nativeEngine.tag}` : '' }} · 独立安装<template v-if="nativeEngine.verify_ok === false"> · 未验证运行</template>)
          </span>
          <template v-else>
            <span class="tag tag-w">✘ 未安装</span>
            <a href="#" class="link" @click.prevent="emit('go-models')">去下载推理引擎 ↗</a>
          </template>
        </div>
        <div>对话模型：{{ coreName(activeLlm) }}</div>
        <div>向量模型：{{ coreName(activeEmb) }}</div>
        <div>已下载：{{ downloadedCount }} / {{ cores.length }}</div>
      </div>
    </div>

    <div class="toolbar" style="margin-top: 14px">
      <label style="font-size: 13px; color: #666; white-space: nowrap">模型：</label>
      <select
        class="input"
        style="flex: 1"
        :disabled="downloadedLlms.length === 0 || !auth.hasPermission('ai.admin')"
        :value="activeLlm?.id ?? ''"
        @change="setChatModel(($event.target as HTMLSelectElement).value)"
      >
        <option v-if="downloadedLlms.length === 0" value="">尚未下载本地模型</option>
        <option v-for="c in downloadedLlms" :key="c.id" :value="c.id">
          {{ c.name ?? c.id }}{{ c.active ? '（当前）' : '' }}
        </option>
      </select>
      <a href="#" class="link" style="white-space: nowrap; font-size: 13px" @click.prevent="emit('go-models')">下载模型 / 安装引擎 ↗</a>
    </div>
    <p class="muted" style="font-size: 12px">{{ modelHint }}</p>

    <div class="toolbar">
      <label class="check-label">
        <input v-model="scopeChecked" type="checkbox" /> 围绕所选设备对话：<b>{{ device?.device_code ?? '（未选择）' }}</b>
      </label>
    </div>
    <div class="toolbar">
      <button v-for="q in QUICK" :key="q" class="ai-chip" @click="sendChat(q)">{{ q }}</button>
    </div>
    <div ref="chatBox" class="chat-box">
      <div v-for="(m, i) in messages" :key="i" class="chat-msg" :class="m.role">{{ m.text }}</div>
    </div>
    <div class="toolbar" style="margin-top: 10px">
      <input
        v-model="input"
        class="input"
        style="flex: 1"
        placeholder="Ask about analyzer data..."
        @keydown.enter="sendChat()"
      />
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="sending" @click="sendChat()">发送</button>
    </div>
  </div>
</template>
