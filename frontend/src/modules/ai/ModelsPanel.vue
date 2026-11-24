<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import {
  fmtBytes,
  type CorePackOut,
  type DownloadMirrorsOut,
  type ModelRecommendResponse,
  type NativeEngineOut,
} from './types';

/**
 * 模型下载面板（阶段 D 第四期）。
 * 旧页面（13-ai-models）行为：进入页签 refreshAiModels——GET /ai/cores 渲染
 * 核心包卡片（下载 POST /ai/cores/{id}/download，设为当前 POST /ai/models/active，
 * 均为 ai.admin；llm/embedding 下载给 30 分钟超时），同时
 * GET /ai/models/recommend 渲染按本机硬件的推荐框（prefer=minimal/small、
 * 海外优先开关），并加载独立引擎（GET /ai/engines，安装/卸载为超管接口）。
 * 本期另把后端已有的全部下载/卸载模型/删除模型/扫描本地模型按钮补上
 * （旧卡片未暴露，属增量 UI；删除与扫描为超管接口，仅超管可见）。
 * 旧页面后端不可达时回退内置演示包列表，Vue 版不造演示数据，直接报错。
 */

const auth = useAuthStore();

const cores = ref<CorePackOut[]>([]);
const statusText = ref('');
const loading = ref(true);
const busyIds = ref<Set<string>>(new Set());

const reco = ref<ModelRecommendResponse | null>(null);
// 后端 prefer 只接受 small|quality（Query pattern）；旧前端默认传 minimal 会被 422
// 拒绝、推荐框直接隐藏。Vue 版改用合法值：small=小模型优先，quality=质量优先。
const recoPrefer = ref<'small' | 'quality'>('small');
const recoOverseas = ref(false);

const engines = ref<NativeEngineOut[]>([]);
const engineStatus = ref('');
const engineBusy = ref<Set<string>>(new Set());
const engineLogs = ref<Record<string, string>>({});

// 下载镜像策略（后端 GET/PUT /ai/download-mirrors）：默认镜像优先，
// 国内下载更快；改完立即生效，下次下载起用。
const mirrors = ref<DownloadMirrorsOut | null>(null);
const mirrorStatus = ref('');

function sourceHost(url: string | null | undefined): string {
  if (!url) return '';
  try {
    return new URL(url).host;
  } catch {
    return url;
  }
}

function mirrorLabels(c: CorePackOut): string {
  const labels = (c.download_sources ?? []).map((s) => s.label);
  return [...new Set(labels)].join('、');
}

async function loadMirrors(): Promise<void> {
  try {
    mirrors.value = (await http.get('/ai/download-mirrors', { timeout: 15000 })) as DownloadMirrorsOut;
  } catch {
    mirrors.value = null;
  }
}

async function saveMirrorMode(mode: string): Promise<void> {
  mirrorStatus.value = '正在保存镜像设置...';
  try {
    mirrors.value = (await http.put('/ai/download-mirrors', { mode }, { timeout: 15000 })) as DownloadMirrorsOut;
    mirrorStatus.value = `已切换为「${mirrors.value.modes.find((m) => m.id === mirrors.value?.mode)?.label ?? mode}」，下次下载起生效。`;
  } catch (e) {
    mirrorStatus.value = `保存失败：${e instanceof Error ? e.message : e}`;
  }
}

const KIND_LABELS: Record<string, string> = {
  ai: 'AI Core (rule/config)',
  data: 'Data Analysis',
  llm: 'Real Local LLM',
  embedding: 'Real Embedding Model',
};

const FIT_LABELS: Record<string, string> = {
  comfortable: '内存充足',
  tight: '内存紧张但可用',
  insufficient: '内存不足',
  unknown: '未知',
};

const SPEED_LABELS: Record<string, string> = {
  fast: '速度快',
  medium: '速度中等',
  slow: '在此CPU上会较慢',
};

const isSuperuser = computed(() => Boolean(auth.user?.is_superuser));

function isModel(c: CorePackOut): boolean {
  return c.kind === 'llm' || c.kind === 'embedding';
}

