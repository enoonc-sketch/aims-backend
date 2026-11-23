<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';

/**
 * 设备 + 组分联动下拉（阶段 D 第五期，maint/lab/ext 共用）。
 * 对应旧前端 studioFillComps：设备来自 GET /devices?limit=200（DeviceOut.components
 * 带 component_name），切设备后组分下拉跟随刷新并尽量保留原选择。
 */

export interface DeviceLite {
  id: number;
  device_code: string;
  name: string;
  components?: { component_name: string }[];
}

const props = withDefaults(
  defineProps<{
    modelValue: number | null;
    component?: string;
    /** 是否显示组分下拉 */
    showComponent?: boolean;
    /** 组分是否允许「任意组分」（空值） */
    componentAllowAny?: boolean;
    /** 设备是否允许「全部设备」（空值） */
    deviceAllowAll?: boolean;
    devicePlaceholder?: string;
  }>(),
  {
    component: '',
    showComponent: true,
    componentAllowAny: true,
    deviceAllowAll: false,
    devicePlaceholder: '选择设备',
  },
);

const emit = defineEmits<{
  (e: 'update:modelValue', v: number | null): void;
  (e: 'update:component', v: string): void;
  (e: 'devices-loaded', devices: DeviceLite[]): void;
}>();

const devices = ref<DeviceLite[]>([]);
const loadError = ref('');

const selected = computed(() => devices.value.find((d) => d.id === props.modelValue) ?? null);
const componentNames = computed(() => (selected.value?.components ?? []).map((c) => c.component_name));

async function load(): Promise<void> {
  try {
    const rows = (await http.get('/devices', { params: { limit: 200 } })) as DeviceLite[];
    devices.value = Array.isArray(rows) ? rows : [];
    emit('devices-loaded', devices.value);
    if (props.modelValue == null && !props.deviceAllowAll && devices.value.length > 0) {
      emit('update:modelValue', devices.value[0].id);
    }
  } catch (e) {
    loadError.value = e instanceof Error ? e.message : '设备加载失败';
  }
}

function onDeviceChange(ev: Event): void {
  const v = (ev.target as HTMLSelectElement).value;
  emit('update:modelValue', v ? Number(v) : null);
  // 组分不在新设备里时清掉（旧 studioFillComps 保留逻辑的等价处理）
  const dev = devices.value.find((d) => d.id === Number(v));
  const names = (dev?.components ?? []).map((c) => c.component_name);
  if (props.component && !names.includes(props.component)) {
    emit('update:component', props.componentAllowAny ? '' : (names[0] ?? ''));
  } else if (!props.componentAllowAny && !props.component && names.length > 0) {
    emit('update:component', names[0]);
  }
}

onMounted(() => void load());
</script>

<template>
  <span class="devsel">
    <select class="input" :value="modelValue ?? ''" @change="onDeviceChange">
      <option v-if="deviceAllowAll" value="">全部设备</option>
      <option v-else value="" disabled>{{ devicePlaceholder }}</option>
      <option v-for="d in devices" :key="d.id" :value="d.id">{{ d.device_code }} · {{ d.name }}</option>
    </select>
    <select
      v-if="showComponent"
      class="input"
      :value="component"
      @change="emit('update:component', ($event.target as HTMLSelectElement).value)"
    >
      <option v-if="componentAllowAny" value="">（任意组分）</option>
      <option v-for="c in componentNames" :key="c" :value="c">{{ c }}</option>
      <option v-if="componentNames.length === 0" value="" disabled>（无组分）</option>
    </select>
    <span v-if="loadError" class="form-error">{{ loadError }}</span>
  </span>
</template>
