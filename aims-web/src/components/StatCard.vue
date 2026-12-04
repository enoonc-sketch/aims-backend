<template>
  <el-card shadow="hover" class="card" :body-style="{ padding: '16px' }" @click="$emit('click')">
    <div class="label">{{ label }}</div>
    <div class="value" :style="{ color }">{{ value ?? '—' }}</div>
    <div v-if="sub" class="sub">{{ sub }}</div>
  </el-card>
</template>

<script setup lang="ts">
defineProps<{ label: string; value?: number | string | null; sub?: string; color?: string }>()
defineEmits<{ click: [] }>()
</script>

<style scoped>
.card { cursor: pointer; }
.label { color: var(--el-text-color-secondary); font-size: 13px; }
.value { font-size: 28px; font-weight: 600; margin-top: 6px; font-variant-numeric: tabular-nums; }
.sub { font-size: 12px; color: var(--el-text-color-secondary); margin-top: 4px; }
</style>
