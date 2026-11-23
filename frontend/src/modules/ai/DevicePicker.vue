<script setup lang="ts">
import { onBeforeUnmount, ref } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import { statusTagClass, type DeviceContext, type DeviceHit, type DeviceLink, type DeviceSearchResponse } from './types';

/**
 * AI 中心设备选择器（阶段 D 第四期）。
 * 旧页面（11-ai-center/02-helpers-and-bar.js）行为：搜索框输入防抖 180ms 调
 * GET /ai/devices/search?q=&limit=8，下拉列表点选后选中设备，并拉
 * GET /ai/devices/{id}/context 渲染跨菜单跳转 chips；解析出的查询条件以
 * pills 展示。Vue 版复用同一批接口；后端不可达时旧页面回退本地演示列表，
 * Vue 版不造演示数据，直接报错（与前几期口径一致）。
 */

const props = defineProps<{
  selected: DeviceHit | null;
}>();

const emit = defineEmits<{
  (e: 'select', hit: DeviceHit): void;
  (e: 'clear'): void;
}>();

const router = useRouter();

const query = ref('');
const items = ref<DeviceHit[]>([]);
const total = ref(0);
const parsedChips = ref<string[]>([]);
const listOpen = ref(false);
const activeIdx = ref(-1);
const searchError = ref('');
const links = ref<DeviceLink[]>([]);

let timer: ReturnType<typeof setTimeout> | null = null;
let seq = 0;

function onInput(): void {
  if (timer) clearTimeout(timer);
  timer = setTimeout(() => void runSearch(), 180);
}

async function runSearch(): Promise<void> {
  const mySeq = ++seq;
  searchError.value = '';
  try {
    const r = (await http.get('/ai/devices/search', {
      params: { q: query.value, limit: 8 },
    })) as DeviceSearchResponse;
    if (mySeq !== seq) return;
    items.value = r.items ?? [];
    total.value = r.total ?? items.value.length;
    activeIdx.value = items.value.length ? 0 : -1;
    const p = r.parsed;
    const chips: string[] = [];
    (p?.components ?? []).forEach((x) => chips.push(`TAG=${x}`));
    (p?.statuses ?? []).forEach((x) => chips.push(`status=${x}`));
    (p?.analyzer_types ?? []).forEach((x) => chips.push(`type=${x}`));
    (p?.protocols ?? []).forEach((x) => chips.push(`protocol=${x}`));
    (p?.terms ?? []).forEach((x) => chips.push(`"${x}"`));
    parsedChips.value = chips;
    listOpen.value = true;
  } catch (e) {
    if (mySeq !== seq) return;
    items.value = [];
    searchError.value = e instanceof Error ? e.message : '设备搜索失败';
    listOpen.value = true;
  }
}

function onKey(e: KeyboardEvent): void {
  const n = items.value.length;
  if (e.key === 'ArrowDown' && n) {
    activeIdx.value = (activeIdx.value + 1) % n;
    e.preventDefault();
  } else if (e.key === 'ArrowUp' && n) {
    activeIdx.value = (activeIdx.value - 1 + n) % n;
    e.preventDefault();
  } else if (e.key === 'Enter') {
    if (activeIdx.value >= 0 && items.value[activeIdx.value]) pick(items.value[activeIdx.value]);
    e.preventDefault();
  } else if (e.key === 'Escape') {
    listOpen.value = false;
  }
}

async function loadLinks(hit: DeviceHit): Promise<void> {
  links.value = [];
  try {
    const ctx = (await http.get(`/ai/devices/${hit.id}/context`)) as DeviceContext;
    if (props.selected?.id === hit.id) links.value = ctx.links ?? [];
  } catch {
    // 跨菜单链接拉取失败不阻断选设备（旧页面回退本地拼装，Vue 版直接不显示）
    links.value = [];
  }
}

function pick(hit: DeviceHit): void {
  query.value = '';
  listOpen.value = false;
  parsedChips.value = [];
  emit('select', hit);
  void loadLinks(hit);
}

function clearSelection(): void {
  links.value = [];
  emit('clear');
}

/** 跨菜单跳转（旧 aiJump 语义）：menu 是页面 id；cert/roi 是跨菜单摘要，分别落到 lab/maint 占位页。 */
function jump(menu: string): void {
  const target = menu === 'cert' ? '/lab' : menu === 'roi' ? '/maint' : `/${menu}`;
  void router.push(target);
}

function linkWarn(l: DeviceLink): boolean {
  return (l.menu === 'dash' || l.menu === 'maint') && (l.count ?? 0) > 0;
}

onBeforeUnmount(() => {
  if (timer) clearTimeout(timer);
});
</script>

<template>
  <div class="ai-picker">
    <div class="ai-picker-row">
      <div class="ai-picker-box">
        <input
          v-model="query"
          class="input"
          style="width: 100%"
          autocomplete="off"
          placeholder='搜索设备：编号、名称、型号、位置、TAG… 或输入 "在线 色谱 硫化氢"'
          @input="onInput"
          @focus="onInput"
          @keydown="onKey"
        />
        <div v-if="listOpen" class="ai-picklist">
          <p v-if="searchError" class="form-error" style="padding: 8px 12px">{{ searchError }}</p>
          <template v-else>
            <div
              v-for="(h, i) in items"
              :key="h.id"
              class="ai-pick-item"
              :class="{ active: i === activeIdx }"
              @click="pick(h)"
              @mouseenter="activeIdx = i"
            >
              <b>{{ h.device_code }}</b>
              <span>{{ h.name }}</span>
              <span class="muted">{{ h.model_name || '' }}</span>
              <span class="tag" :class="statusTagClass(h.status)">{{ h.status }}</span>
              <span class="muted">{{ Math.round(h.health_score) }}%</span>
              <span v-if="h.active_alarms" class="tag tag-r">⚠ {{ h.active_alarms }}</span>
              <span v-for="m in h.matched_in" :key="m" class="ai-pill">{{ m }}</span>
            </div>
            <div v-if="items.length === 0" class="ai-pick-foot">没有匹配的设备</div>
            <div class="ai-pick-foot">
              匹配 {{ total }} 台<template v-if="total > items.length"> · 显示 {{ items.length }} 台</template>
            </div>
          </template>
        </div>
      </div>
      <div class="ai-picksel">
        <template v-if="selected">
          <b>{{ selected.device_code }}</b>
          <span>{{ selected.name }}</span>
          <span class="muted">{{ selected.model_name || '' }}</span>
          <span class="tag" :class="statusTagClass(selected.status)">{{ selected.status }}</span>
          <span class="muted">{{ Math.round(selected.health_score) }}%</span>
          <button class="btn btn-small" @click="clearSelection">✕ 清除</button>
        </template>
        <span v-else class="muted">尚未选择设备 —— 请在上方搜索并选择</span>
      </div>
    </div>
    <div v-if="parsedChips.length" class="ai-parsed">
      识别为：<span v-for="c in parsedChips" :key="c" class="ai-pill">{{ c }}</span>
    </div>
    <div v-if="selected && links.length" class="ai-links">
      <button v-for="l in links" :key="l.menu" class="ai-chip" :class="{ warn: linkWarn(l) }" @click="jump(l.menu)">
        {{ l.label_zh }}<b v-if="l.count != null"> {{ l.count }}</b><span v-if="l.detail" class="muted"> {{ l.detail }}</span> ↗
      </button>
    </div>
  </div>
</template>
