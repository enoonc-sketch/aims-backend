<template>
  <ul v-if="items.length" class="msgs">
    <li v-for="m in items" :key="m.code" :class="m.severity"><el-tag size="small" :type="tag(m.severity)">{{ m.severity }}</el-tag> {{ zh ? m.zh : m.en }}</li>
  </ul>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { useI18n } from 'vue-i18n'
/** 后端双语消息（Message / Finding：zh + en）按当前语言显示 */
defineProps<{ items: { code: string; severity: string; zh: string; en: string }[] }>()
const { locale } = useI18n()
const zh = computed(() => locale.value === 'zh')
const tag = (s: string) => (s === 'critical' || s === 'error' ? 'danger' : s === 'warning' || s === 'warn' ? 'warning' : 'info')
</script>

<style scoped>
.msgs { padding-left: 0; list-style: none; margin: 6px 0; }
.msgs li { margin: 4px 0; }
</style>
