<script setup lang="ts">
import { computed, ref, watch } from 'vue';
import { http } from '@/services/http';
import type { DeviceHit, HealthScoreResult } from './types';

/**
 * 健康评分面板（阶段 D 第四期）。
 * 旧页面（11-ai-center/04-prediction-and-entry.js runHealth）行为：点「评分」调
 * GET /ai/health/{device_id}（只读接口，无权限码），大号分数 + 状态标签 +
 * factors 明细（≥80 绿/健康，≥50 黄/需关注，其余红/严重）。
 */

const props = defineProps<{
  device: DeviceHit | null;
}>();

const running = ref(false);
const error = ref('');
const result = ref<HealthScoreResult | null>(null);

watch(
  () => props.device,
  () => {
    result.value = null;
    error.value = '';
  },
);

const score = computed(() => Math.round(result.value?.score ?? 0));
const tagClass = computed(() => (score.value >= 80 ? 'tag-g' : score.value >= 50 ? 'tag-w' : 'tag-r'));
const tagText = computed(() => (score.value >= 80 ? '健康' : score.value >= 50 ? '需关注' : '严重'));
const scoreColor = computed(() => (score.value >= 80 ? '#52c41a' : score.value >= 50 ? '#faad14' : '#f5222d'));

const factorRows = computed(() => {
  const f = result.value?.factors ?? {};
  return Object.keys(f).map((k) => {
    const v = f[k];
    return { label: k.replace(/_/g, ' '), value: v && typeof v === 'object' ? JSON.stringify(v) : String(v) };
  });
});

async function runHealth(): Promise<void> {
  error.value = '';
  if (!props.device) {
    error.value = '请先在上方搜索框选择一台设备。';
    return;
  }
  running.value = true;
  try {
    result.value = (await http.get(`/ai/health/${props.device.id}`)) as HealthScoreResult;
  } catch (e) {
    error.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    running.value = false;
  }
}
</script>

<template>
  <div>
    <div class="toolbar">
      <button class="btn btn-primary" :disabled="running" @click="runHealth">{{ running ? '处理中…' : '评分' }}</button>
    </div>
    <p v-if="error" class="form-error">{{ error }}</p>
    <template v-if="result">
      <div style="text-align: center; padding: 20px">
        <div style="font-size: 48px; font-weight: bold" :style="{ color: scoreColor }">{{ score }}</div>
        <span class="tag" :class="tagClass" style="font-size: 16px; padding: 4px 16px">{{ tagText }}</span>
        <div style="margin-top: 12px; font-size: 12px; color: #999">{{ device?.device_code }}</div>
      </div>
      <div v-if="factorRows.length" style="max-width: 420px; margin: 0 auto">
        <div v-for="row in factorRows" :key="row.label" class="ai-factor">
          <span>{{ row.label }}</span><b>{{ row.value }}</b>
        </div>
      </div>
    </template>
  </div>
</template>
