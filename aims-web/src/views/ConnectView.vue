<template>
  <div class="auth-page">
    <el-card class="auth-card">
      <template #header><b>{{ t('conn.title') }}</b></template>
      <el-form label-position="top" @submit.prevent="save">
        <el-form-item :label="t('conn.url')">
          <el-input v-model="url" placeholder="http://192.168.1.20:8000" data-testid="conn-url" autofocus />
        </el-form-item>
        <div class="hint">{{ t('conn.hint') }}</div>
        <div v-if="recent.length" class="recent">
          <el-tag v-for="r in recent" :key="r" class="tag" effect="plain" @click="url = r">{{ r }}</el-tag>
        </div>
        <el-alert v-if="err" type="error" :title="err" :closable="false" show-icon class="mt" />
        <el-button type="primary" native-type="submit" :loading="busy" class="mt" style="width: 100%" data-testid="conn-save">{{ t('conn.test') }}</el-button>
      </el-form>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { appFetch, normalizeServer, serverUrl, setServerUrl } from '@/platform'

/** 客户端首次启动：填 AIMS 服务器地址（客户端不带后端；本机装了 AIMS 安装包就是 127.0.0.1:8000） */
const { t } = useI18n()
const router = useRouter()
const url = ref(serverUrl() || 'http://127.0.0.1:8000')
const busy = ref(false)
const err = ref('')
const recent = ref<string[]>(JSON.parse(localStorage.getItem('aims_recent_servers') || '[]'))

async function save() {
  const u = normalizeServer(url.value)
  busy.value = true; err.value = ''
  try {
    const ctl = new AbortController()
    const timer = setTimeout(() => ctl.abort(), 5000)
    const r = await appFetch(u + '/health', { signal: ctl.signal })
    clearTimeout(timer)
    const j = await r.json().catch(() => ({}))
    if (!r.ok || j.status !== 'ok') throw new Error('HTTP ' + r.status)
    setServerUrl(u)
    localStorage.setItem('aims_recent_servers', JSON.stringify([u, ...recent.value.filter(x => x !== u)].slice(0, 5)))
    ElMessage.success(t('conn.ok', [j.version ?? '']))
    router.replace('/login')
  } catch (e: any) {
    err.value = t('conn.fail', [u, e?.name === 'AbortError' ? 'timeout' : e?.message ?? e])
  } finally {
    busy.value = false
  }
}
</script>

<style scoped>
.auth-page { min-height: 100vh; display: flex; align-items: center; justify-content: center; padding: 16px; background: var(--el-bg-color-page); }
.auth-card { width: 100%; max-width: 420px; }
.hint { font-size: 12px; color: var(--el-text-color-secondary); line-height: 1.6; }
.recent { margin-top: 10px; display: flex; flex-wrap: wrap; gap: 6px; }
.tag { cursor: pointer; }
.mt { margin-top: 14px; }
</style>
