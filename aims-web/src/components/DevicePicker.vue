<template>
  <el-select
    v-model="model"
    filterable
    clearable
    :placeholder="placeholder ?? t('picker.device')"
    :loading="store.loading"
    :filter-method="onFilter"
    style="min-width: 240px"
    @visible-change="(v: boolean) => v && store.load()"
  >
    <el-option v-for="d in filtered" :key="d.id" :value="d.id" :label="d.device_code + ' · ' + d.name">
      <span>{{ d.device_code }}</span>
      <span class="sub">{{ d.name }}</span>
      <StatusTag :status="d.status" class="tag" />
    </el-option>
  </el-select>
</template>

<script setup lang="ts">
import { computed, onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { useDeviceStore } from '@/stores/devices'
import StatusTag from './StatusTag.vue'

/** 通用设备选择器（替代旧版 aiPicker* / 各页自建的 <select>） */
const model = defineModel<number | null>({ default: null })
defineProps<{ placeholder?: string }>()
const { t } = useI18n()
const store = useDeviceStore()
const kw = ref('')
const onFilter = (v: string) => { kw.value = v.trim().toLowerCase() }
const filtered = computed(() => {
  const k = kw.value
  const all = store.list
  const hit = k ? all.filter(d => (d.device_code + ' ' + d.name + ' ' + (d.location ?? '')).toLowerCase().includes(k)) : all
  return hit.slice(0, 200)
})
onMounted(() => store.load())
</script>

<style scoped>
.sub { color: var(--el-text-color-secondary); margin-left: 8px; font-size: 12px; }
.tag { float: right; margin-top: 6px; }
</style>
