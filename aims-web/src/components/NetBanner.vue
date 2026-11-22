<template>
  <el-alert v-if="netState.offline" role="alert" aria-live="assertive" type="error" :closable="false" center show-icon class="net-banner">
    <template #title>
      {{ t('common.offline') }}
      <el-button v-if="hasSaved" link type="primary" @click="resetEndpoint">{{ t('common.resetEndpoint') }}</el-button>
    </template>
  </el-alert>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import { useI18n } from 'vue-i18n'
import { netState, resetEndpoint } from '@/api/netState'
import { tokens } from '@/api/tokens'
const { t } = useI18n()
const hasSaved = computed(() => netState.offline && !!tokens.savedEndpoint())
</script>

<style scoped>
.net-banner { position: fixed; top: 0; left: 0; right: 0; z-index: 3000; border-radius: 0; }
</style>