function coreMeta(c: CorePackOut): string {
  const saved = c.downloaded_at ? new Date(c.downloaded_at).toLocaleString() : '';
  return c.in_db
    ? `File: ${c.filename ?? ''} · ${fmtBytes(c.size_bytes)} · ${c.license ?? ''}${saved ? ` · saved ${saved}` : ''}`
    : `File: ${c.filename ?? ''} · ~${fmtBytes(c.size_bytes)} to download · ${c.license ?? ''}`;
}

async function loadCores(): Promise<void> {
  loading.value = true;
  try {
    const rows = (await http.get('/ai/cores', { timeout: 15000 })) as CorePackOut[];
    cores.value = Array.isArray(rows) ? rows : [];
    const inDb = cores.value.filter((c) => c.in_db).length;
    const llmActive = cores.value.find((c) => c.kind === 'llm' && c.active);
    const embActive = cores.value.find((c) => c.kind === 'embedding' && c.active);
    statusText.value =
      `Loaded ${cores.value.length} packs · ${inDb} already downloaded. ` +
      (llmActive ? `Active chat LLM: ${llmActive.name ?? llmActive.id}${llmActive.in_db ? '' : ' (not downloaded yet)'}` : '') +
      (embActive ? ` · Active embedding: ${embActive.name ?? embActive.id}${embActive.in_db ? '' : ' (not downloaded yet)'}` : '') +
      '. Real LLM/embedding downloads are large (100MB–5GB) and can take a while — keep this tab open.';
  } catch (e) {
    cores.value = [];
    statusText.value = `加载失败：${e instanceof Error ? e.message : e}`;
  } finally {
    loading.value = false;
  }
}

async function loadReco(): Promise<void> {
  try {
    reco.value = (await http.get('/ai/models/recommend', {
      params: { prefer: recoPrefer.value, overseas_first: recoOverseas.value, lang: 'zh' },
      timeout: 15000,
    })) as ModelRecommendResponse;
  } catch {
    reco.value = null;
  }
}

async function loadEngines(): Promise<void> {
  engineStatus.value = '正在加载引擎状态...';
  try {
    const rows = (await http.get('/ai/engines', { timeout: 15000 })) as NativeEngineOut[];
    engines.value = Array.isArray(rows) ? rows : [];
    const n = engines.value.filter((e) => e.installed).length;
    engineStatus.value = `共 ${engines.value.length} 个独立引擎可选，已安装 ${n} 个。`;
  } catch (e) {
    engineStatus.value = e instanceof Error ? e.message : '引擎状态不可用。';
  }
}

async function downloadCore(c: CorePackOut): Promise<void> {
  busyIds.value.add(c.id);
  statusText.value = isModel(c)
    ? `Downloading ${c.id} — this is a real model file and can take several minutes depending on your connection. Please keep this tab open...`
    : `Downloading ${c.id} into the database...`;
  try {
    const row = (await http.post(`/ai/cores/${encodeURIComponent(c.id)}/download`, undefined, {
      timeout: isModel(c) ? 1800000 : 15000,
    })) as CorePackOut;
    statusText.value = `Saved: ${row.filename} (${fmtBytes(row.size_bytes)}) at ${row.downloaded_at ? new Date(row.downloaded_at).toLocaleString() : ''}${row.download_source ? ` · 下载源：${sourceHost(row.download_source)}` : ''}`;
    await loadCores();
  } catch (e) {
    statusText.value = `Download failed: ${e instanceof Error ? e.message : e}`;
  } finally {
    busyIds.value.delete(c.id);
  }
}

async function downloadAll(): Promise<void> {
  statusText.value = 'Downloading all packs...';
  try {
    await http.post('/ai/cores/download-all', undefined, { timeout: 1800000 });
    await loadCores();
  } catch (e) {
    statusText.value = `Download failed: ${e instanceof Error ? e.message : e}`;
  }
}

