<template>
  <div class="wrap">
    <el-card :header="t('client.appearance')">
      <el-form label-width="140px">
        <el-form-item :label="t('client.theme')">
          <el-radio-group v-model="app.theme">
            <el-radio-button value="system">{{ t('client.themeSystem') }}</el-radio-button>
            <el-radio-button value="light">{{ t('client.themeLight') }}</el-radio-button>
            <el-radio-button value="dark">{{ t('client.themeDark') }}</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item :label="t('client.accent')">
          <div class="swatches">
            <button v-for="c in ACCENTS" :key="c" class="sw" :class="{ on: app.accent === c }" :style="{ background: c }" @click="app.accent = c" />
            <el-color-picker v-model="app.accent" size="small" />
          </div>
        </el-form-item>
        <el-form-item :label="t('client.lang')">
          <el-radio-group v-model="app.lang"><el-radio-button value="zh">中文</el-radio-button><el-radio-button value="en">English</el-radio-button></el-radio-group>
        </el-form-item>
      </el-form>
    </el-card>

    <el-card v-if="isApp" :header="t('client.app')">
      <el-form label-width="140px">
        <el-form-item :label="t('client.server')">
          <code>{{ serverUrl() }}</code>
          <el-button link type="primary" class="ml" @click="changeServer">{{ t('conn.change') }}</el-button>
        </el-form-item>
        <template v-if="platform === 'desktop'">
          <el-form-item :label="t('client.closeToTray')">
            <el-switch v-model="closeToTray" @change="(v: any) => { localSet('aims_close_to_tray', v); invoke('set_close_to_tray', { enabled: !!v }) }" />
          </el-form-item>
          <el-form-item :label="t('client.autostart')">
            <el-switch v-model="autostart" :loading="autoBusy" @change="toggleAutostart" />
            <span class="sub ml">{{ t('client.autostartTip') }}</span>
          </el-form-item>
        </template>
        <el-form-item :label="t('client.platform')"><el-tag>{{ platform }}</el-tag></el-form-item>
        <el-form-item :label="t('upd.version')">
          <span>{{ cur }}</span>
          <el-button class="ml" :loading="updateState === 'checking'" @click="manualCheck">{{ t('upd.check') }}</el-button>
          <span v-if="updateState === 'none'" class="sub ml">{{ t('upd.latest') }}</span>
          <span v-if="updateState === 'error'" class="sub ml err">{{ updateError }}</span>
        </el-form-item>
      </el-form>
    </el-card>
    <UpdateDialog v-model="updOpen" />
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { useAppStore } from '@/stores/app'
import { useAuthStore } from '@/stores/auth'
import { invoke, isApp, platform, serverUrl } from '@/platform'
import { checkForUpdate, currentVersion, updateError, updateState } from '@/platform/updater'
import UpdateDialog from '@/components/UpdateDialog.vue'

const ACCENTS = ['#3d6fe0', '#6750a4', '#0b8a6f', '#c2410c', '#be185d', '#475569']
const { t } = useI18n()
const app = useAppStore()
const auth = useAuthStore()
const router = useRouter()
const localSet = (k: string, v: unknown) => localStorage.setItem(k, v ? '1' : '0')
const closeToTray = ref(localStorage.getItem('aims_close_to_tray') !== '0')
const autostart = ref(false), autoBusy = ref(false)
const cur = ref(''), updOpen = ref(false)
async function manualCheck() { if (await checkForUpdate(false)) updOpen.value = true }

onMounted(async () => {
  cur.value = await currentVersion()
  if (platform !== 'desktop') return
  invoke('set_close_to_tray', { enabled: closeToTray.value })
  try { autostart.value = await (await import('@tauri-apps/plugin-autostart')).isEnabled() } catch { /* 插件不可用 */ }
})
async function toggleAutostart(v: unknown) {
  autoBusy.value = true
  try {
    const a = await import('@tauri-apps/plugin-autostart')
    v ? await a.enable() : await a.disable()
  } catch (e: any) { ElMessage.error(String(e?.message ?? e)); autostart.value = !v } finally { autoBusy.value = false }
}
async function changeServer() { await auth.logout(); router.replace('/connect') }
</script>

<style scoped>
.wrap { display: grid; gap: 16px; max-width: 760px; }
.swatches { display: flex; align-items: center; gap: 10px; }
.sw { width: 28px; height: 28px; border-radius: 50%; border: 2px solid transparent; cursor: pointer; outline: none; }
.sw.on { border-color: var(--md-on-surface); box-shadow: 0 0 0 2px var(--el-bg-color) inset; }
.ml { margin-left: 8px; }

.err { color: var(--el-color-danger); }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
</style>
