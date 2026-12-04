<template>
  <el-dialog v-model="open" :title="t('upd.title', [updateInfo?.version ?? ''])" width="480px" :close-on-click-modal="updateState !== 'downloading'">
    <div class="sub">{{ t('upd.current', [cur]) }}<template v-if="updateInfo?.date"> · {{ updateInfo.date.slice(0, 10) }}</template></div>
    <div v-if="updateInfo?.notes" class="notes">{{ updateInfo.notes }}</div>
    <el-progress v-if="updateState === 'downloading'" :percentage="progress" class="mt" />
    <el-alert v-if="updateState === 'error'" type="error" :title="updateError" :closable="false" class="mt" />
    <el-alert v-if="isAndroid" type="info" :title="t('upd.androidTip')" :closable="false" class="mt" />
    <template #footer>
      <el-button :disabled="updateState === 'downloading'" @click="skip">{{ t('upd.skip') }}</el-button>
      <el-button :disabled="updateState === 'downloading'" @click="open = false">{{ t('upd.later') }}</el-button>
      <el-button type="primary" :loading="updateState === 'downloading'" @click="installUpdate">{{ isAndroid ? t('upd.download') : t('upd.install') }}</el-button>
    </template>
  </el-dialog>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { platform } from '@/platform'
import { currentVersion, installUpdate, progress, skipVersion, updateError, updateInfo, updateState } from '@/platform/updater'

const open = defineModel<boolean>({ default: false })
const { t } = useI18n()
const isAndroid = platform === 'android'
const cur = ref('')
onMounted(async () => { cur.value = await currentVersion() })
function skip() { if (updateInfo.value) skipVersion(updateInfo.value.version); open.value = false }
</script>

<style scoped>
.sub { color: var(--el-text-color-secondary); font-size: 13px; }
.notes { margin-top: 12px; white-space: pre-wrap; line-height: 1.7; max-height: 280px; overflow: auto; background: var(--md-surface-2); padding: 12px; border-radius: 12px; }
.mt { margin-top: 12px; }
</style>
