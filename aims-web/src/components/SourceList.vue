<template>
  <div v-if="sources.length" class="src">
    <div class="sub">{{ t('ai.refs') }}</div>
    <el-card v-for="(s, i) in sources" :key="i" shadow="never" class="item">
      <div><el-tag size="small">{{ s.type }}</el-tag> <b>{{ s.title }}</b> <span v-if="s.score != null" class="sub">score {{ s.score.toFixed(2) }}</span></div>
      <div v-if="s.excerpt" class="sub ex">{{ s.excerpt }}</div>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { useI18n } from 'vue-i18n'
import type { SourceRef } from '@/api/types3'
defineProps<{ sources: SourceRef[] }>()
const { t } = useI18n()
</script>

<style scoped>
.src { margin-top: 12px; }
.item { margin-top: 6px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.ex { margin-top: 4px; white-space: pre-wrap; }
</style>
