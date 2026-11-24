<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import type { PyPackageOut } from './types';

/**
 * 模型引擎面板（阶段 D 第四期）。
 * 旧页面（13-ai-models/01-tabs-and-packs.js loadPyPackages）行为：顶部引擎状态条
 * （llama-* 包是否已装），下方 GET /ai/packages 按 aiIsEnginePkg 分成
 * 「推理引擎（pip 安装）」与「其他分析依赖」两组卡片；安装调
 * POST /ai/packages/{id}/install（超管接口，20 分钟超时，日志尾部回显，
 * 装完提示重启后端）。旧页面「模型下载」页签里还有一份同样的 pip 引擎列表，
 * Vue 版只在引擎页签保留一份（避免两处重复渲染），差异在报告中注明。
 */

const emit = defineEmits<{
  (e: 'go-models'): void;
}>();

const auth = useAuthStore();

const pkgs = ref<PyPackageOut[]>([]);
const statusText = ref('');
const loading = ref(true);
const busyIds = ref<Set<string>>(new Set());
const logs = ref<Record<string, string>>({});

const isSuperuser = computed(() => Boolean(auth.user?.is_superuser));

function isEnginePkg(p: PyPackageOut): boolean {
  return /^llama-/.test(p.id);
}

const enginePkgs = computed(() => pkgs.value.filter(isEnginePkg));
const depPkgs = computed(() => pkgs.value.filter((p) => !isEnginePkg(p)));
const installedEngine = computed(() => enginePkgs.value.find((p) => p.installed));

async function loadPackages(): Promise<void> {
  loading.value = true;
  statusText.value = '正在加载安装包状态...';
  try {
    const rows = (await http.get('/ai/packages', { timeout: 15000 })) as PyPackageOut[];
    pkgs.value = Array.isArray(rows) ? rows : [];
    const n = enginePkgs.value.filter((p) => p.installed).length;
    statusText.value = `共 ${enginePkgs.value.length} 个推理引擎版本可选，已安装 ${n} 个。`;
  } catch (e) {
    pkgs.value = [];
    statusText.value = e instanceof Error ? e.message : '加载失败';
  } finally {
    loading.value = false;
  }
}

async function installPkg(p: PyPackageOut): Promise<void> {
  busyIds.value.add(p.id);
  logs.value[p.id] = '';
  try {
    const body = (await http.post(`/ai/packages/${encodeURIComponent(p.id)}/install`, undefined, {
      timeout: 20 * 60 * 1000,
    })) as { log_tail?: string };
    if (body?.log_tail) logs.value[p.id] = String(body.log_tail).slice(-1000);
    window.alert('安装完成！建议重启后端服务以确保生效。');
    await loadPackages();
  } catch (e) {
    const msg = e instanceof Error ? e.message : '未知错误';
    logs.value[p.id] = msg;
    window.alert(`安装失败：${msg}`);
  } finally {
    busyIds.value.delete(p.id);
  }
}

onMounted(loadPackages);
</script>

<template>
  <div>
    <div class="engine-banner" :class="installedEngine ? 'ok' : 'warn'">
      <strong style="font-size: 14px">推理引擎：</strong>
      <span v-if="loading" class="muted">加载中…</span>
      <span v-else-if="installedEngine">
        ✔ 已安装 (llama.cpp{{ installedEngine.version ? ` v${installedEngine.version}` : '' }}) — 已下载的 GGUF 模型可在「模型状态」中使用。
      </span>
      <span v-else>✘ 未安装 — GGUF 模型需要推理引擎才能运行，请在下方「推理引擎」中安装。</span>
      <span style="margin-left: auto; display: flex; gap: 14px; font-size: 13px">
        <a href="#" class="link" @click.prevent="emit('go-models')">模型下载</a>
      </span>
    </div>

    <h3 style="margin: 0 0 4px">推理引擎</h3>
    <p class="muted">
      运行上面下载的 GGUF 模型，需要先安装对应的推理引擎。根据你的硬件选一个安装，装完建议重启后端服务。安装需要管理员账号，且仅在源码/开发模式运行时可用——如果是打包后的 EXE，需要修改 requirements-exe-ai.txt 并重新运行 build_exe.bat 打包。
    </p>
    <p class="muted" style="font-size: 12px">{{ statusText }}</p>

    <div class="card-grid">
      <div v-for="p in enginePkgs" :key="p.id" class="model-card">
        <div class="model-card-h">
          <strong>{{ p.name }}</strong>
          <span v-if="p.installed" class="tag tag-g">已安装{{ p.version ? ` v${p.version}` : '' }}</span>
          <span v-else class="tag tag-o">未安装</span>
        </div>
        <p class="model-purpose">{{ p.description }}</p>
        <button
          v-if="isSuperuser"
          class="btn btn-primary"
          style="width: 100%"
          :disabled="busyIds.has(p.id) || !p.installable"
          @click="installPkg(p)"
        >
          {{ busyIds.has(p.id) ? '安装中...(可能需要几分钟)' : p.installable ? '安装' : '已内置（安装版不可在线安装）' }}
        </button>
        <div v-if="logs[p.id]" class="pkg-log">{{ logs[p.id] }}</div>
      </div>
    </div>

    <h3 style="margin: 24px 0 4px">其他分析依赖</h3>
    <p class="muted">异常检测与趋势预测会用到。</p>
    <div class="card-grid">
      <div v-for="p in depPkgs" :key="p.id" class="model-card">
        <div class="model-card-h">
          <strong>{{ p.name }}</strong>
          <span v-if="p.installed" class="tag tag-g">已安装{{ p.version ? ` v${p.version}` : '' }}</span>
          <span v-else class="tag tag-o">未安装</span>
        </div>
        <p class="model-purpose">{{ p.description }}</p>
        <button
          v-if="isSuperuser"
          class="btn btn-primary"
          style="width: 100%"
          :disabled="busyIds.has(p.id) || !p.installable"
          @click="installPkg(p)"
        >
          {{ busyIds.has(p.id) ? '安装中...(可能需要几分钟)' : p.installable ? '安装' : '已内置（安装版不可在线安装）' }}
        </button>
        <div v-if="logs[p.id]" class="pkg-log">{{ logs[p.id] }}</div>
      </div>
    </div>
  </div>
</template>
