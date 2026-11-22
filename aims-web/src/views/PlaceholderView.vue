<template>
  <el-empty :description="t('menu.' + String(route.meta.key))">
    <p>{{ t('common.todo') }}<a :href="legacyUrl" target="_blank">/ui#page={{ route.meta.legacy }}</a></p>
  </el-empty>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { useRoute } from 'vue-router'
import { useI18n } from 'vue-i18n'
const { t } = useI18n()
const route = useRoute()
const legacyUrl = computed(() => '/ui#page=' + String(route.meta.legacy))
</script>
