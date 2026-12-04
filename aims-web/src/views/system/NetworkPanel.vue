<template>
  <div v-loading="loading">
    <el-alert v-if="snap?.pending_restart.length" type="warning" :title="t('sys.netPending', [snap.pending_restart.join(', ')])" :closable="false" class="mb" />
    <el-alert v-if="snap?.env_error" type="error" :title="snap.env_error" :closable="false" class="mb" />
    <el-card :header="t('sys.netConfig')" shadow="never" class="mb">
      <el-form v-if="snap" label-width="170px">
        <el-form-item :label="t('sys.net.HOST')">
          <el-radio-group v-model="vals.HOST">
            <el-radio-button v-for="h in snap.host_choices" :key="h" :value="h">{{ h === '127.0.0.1' ? t('sys.localOnly') : t('sys.lan') }}</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <el-form-item v-for="k in keys.filter(k => k !== 'HOST')" :key="k" :label="t('sys.net.' + k)">
          <el-input v-model="vals[k]" style="max-width: 420px" />
          <span v-if="snap.running[k] !== vals[k]" class="sub ml">{{ t('sys.running', [snap.running[k] || '—']) }}</span>
        </el-form-item>
        <el-alert v-if="vals.HOST !== '127.0.0.1' && snap.values.HOST === '127.0.0.1'" type="error" :title="t('sys.lanWarn')" :closable="false" class="mb" />
        <el-button type="primary" :loading="saving" @click="save">{{ t('common.save') }}</el-button>
        <div class="sub mt">{{ t('sys.envFile') }}: {{ snap.env_file ?? '—' }}</div>
        <div class="sub">{{ t('sys.urls') }}: <span v-for="u in snap.access_urls" :key="u" class="ml">{{ u }}</span></div>
      </el-form>
    </el-card>
    <el-card :header="t('sys.netTools')" shadow="never">
      <div class="toolbar">
        <el-input v-model.trim="target" :placeholder="t('sys.targetPh')" style="width: 240px" />
        <el-button :loading="busy === 'test'" @click="run('test')">{{ t('sys.netTest') }}</el-button>
        <el-input v-model.trim="dnsName" placeholder="example.com" style="width: 200px" />
        <el-button :loading="busy === 'dns'" :disabled="!dnsName" @click="run('dns')">DNS</el-button>
        <el-button :loading="busy === 'gw'" @click="run('gw')">{{ t('sys.checkGw') }}</el-button>
      </div>
      <pre v-if="out" class="raw">{{ out }}</pre>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { sysApi } from '@/api/system'
import type { NetSnapshot } from '@/api/types3'

const keys = ['HOST', 'PORT', 'ALLOWED_HOSTS', 'CORS_ORIGINS', 'TRUSTED_PROXY_IPS', 'HTTP_PROXY', 'HTTPS_PROXY', 'NO_PROXY']
const { t } = useI18n()
const snap = ref<NetSnapshot | null>(null), loading = ref(false), saving = ref(false)
const vals = reactive<Record<string, string>>({})
async function load() { loading.value = true; try { snap.value = await sysApi.network(); Object.assign(vals, snap.value.values) } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false } }
onMounted(load)
async function save() {
  // 改成局域网监听需要二次确认（后端 confirm_lan）
  let confirmLan = false
  if (vals.HOST !== '127.0.0.1' && snap.value?.values.HOST === '127.0.0.1') {
    await ElMessageBox.confirm(t('sys.lanConfirm'), t('sys.lan'), { type: 'error' }); confirmLan = true
  }
  saving.value = true
  try { await sysApi.saveNetwork({ ...vals }, confirmLan); ElMessage.success(t('sys.savedRestart')); load() }
  catch (e: any) { const errs = (e.detail as any)?.errors; ElMessage.error(errs ? JSON.stringify(errs) : e.message) } finally { saving.value = false }
}
const target = ref(''), dnsName = ref(''), busy = ref(''), out = ref('')
async function run(kind: 'test' | 'dns' | 'gw') {
  busy.value = kind
  try {
    const r = kind === 'test' ? await sysApi.networkTest(target.value || undefined) : kind === 'dns' ? await sysApi.dns([dnsName.value]) : await sysApi.checkGateways()
    out.value = JSON.stringify(r, null, 2)
  } catch (e: any) { out.value = e.message } finally { busy.value = '' }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.ml { margin-left: 8px; }
.raw { font-size: 12px; max-height: 360px; overflow: auto; background: var(--el-fill-color-light); padding: 8px; }
</style>
