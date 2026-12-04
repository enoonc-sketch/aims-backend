<template>
  <div>
    <el-alert type="info" :title="t('st.tip')" :closable="false" class="mb" />
    <el-card shadow="never" class="mb">
      <el-form inline>
        <el-form-item :label="t('st.identity')">
          <el-radio-group v-model="mode" :disabled="running">
            <el-radio-button value="session">{{ t('st.session', [auth.user?.username ?? '']) }}</el-radio-button>
            <el-radio-button value="account">{{ t('st.account') }}</el-radio-button>
          </el-radio-group>
        </el-form-item>
        <template v-if="mode === 'account'">
          <el-form-item :label="t('login.user')"><el-input v-model.trim="acct.username" autocomplete="off" style="width: 130px" /></el-form-item>
          <el-form-item :label="t('login.pass')"><el-input v-model="acct.password" type="password" show-password autocomplete="new-password" style="width: 150px" /></el-form-item>
        </template>
      </el-form>
      <el-form inline>
        <el-form-item><el-checkbox v-model="doConn" :disabled="running">{{ t('st.conn', [ENDPOINTS.length]) }}</el-checkbox></el-form-item>
        <el-form-item>
          <el-checkbox v-model="doStress" :disabled="running || !auth.user?.is_superuser">{{ t('st.stress') }}</el-checkbox>
          <span v-if="!auth.user?.is_superuser" class="sub ml">{{ t('st.stressAdmin') }}</span>
        </el-form-item>
        <template v-if="doStress">
          <el-form-item :label="t('st.conc')"><el-input-number v-model="conc" :min="1" :max="50" :disabled="running" /></el-form-item>
          <el-form-item :label="t('st.rounds')"><el-input-number v-model="rounds" :min="1" :max="20" :disabled="running" /></el-form-item>
        </template>
      </el-form>
      <div class="toolbar">
        <el-button type="primary" :loading="running" :disabled="mode === 'account' && (!acct.username || !acct.password)" @click="run">{{ t('st.run') }}</el-button>
        <el-button :disabled="!running" @click="stop = true">{{ t('st.stop') }}</el-button>
        <el-button :disabled="!rows.length || running" @click="exportJson">{{ t('st.exportJson') }}</el-button>
        <el-button :disabled="!rows.length || running" @click="exportCsv">{{ t('st.exportCsv') }}</el-button>
        <div class="grow" />
        <el-progress v-if="running" :percentage="pct" style="width: 240px" />
      </div>
    </el-card>

    <el-alert v-if="summary" :type="summaryType" :title="summary" :closable="false" show-icon class="mb" />

    <el-row v-if="rows.length" :gutter="12" class="mb">
      <el-col :span="6"><StatCard :label="t('st.pass')" :value="count.pass" color="#52c41a" /></el-col>
      <el-col :span="6"><StatCard :label="t('st.warn')" :value="count.warn" color="#fa8c16" /></el-col>
      <el-col :span="6"><StatCard :label="t('st.fail')" :value="count.fail" color="#f5222d" /></el-col>
      <el-col :span="6"><StatCard :label="t('st.skip')" :value="count.skip" color="#8c8c8c" /></el-col>
    </el-row>

    <el-table v-cards :data="shown" border size="small" :empty-text="t('st.empty')" height="calc(100vh - 470px)">
      <el-table-column :label="t('tpl.category')" width="110"><template #default="{ row }">{{ t('st.cat.' + row.cat, row.cat) }}</template></el-table-column>
      <el-table-column prop="name" :label="t('lab.check')" min-width="320" show-overflow-tooltip />
      <el-table-column :label="t('st.result')" width="90">
        <template #default="{ row }"><el-tag size="small" :type="tagType(row.res)" effect="dark">{{ t('st.' + row.res) }}</el-tag></template>
      </el-table-column>
      <el-table-column prop="detail" :label="t('sys.detail')" min-width="220" show-overflow-tooltip />
    </el-table>
    <div class="toolbar mt">
      <el-checkbox v-model="onlyProblems">{{ t('st.onlyProblems') }}</el-checkbox>
    </div>
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { apiBase } from '@/api/http'
import { appFetch } from '@/platform'
import { saveBlob, toCsv } from '@/api/download'
import { useAuthStore } from '@/stores/auth'
import { useDeviceStore } from '@/stores/devices'
import { ENDPOINTS, healthUrl, judge, stress, timedGet, type Ctx, type Res, type Row } from '@/utils/selftest'
import StatCard from '@/components/StatCard.vue'

const { t } = useI18n()
const auth = useAuthStore()
const devices = useDeviceStore()
const mode = ref<'session' | 'account'>('session')
const acct = reactive({ username: '', password: '' })
const doConn = ref(true), doStress = ref(false), conc = ref(10), rounds = ref(3)
const running = ref(false), stop = ref(false)
const rows = ref<Row[]>([])
const onlyProblems = ref(false)
const progress = reactive({ done: 0, total: 1 })
const pct = computed(() => Math.min(100, Math.round((progress.done / Math.max(1, progress.total)) * 100)))
const summary = ref(''), summaryType = ref<'success' | 'warning' | 'error' | 'info'>('info')
const count = computed(() => rows.value.reduce((m, r) => ({ ...m, [r.res]: m[r.res] + 1 }), { pass: 0, warn: 0, fail: 0, skip: 0 } as Record<Res, number>))
const shown = computed(() => (onlyProblems.value ? rows.value.filter(r => r.res !== 'pass') : rows.value))
const tagType = (r: Res) => (r === 'pass' ? 'success' : r === 'warn' ? 'warning' : r === 'fail' ? 'danger' : 'info')
let startedAt = 0
onBeforeUnmount(() => { stop.value = true })

