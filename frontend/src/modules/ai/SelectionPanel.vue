<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import {
  statusTagClass,
  type DeviceFacets,
  type DeviceHit,
  type DeviceSearchResponse,
  type DeviceSelectResponse,
  type SelectedDevice,
} from './types';

/**
 * 选型面板（阶段 D 第四期）。
 * 旧页面（11-ai-center/04-prediction-and-entry.js runSelection）行为：进入页签先
 * GET /ai/devices/facets 填类型/协议下拉与组分建议；表单（需求描述/需测组分/
 * 类型/协议/位置/仅在线/最低健康分）提交 POST /ai/devices/select（ai.run，limit=5），
 * 展示解析后的需求 pills、推荐设备卡片（匹配徽标/分数条/逐条理由）与推荐型号卡片；
 * 「用 AI 分析」把该设备选入选择器并切到诊断页签，型号卡片上的设备编号 chip
 * 同样跳到该设备的诊断。
 */

const emit = defineEmits<{
  (e: 'analyze', hit: DeviceHit, tab: 'diag' | 'health'): void;
}>();

const router = useRouter();

const facets = ref<DeviceFacets>({ components: [], analyzer_types: [], protocols: [], statuses: [], models: [] });
const query = ref('');
const compsText = ref('');
const analyzerType = ref('');
const protocol = ref('');
const location = ref('');
const onlineOnly = ref(false);
const minHealth = ref(0);
const running = ref(false);
const error = ref('');
const result = ref<DeviceSelectResponse | null>(null);

async function loadFacets(): Promise<void> {
  try {
    facets.value = (await http.get('/ai/devices/facets')) as DeviceFacets;
  } catch {
    // facets 拉取失败不阻断选型表单（旧页面同样静默）
  }
}

function fitBadge(fit: string): { text: string; cls: string } | null {
  if (fit === 'full') return { text: '完全满足', cls: 'tag-g' };
  if (fit === 'partial') return { text: '部分满足', cls: 'tag-w' };
  if (fit === 'none') return { text: '不满足', cls: 'tag-r' };
  return null;
}

function scoreBarClass(s: number): string {
  return s >= 75 ? 'pf-g' : s >= 50 ? 'pf-y' : 'pf-r';
}

async function runSelection(): Promise<void> {
  error.value = '';
  running.value = true;
  try {
    const comps = compsText.value
      .split(/[,，;；、]+/)
      .map((x) => x.trim())
      .filter(Boolean);
    result.value = (await http.post(
      '/ai/devices/select',
      {
        query: query.value.trim() || null,
        components: comps,
        analyzer_type: analyzerType.value || null,
        protocol: protocol.value || null,
        online_only: onlineOnly.value,
        min_health: Math.max(0, Math.min(100, Number(minHealth.value) || 0)),
        location: location.value.trim() || null,
        limit: 5,
      },
      { timeout: 30000 },
    )) as DeviceSelectResponse;
  } catch (e) {
    error.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    running.value = false;
  }
}

function analyze(d: SelectedDevice, tab: 'diag' | 'health'): void {
  emit('analyze', d, tab);
}

async function pickCode(code: string): Promise<void> {
  try {
    const r = (await http.get('/ai/devices/search', { params: { q: code, limit: 5 } })) as DeviceSearchResponse;
    const hit = (r.items ?? []).find((x) => x.device_code === code);
    if (hit) emit('analyze', hit, 'diag');
  } catch {
    // 搜索失败时不跳转（旧页面同样静默）
  }
}

onMounted(loadFacets);
</script>

