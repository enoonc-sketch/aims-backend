<template>
  <el-tag :type="type" size="small" effect="light">{{ t('status.' + status, status) }}</el-tag>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { useI18n } from 'vue-i18n'
const props = defineProps<{ status: string }>()
const { t } = useI18n()
const map: Record<string, 'success' | 'info' | 'warning' | 'danger' | 'primary'> = {
  online: 'success', offline: 'info', warning: 'warning', fault: 'danger', calibrating: 'primary', maintenance: 'warning',
  pass: 'success', fail: 'danger', adjusted: 'warning',
}
const type = computed(() => map[props.status] ?? 'info')
</script>