async function setActive(c: CorePackOut): Promise<void> {
  statusText.value = `Switching active ${c.kind} model...`;
  try {
    await http.post('/ai/models/active', { kind: c.kind, core_id: c.id }, { timeout: 15000 });
    await loadCores();
  } catch (e) {
    statusText.value = `Switch failed: ${e instanceof Error ? e.message : e}`;
  }
}

async function unloadCore(c: CorePackOut): Promise<void> {
  try {
    await http.post(`/ai/cores/${encodeURIComponent(c.id)}/unload`, undefined, { timeout: 15000 });
    await loadCores();
  } catch (e) {
    statusText.value = `Unload failed: ${e instanceof Error ? e.message : e}`;
  }
}

async function deleteCore(c: CorePackOut): Promise<void> {
  if (!window.confirm(`删除已下载的模型「${c.name ?? c.id}」？本地文件将被移除。`)) return;
  try {
    await http.delete(`/ai/cores/${encodeURIComponent(c.id)}`);
    await loadCores();
  } catch (e) {
    statusText.value = `Delete failed: ${e instanceof Error ? e.message : e}`;
  }
}

function openHomepage(url: string): void {
  window.open(url, '_blank');
}

async function scanLocal(): Promise<void> {
  statusText.value = 'Scanning local model files...';
  try {
    await http.post('/ai/cores/scan-local', undefined, { timeout: 60000 });
    await loadCores();
  } catch (e) {
    statusText.value = `Scan failed: ${e instanceof Error ? e.message : e}`;
  }
}

async function installEngine(e: NativeEngineOut): Promise<void> {
  engineBusy.value.add(e.id);
  engineLogs.value[e.id] = '';
  try {
    const body = (await http.post(`/ai/engines/${encodeURIComponent(e.id)}/install`, undefined, {
      timeout: 30 * 60 * 1000,
    })) as NativeEngineOut;
    engineLogs.value[e.id] =
      body.verify_ok === false ? '已安装，但启动自检未通过，详情见卡片。' : '安装完成，引擎已就绪。';
    await loadEngines();
  } catch (err) {
    engineLogs.value[e.id] = `安装失败：${err instanceof Error ? err.message : err}`;
  } finally {
    engineBusy.value.delete(e.id);
  }
}

async function uninstallEngine(e: NativeEngineOut): Promise<void> {
  if (!window.confirm('确定卸载这个独立引擎吗？已下载的模型文件不受影响。')) return;
  engineBusy.value.add(e.id);
  try {
    await http.delete(`/ai/engines/${encodeURIComponent(e.id)}?confirm=true`, { timeout: 60000 });
    await loadEngines();
  } catch (err) {
    engineLogs.value[e.id] = `卸载失败：${err instanceof Error ? err.message : err}`;
  } finally {
    engineBusy.value.delete(e.id);
  }
}

onMounted(async () => {
  await Promise.all([loadCores(), loadReco(), loadEngines(), loadMirrors()]);
});
</script>

