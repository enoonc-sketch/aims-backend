<script setup lang="ts">
import { onMounted, ref, watch } from 'vue';
import { useRoute } from 'vue-router';
import { http } from '@/services/http';
import DevicePicker from './DevicePicker.vue';
import DiagnosisPanel from './DiagnosisPanel.vue';
import PredictionPanel from './PredictionPanel.vue';
import HealthPanel from './HealthPanel.vue';
import SelectionPanel from './SelectionPanel.vue';
import ChatPanel from './ChatPanel.vue';
import ModelsPanel from './ModelsPanel.vue';
import EnginePanel from './EnginePanel.vue';
import type { DeviceContext, DeviceHit } from './types';

/**
 * AI 中心（阶段 D 第四期）。
 * 旧页面（frontend_src/html/pages/ai.html）七个页签：诊断 / 预测 / 健康评分 /
 * 选型 / 模型状态（对话）/ 模型下载 / 模型引擎；顶部设备选择器驱动
 * 诊断/预测/健康/对话，选型与模型两页签时选择器隐藏（旧 switchAiTab 行为）。
 * 跨页入口（旧 aiOpenForId 语义）：设备页/报警页「问 AI」以
 * /ai?device_id=&tab=&component= 跳入，本页拉 /ai/devices/{id}/context
 * 选中设备并切到对应页签、预选组分。
 */

type AiTab = 'diag' | 'pred' | 'health' | 'sel' | 'chat' | 'models' | 'engine';

const TABS: Array<{ id: AiTab; title: string }> = [
  { id: 'diag', title: '诊断' },
  { id: 'pred', title: '预测' },
  { id: 'health', title: '健康评分' },
  { id: 'sel', title: '选型' },
  { id: 'chat', title: '模型状态' },
  { id: 'models', title: '模型下载' },
  { id: 'engine', title: '模型引擎' },
];

const route = useRoute();
const tab = ref<AiTab>('diag');
const selected = ref<DeviceHit | null>(null);
const preselectComponent = ref('');

const pickerVisible = () => tab.value !== 'sel' && tab.value !== 'models' && tab.value !== 'engine';

function onSelect(hit: DeviceHit): void {
  selected.value = hit;
  preselectComponent.value = '';
}

function onClear(): void {
  selected.value = null;
  preselectComponent.value = '';
}

function onAnalyze(hit: DeviceHit, nextTab: 'diag' | 'health'): void {
  selected.value = hit;
  preselectComponent.value = '';
  tab.value = nextTab;
}

/** 跨页深链：?device_id=&tab=&component=（旧 aiOpenForId 语义）。 */
async function applyDeepLink(): Promise<void> {
  const q = route.query;
  const tabParam = typeof q.tab === 'string' ? q.tab : '';
  if (TABS.some((t) => t.id === tabParam)) tab.value = tabParam as AiTab;
  const deviceId = typeof q.device_id === 'string' ? Number(q.device_id) : NaN;
  if (Number.isFinite(deviceId) && deviceId > 0) {
    preselectComponent.value = typeof q.component === 'string' ? q.component : '';
    try {
      const ctx = (await http.get(`/ai/devices/${deviceId}/context`)) as DeviceContext;
      selected.value = ctx.device;
    } catch {
      // 设备不存在/无权时只切页签，不选中（旧页面回退本地列表，Vue 版不造数据）
    }
  }
}

watch(
  () => route.query,
  () => void applyDeepLink(),
);

onMounted(applyDeepLink);
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>AI 中心</h2>
    </div>

    <div class="tabs">
      <button v-for="t in TABS" :key="t.id" class="tab-btn" :class="{ active: tab === t.id }" @click="tab = t.id">
        {{ t.title }}
      </button>
    </div>

    <DevicePicker v-show="pickerVisible()" :selected="selected" @select="onSelect" @clear="onClear" />

    <DiagnosisPanel v-if="tab === 'diag'" :device="selected" :preselect-component="preselectComponent" />
    <PredictionPanel v-else-if="tab === 'pred'" :device="selected" :preselect-component="preselectComponent" />
    <HealthPanel v-else-if="tab === 'health'" :device="selected" />
    <SelectionPanel v-else-if="tab === 'sel'" @analyze="onAnalyze" />
    <ChatPanel v-else-if="tab === 'chat'" :device="selected" @go-models="tab = 'models'" />
    <ModelsPanel v-else-if="tab === 'models'" />
    <EnginePanel v-else-if="tab === 'engine'" @go-models="tab = 'models'" />
  </section>
</template>