function add(cat: string, name: string, res: Res, detail: string) { rows.value.push({ cat, name, res, detail }) }

// 测试账号登录：令牌只放在这个变量里，测试结束即丢弃，不写 localStorage
async function loginTestAccount(): Promise<string | null> {
  const r = await appFetch(apiBase() + '/auth/login', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ username: acct.username, password: acct.password }) })
    .catch(e => ({ ok: false, status: 0, json: async () => ({ detail: e.message }), headers: new Headers() }) as unknown as Response)
  const b = await r.json().catch(() => ({}))
  if (r.ok && b.access_token) {
    if (b.must_change_password) { add('base', t('st.acctLogin'), 'fail', t('st.mustChange')); return null }
    add('base', t('st.acctLogin'), 'pass', acct.username)
    return b.access_token
  }
  const retry = Number(r.headers.get('Retry-After')) || 900
  add('base', t('st.acctLogin'), 'fail', r.status === 429 ? t('st.locked', [retry]) : r.status === 401 ? t('login.errBadCreds') : `${r.status} ${b.detail ?? ''}`)
  return null
}

async function run() {
  if (running.value) return
  running.value = true; stop.value = false; rows.value = []; summary.value = ''; startedAt = Date.now()
  let token: string | null = null
  try {
    // 1. 存活
    const h0 = Date.now()
    const hr = await appFetch(healthUrl(), { cache: 'no-store' }).then(r => r.ok, () => false)
    add('base', 'GET /health', hr ? 'pass' : 'fail', hr ? Date.now() - h0 + ' ms' : t('st.noBackend'))
    if (!hr) return finish()

    // 2. 身份
    if (mode.value === 'account') {
      token = await loginTestAccount()
      if (!token) return finish()
    } else if (!auth.loggedIn) {
      add('base', t('st.session', ['']), 'fail', t('st.needLogin')); return finish()
    }

    // 3. 参数上下文：取第一台设备和它的第一个组分
    const ctx: Ctx = {}
    try {
      await devices.load()
      const d = devices.list.find(x => x.components.length) ?? devices.list[0]
      if (d) { ctx.deviceId = d.id; ctx.component = d.components[0]?.component_name }
    } catch { /* 没设备也能测其余接口 */ }

    // 4. 逐个接口
    const okPaths: string[] = []
    if (doConn.value) {
      progress.total = ENDPOINTS.length; progress.done = 0
      for (const ep of ENDPOINTS) {
        if (stop.value) break
        const path = typeof ep.path === 'function' ? ep.path(ctx) : ep.path
        progress.done++
        if (!path) { add(ep.cat, t('st.needData'), 'skip', t('st.noDevice')); continue }
        const r = await timedGet(path, token)
        const j = judge(r)
        if (ep.admin && r.status === 403) j.detail = t('st.adminOnly')
        add(ep.cat, 'GET ' + path, j.res, j.res === 'warn' ? j.detail + ' ' + t('st.slow') : j.detail)
        if (r.ok) okPaths.push(path)
      }
    }

    // 5. 压测（仅超管）
    if (doStress.value && auth.user?.is_superuser && !stop.value) {
      const targets = okPaths.length ? okPaths : ['/auth/me', '/dashboard/stats']
      progress.total = targets.length * rounds.value; progress.done = 0
      const s = await stress(targets, rounds.value, conc.value, token, () => stop.value, (d, tot) => { progress.done = d; progress.total = tot })
      add('stress', t('st.stressN', [s.total, conc.value]), s.errRate <= 0.01 ? 'pass' : 'fail', t('st.stressDetail', [(s.errRate * 100).toFixed(1), s.rps.toFixed(1), s.throttled]))
      add('stress', 'P50 / P95 / P99', s.p95 <= 2000 ? 'pass' : s.p95 <= 5000 ? 'warn' : 'fail', `${s.p50} / ${s.p95} / ${s.p99} ms`)
      if (s.throttled) add('stress', t('st.throttled'), 'warn', t('st.throttledDetail', [s.throttled]))
      const h1 = Date.now()
      const after = await appFetch(healthUrl(), { cache: 'no-store' }).then(r => r.ok, () => false)
      add('stress', t('st.after'), after ? 'pass' : 'fail', after ? Date.now() - h1 + ' ms' : t('st.noBackend'))
    }
  } finally {
    token = null // 测试令牌用完即丢
    finish()
  }
}
function finish() {
  running.value = false
  const secs = ((Date.now() - startedAt) / 1000).toFixed(1)
  const c = count.value
  if (stop.value) { summary.value = t('st.stopped'); summaryType.value = 'warning'; return }
  summary.value = t('st.done', [c.pass, c.warn, c.fail, c.skip, secs])
  summaryType.value = c.fail ? 'error' : c.warn ? 'warning' : 'success'
}

function exportJson() {
  const body = { tool: 'AIMS 界面自检', at: new Date().toISOString(), page: location.origin, user: auth.user?.username, mode: mode.value, results: rows.value }
  saveBlob(new Blob([JSON.stringify(body, null, 2)], { type: 'application/json' }), `aims-selftest-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.json`)
}
function exportCsv() {
  const cols = ['cat', 'name', 'res', 'detail'].map(k => ({ key: k, label: k }))
  saveBlob(toCsv(rows.value as any, cols), `aims-selftest-${new Date().toISOString().slice(0, 10)}.csv`)
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; } .mt { margin-top: 8px; } .ml { margin-left: 6px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
</style>