<template>
  <div>
    <div class="page-head">
      <h3 style="margin: 0">模型下载</h3>
      <div>
        <button v-permission="'ai.admin'" class="btn" @click="downloadAll">全部下载</button>
        <button v-if="isSuperuser" class="btn" @click="scanLocal">扫描本地模型</button>
        <button class="btn btn-primary" @click="loadCores">刷新状态</button>
      </div>
    </div>
    <p class="muted">
      诊断 / 预测 / 健康 / 模型状态使用的开源离线核心包。可下载后本地使用或用于离线 EXE 打包。数据分析图表库（Chart.js / xlsx）一并列出。
    </p>

    <!-- 下载镜像设置：国内直连官方源经常很慢或打不开，默认走镜像优先 -->
    <div v-if="mirrors" class="reco-box">
      <div class="page-head">
        <strong style="font-size: 14px; color: #0958a8">🌐 下载镜像</strong>
        <span class="muted" style="font-size: 12px">HF 镜像 {{ sourceHost(mirrors.hf_mirror_base) }} · GitHub 代理 {{ sourceHost(mirrors.ghproxy_base) }}</span>
      </div>
      <div class="toolbar" style="margin-top: 8px">
        <label v-for="m in mirrors.modes" :key="m.id" class="check-label">
          <input
            type="radio"
            :value="m.id"
            :checked="mirrors.mode === m.id"
            @change="saveMirrorMode(m.id)"
          /> {{ m.label }}
        </label>
      </div>
      <p v-if="mirrorStatus" class="muted" style="font-size: 12px; margin: 4px 0 0">{{ mirrorStatus }}</p>
      <p class="muted" style="font-size: 12px; margin: 4px 0 0">
        失败时自动换下一个源重试；全部源都失败会列出每个源的失败原因，不会静默报成功。镜像地址也可在「系统设置 → 高级设置 → 下载镜像」里改。
      </p>
    </div>

    <!-- 按本机硬件的实时推荐 -->
    <div v-if="reco" class="reco-box">
      <div class="page-head">
        <strong style="font-size: 14px; color: #0958a8">⚡ 实时模型推荐</strong>
        <span class="muted" style="font-size: 12px">
          {{ reco.system.platform }} · RAM {{ reco.system.total_ram_gb }}GB（可用 {{ reco.system.available_ram_gb }}GB）· {{ reco.system.cpu_cores }} 核<template v-if="reco.system.gpu_detected"> · GPU</template>
        </span>
      </div>
      <div class="toolbar" style="margin-top: 8px">
        <label class="check-label">
          <input v-model="recoPrefer" type="radio" value="small" @change="loadReco" /> 小模型优先（下载快）
        </label>
        <label class="check-label">
          <input v-model="recoPrefer" type="radio" value="quality" @change="loadReco" /> 质量优先
        </label>
        <label class="check-label">
          <input v-model="recoOverseas" type="checkbox" @change="loadReco" /> 优先海外模型
        </label>
      </div>
      <div v-for="item in reco.llm_recommendations.filter((x) => x.qualifies).slice(0, 5)" :key="item.id" class="reco-row">
        <span>
          <b>{{ item.name ?? item.id }}</b>
          <span v-if="item.recommended" class="tag tag-g">推荐</span>
          <span v-if="item.active" class="tag tag-g">● 当前</span>
          <span class="muted">{{ [item.params, item.quant].filter(Boolean).join(' · ') }} · {{ fmtBytes(item.size_bytes) }}</span>
        </span>
        <span class="muted">{{ FIT_LABELS[item.ram_fit] ?? item.ram_fit }} · {{ SPEED_LABELS[item.speed_label] ?? item.speed_label }}</span>
      </div>
      <div v-for="item in reco.embedding_recommendations.filter((x) => x.qualifies).slice(0, 3)" :key="item.id" class="reco-row">
        <span>
          <b>{{ item.name ?? item.id }}</b>
          <span class="tag tag-o">向量</span>
          <span v-if="item.recommended" class="tag tag-g">推荐</span>
          <span class="muted">{{ fmtBytes(item.size_bytes) }}</span>
        </span>
        <span class="muted">{{ FIT_LABELS[item.ram_fit] ?? item.ram_fit }} · {{ SPEED_LABELS[item.speed_label] ?? item.speed_label }}</span>
      </div>
    </div>

    <p v-if="loading" class="muted">加载中…</p>
    <div v-else class="card-grid">
      <div v-for="c in cores" :key="c.id" class="model-card">
        <div class="model-card-h">
          <strong>{{ c.name ?? c.id }}</strong>
          <span>
            <span class="tag tag-o">{{ KIND_LABELS[c.kind ?? 'ai'] ?? c.kind }}</span>
            <span v-if="c.in_db" class="tag tag-g">{{ isModel(c) ? 'Downloaded' : 'In DB' }}</span>
            <span v-else class="tag tag-o">Not downloaded</span>
            <span v-if="c.active" class="tag tag-g">● Active</span>
          </span>
        </div>
        <div v-if="isModel(c)" class="model-spec">{{ [c.params, c.quant, c.engine].filter(Boolean).join(' · ') }}</div>
        <p class="model-purpose">{{ c.purpose ?? '' }}</p>
        <div class="muted" style="font-size: 11px">{{ coreMeta(c) }}</div>
        <div v-if="c.in_db && c.download_source" class="muted" style="font-size: 11px">下载源：{{ sourceHost(c.download_source) }}</div>
        <div v-else-if="mirrorLabels(c)" class="muted" style="font-size: 11px">可走：{{ mirrorLabels(c) }}</div>
        <div class="model-actions">
          <button
            v-permission="'ai.admin'"
            class="btn btn-primary"
            style="flex: 1"
            :disabled="busyIds.has(c.id)"
            @click="downloadCore(c)"
          >
            {{ busyIds.has(c.id) ? 'Downloading…' : c.in_db ? 'Re-download' : 'Download to DB' }}
          </button>
          <button
            v-if="isModel(c) && c.in_db && !c.active"
            v-permission="'ai.admin'"
            class="btn"
            @click="setActive(c)"
          >
            Set Active
          </button>
          <button
            v-if="isModel(c) && c.active"
            v-permission="'ai.admin'"
            class="btn"
            @click="unloadCore(c)"
          >
            Unload
          </button>
          <button v-if="isModel(c) && c.in_db && isSuperuser" class="btn btn-danger" @click="deleteCore(c)">Delete</button>
          <button v-if="c.homepage" class="btn" @click="openHomepage(c.homepage)">{{ isModel(c) ? 'HF Page' : 'CDN' }}</button>
        </div>
      </div>
    </div>
    <p class="muted" style="font-size: 12px; margin-top: 16px">{{ statusText }}</p>

    <!-- 独立推理引擎（EXE 安装版可用） -->
    <div style="margin-top: 24px; border-top: 1px solid #eee; padding-top: 16px">
      <h3 style="margin: 0 0 4px">推理引擎</h3>
      <p class="muted">上面这些 GGUF 模型需要本地推理引擎才能运行。按你的硬件选一个安装，装完重启后端服务。</p>
      <h4 style="margin: 0 0 4px; font-size: 14px">独立推理引擎（EXE 安装版可用）</h4>
      <p class="muted">
        官方 llama.cpp 预编译 Windows 二进制，从 GitHub 发布页下载到数据目录。打包后的 EXE 也能装，不用 pip、不用重新打包。CUDA 版还要再下约 390 MB 的运行时伴生包，合计约 710 MB。
      </p>
      <div class="card-grid">
        <div v-for="e in engines" :key="e.id" class="model-card">
          <div class="model-card-h">
            <strong>{{ e.name }}</strong>
            <span v-if="e.installed" class="tag tag-g">已安装{{ e.tag ? ` ${e.tag}` : '' }}{{ e.verify_ok === false ? ' · 未验证运行' : '' }}</span>
            <span v-else class="tag tag-o">未安装</span>
          </div>
          <p class="model-purpose">{{ e.description }}</p>
          <div class="muted" style="font-size: 12px">
            {{ e.requires }}<template v-if="e.download_size_hint"> · 约下载 {{ fmtBytes(e.download_size_hint) }}</template>
          </div>
          <div v-if="e.installed && e.download_source" class="muted" style="font-size: 11px">下载源：{{ sourceHost(e.download_source) }}</div>
          <template v-if="isSuperuser">
            <button
              v-if="!e.installed"
              class="btn btn-primary"
              style="width: 100%"
              :disabled="engineBusy.has(e.id)"
              @click="installEngine(e)"
            >
              {{ engineBusy.has(e.id) ? '安装中...（大文件下载需要较久）' : '安装' }}
            </button>
            <button v-else class="btn" style="width: 100%" :disabled="engineBusy.has(e.id)" @click="uninstallEngine(e)">卸载</button>
          </template>
          <div v-if="engineLogs[e.id]" class="pkg-log">{{ engineLogs[e.id] }}</div>
        </div>
      </div>
      <p class="muted" style="font-size: 12px; margin-top: 8px">{{ engineStatus }}</p>
    </div>
  </div>
</template>