<template>
  <div>
    <p class="muted">
      描述你的需求，或填写下面的字段。系统先看设备能否测量所需组分，再综合健康分、可用性、数据就绪度以及未处理的报警/工单来排序。
    </p>
    <div class="toolbar">
      <input
        v-model="query"
        class="input"
        style="flex: 1; min-width: 280px"
        placeholder="例：需要能测硫化氢和二氧化碳的在线色谱（也支持英文描述）"
        @keydown.enter="runSelection"
      />
    </div>
    <div class="toolbar">
      <input
        v-model="compsText"
        class="input"
        style="flex: 2; min-width: 220px"
        list="selCompList"
        placeholder="需测组分（逗号分隔），例如 H2S, CO2"
      />
      <datalist id="selCompList">
        <option v-for="c in facets.components" :key="c" :value="c" />
      </datalist>
      <select v-model="analyzerType" class="input" style="flex: 1">
        <option value="">任意类型</option>
        <option v-for="t in facets.analyzer_types" :key="t" :value="t">{{ t }}</option>
      </select>
      <select v-model="protocol" class="input" style="flex: 1">
        <option value="">任意协议</option>
        <option v-for="p in facets.protocols" :key="p" :value="p">{{ p }}</option>
      </select>
      <input v-model="location" class="input" style="flex: 1; min-width: 140px" placeholder="位置包含…" />
    </div>
    <div class="toolbar">
      <label class="check-label"><input v-model="onlineOnly" type="checkbox" /> 仅在线</label>
      <label class="check-label">最低健康分
        <input v-model.number="minHealth" type="number" class="input" min="0" max="100" style="width: 70px" />
      </label>
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="running" @click="runSelection">
        {{ running ? '处理中…' : '推荐' }}
      </button>
    </div>

    <p v-if="error" class="form-error">{{ error }}</p>

    <template v-if="result">
      <div class="ai-parsed">
        需求：
        <span v-for="c in result.requirement.components" :key="`c-${c}`" class="ai-pill">TAG={{ c }}</span>
        <span v-for="t in result.requirement.analyzer_types" :key="`t-${t}`" class="ai-pill">type={{ t }}</span>
        <span v-for="p in result.requirement.protocols" :key="`p-${p}`" class="ai-pill">protocol={{ p }}</span>
        <span v-if="result.requirement.online_only" class="ai-pill">仅在线</span>
        <span v-if="result.requirement.min_health" class="ai-pill">最低健康分≥{{ result.requirement.min_health }}</span>
        <span v-if="result.requirement.location" class="ai-pill">{{ result.requirement.location }}</span>
        <span v-for="k in result.requirement.keywords" :key="`k-${k}`" class="ai-pill">"{{ k }}"</span>
        · 共 {{ result.total_devices }} 台设备，{{ result.considered }} 台通过硬性条件
      </div>

      <h3>推荐设备</h3>
      <p v-if="result.devices.length === 0" class="alert-item alert-warning">没有设备满足硬性条件。</p>
      <div v-for="(d, i) in result.devices" :key="d.id" class="ai-card">
        <div class="ai-card-h">
          <span class="ai-rank">#{{ i + 1 }}</span>
          <b>{{ d.device_code }}</b>
          <span>{{ d.name }}</span>
          <span class="tag" :class="statusTagClass(d.status)">{{ d.status }}</span>
          <span v-if="fitBadge(d.fit)" class="tag" :class="fitBadge(d.fit)!.cls">{{ fitBadge(d.fit)!.text }}</span>
          <span class="ai-score">{{ d.score }}</span>
        </div>
        <div class="pb" style="width: 100%"><div :class="scoreBarClass(d.score)" :style="{ width: `${Math.max(0, Math.min(100, d.score))}%` }"></div></div>
        <div class="ai-meta">
          {{ [d.model_name, d.analyzer_type, d.protocol, d.location].filter(Boolean).join(' · ') }}
          · 健康评分 {{ Math.round(d.health_score) }}
        </div>
        <div>
          <span v-for="r in d.reasons" :key="r.code" class="ai-r" :class="r.ok ? 'ok' : 'no'">{{ r.ok ? '✓ ' : '✗ ' }}{{ r.zh }}</span>
        </div>
        <div class="toolbar" style="margin-top: 8px">
          <button class="btn btn-primary btn-small" @click="analyze(d, 'diag')">用 AI 分析</button>
          <button class="btn btn-small" @click="analyze(d, 'health')">健康评分</button>
          <button class="btn btn-small" @click="router.push('/dev')">设备页 ↗</button>
        </div>
      </div>

      <template v-if="result.models.length">
        <h3>推荐型号（基于本平台运行数据）</h3>
        <div v-for="(m, i) in result.models" :key="m.model_name" class="ai-card">
          <div class="ai-card-h">
            <span class="ai-rank">#{{ i + 1 }}</span>
            <b>{{ m.model_name }}</b>
            <span class="muted">{{ [m.manufacturer, m.analyzer_type].filter(Boolean).join(' · ') }}</span>
            <span v-if="fitBadge(m.fit)" class="tag" :class="fitBadge(m.fit)!.cls">{{ fitBadge(m.fit)!.text }}</span>
            <span class="ai-score">{{ m.score }}</span>
          </div>
          <div class="pb" style="width: 100%"><div :class="scoreBarClass(m.score)" :style="{ width: `${Math.max(0, Math.min(100, m.score))}%` }"></div></div>
          <div class="ai-meta">
            {{ m.units }} 台 · 平均健康分 {{ Math.round(m.avg_health) }} · 在线率 {{ Math.round(m.online_rate * 100) }}%
          </div>
          <div>
            <span v-for="r in m.reasons" :key="r.code" class="ai-r" :class="r.ok ? 'ok' : 'no'">{{ r.ok ? '✓ ' : '✗ ' }}{{ r.zh }}</span>
          </div>
          <div class="ai-meta">
            本平台该型号设备：
            <button v-for="code in m.device_codes" :key="code" class="ai-chip" @click="pickCode(code)">{{ code }}</button>
          </div>
        </div>
        <p class="muted">{{ result.basis_zh }}</p>
      </template>
    </template>
  </div>
</template>
