<template>
  <!--
    自适应导航（Material 3 规则，与 FlClash 相同）：
      ≥ 1200px：展开的侧边栏（图标 + 文字 + 账号卡片）
      600–1199：窄导航栏（图标 + 小字）
      < 600（手机）：底部导航栏，4 个常用页 + “更多”
  -->
  <div class="shell" :class="mode">
    <nav v-if="mode !== 'bar'" class="side" :aria-label="t('shell.nav')" :class="{ rail: mode === 'rail' || app.collapsed }">
      <div class="brand" role="button" tabindex="0" :aria-label="t('shell.collapse')" @click="mode === 'drawer' && (app.collapsed = !app.collapsed)">
        <div class="logo">A</div>
        <span v-if="expanded" class="name">AIMS</span>
      </div>
      <el-scrollbar class="nav-scroll">
        <router-link v-for="p in visiblePages" :key="p.path" :to="'/' + p.path" class="item" :class="{ active: isActive(p.path) }" :title="t('menu.' + p.key)" :aria-current="isActive(p.path) ? 'page' : undefined">
          <span class="pill" aria-hidden="true"><el-icon :size="20"><component :is="iconOf(p.key)" /></el-icon></span>
          <span class="label">{{ t('menu.' + p.key) }}</span>
          <el-badge v-if="p.key === 'alarms' && activeAlarms > 0" :value="activeAlarms" :max="99" class="badge" />
        </router-link>
      </el-scrollbar>
      <div class="foot">
        <el-dropdown trigger="click" placement="top-start" @command="onCmd">
          <div class="me">
            <el-avatar :size="32">{{ initial }}</el-avatar>
            <div v-if="expanded" class="me-text">
              <div class="me-name">{{ auth.user?.full_name || auth.user?.username }}</div>
              <div class="me-sub">{{ auth.user?.permission || (auth.user?.is_superuser ? t('app.admin') : '') }}</div>
            </div>
          </div>
          <template #dropdown>
            <el-dropdown-menu>
              <el-dropdown-item command="theme">{{ t('shell.theme.' + app.theme) }}</el-dropdown-item>
              <el-dropdown-item command="lang">{{ app.lang === 'zh' ? 'English' : '中文' }}</el-dropdown-item>
              <el-dropdown-item command="pwd">{{ t('app.changePwd') }}</el-dropdown-item>
              <el-dropdown-item v-if="isApp" command="server">{{ t('conn.change') }}</el-dropdown-item>
              <el-dropdown-item command="logout" divided>{{ t('app.logout') }}</el-dropdown-item>
            </el-dropdown-menu>
          </template>
        </el-dropdown>
      </div>
    </nav>

    <main class="content" :aria-label="currentTitle">
      <header class="topbar">
        <h1 class="title">{{ currentTitle }}</h1>
        <div class="spacer" />
        <span v-if="mode !== 'bar'" class="clock">{{ now }}</span>
        <el-button v-if="mode === 'bar'" circle text :aria-label="t('shell.theme.' + app.theme)" @click="onCmd('theme')"><el-icon><component :is="app.dark ? Moon : Sunny" /></el-icon></el-button>
      </header>
      <el-alert v-if="route.query.denied" type="error" :title="t('common.denied')" show-icon class="mb" />
      <div class="page"><router-view /></div>
    </main>

    <nav v-if="mode === 'bar'" class="bottom" :aria-label="t('shell.nav')">
      <router-link v-for="p in primaryPages" :key="p.path" :to="'/' + p.path" class="tab" :class="{ active: isActive(p.path) }">
        <span class="pill"><el-icon :size="22"><component :is="iconOf(p.key)" /></el-icon>
          <el-badge v-if="p.key === 'alarms' && activeAlarms > 0" :value="activeAlarms" :max="99" class="badge" /></span>
        <span class="tab-label">{{ t('menu.' + p.key) }}</span>
      </router-link>
      <a class="tab" role="button" tabindex="0" :class="{ active: moreActive }" :aria-label="t('shell.more')" @click="moreOpen = true" @keydown.enter="moreOpen = true">
        <span class="pill"><el-icon :size="22"><Grid /></el-icon></span>
        <span class="tab-label">{{ t('shell.more') }}</span>
      </a>
    </nav>

    <UpdateDialog v-model="updOpen" />
    <el-drawer v-model="moreOpen" direction="btt" size="auto" :with-header="false" class="more-sheet">
      <div class="grip" />
      <div class="more-grid">
        <router-link v-for="p in otherPages" :key="p.path" :to="'/' + p.path" class="more-item" @click="moreOpen = false">
          <span class="pill"><el-icon :size="22"><component :is="iconOf(p.key)" /></el-icon></span>
          <span>{{ t('menu.' + p.key) }}</span>
        </router-link>
      </div>
      <div class="more-actions">
        <el-button text @click="onCmd('lang')">{{ app.lang === 'zh' ? 'English' : '中文' }}</el-button>
        <el-button text @click="onCmd('pwd')">{{ t('app.changePwd') }}</el-button>
        <el-button v-if="isApp" text @click="onCmd('server')">{{ t('conn.change') }}</el-button>
        <el-button text type="danger" @click="onCmd('logout')">{{ t('app.logout') }}</el-button>
      </div>
    </el-drawer>
  </div>
</template>

<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import {
  Odometer, Cpu, Connection, Bell, DataLine, TrendCharts, MagicStick, Reading, Tools, Box,
  Histogram, Aim, Files, Cloudy, Setting, Grid, Moon, Sunny,
} from '@element-plus/icons-vue'
import { useAuthStore } from '@/stores/auth'
import { useAppStore } from '@/stores/app'
import { pages } from '@/router/routes'
import { isApp, invoke, listen } from '@/platform'
import { http } from '@/api/http'
import UpdateDialog from '@/components/UpdateDialog.vue'
import { scheduleUpdateChecks } from '@/platform/updater'

const { t } = useI18n()
const auth = useAuthStore()
const app = useAppStore()
const route = useRoute()
const router = useRouter()

const ICONS: Record<string, unknown> = {
  dashboard: Odometer, devices: Cpu, comm: Connection, alarms: Bell, data: DataLine, analysis: TrendCharts,
  ai: MagicStick, knowledge: Reading, maintenance: Tools, assets: Box, lab: Histogram, calibration: Aim,
  templates: Files, external: Cloudy, system: Setting,
}
const iconOf = (k: string) => ICONS[k] ?? Grid

// 布局模式随窗口宽度切换
const width = ref(window.innerWidth)
const onResize = () => { width.value = window.innerWidth }
const mode = computed(() => (width.value < 600 ? 'bar' : width.value < 1200 ? 'rail' : 'drawer'))
const expanded = computed(() => mode.value === 'drawer' && !app.collapsed)

const visiblePages = computed(() => pages.filter(p => auth.canSeePage(p.legacy) && (!p.roles || p.roles.some(r => auth.hasRole(r)))))
const PRIMARY = ['dashboard', 'devices', 'alarms', 'calibration']
const primaryPages = computed(() => visiblePages.value.filter(p => PRIMARY.includes(p.key)))
const otherPages = computed(() => visiblePages.value.filter(p => !PRIMARY.includes(p.key)))
const isActive = (path: string) => route.path === '/' + path || route.path.startsWith('/' + path + '/')
const moreActive = computed(() => otherPages.value.some(p => isActive(p.path)))
const moreOpen = ref(false)
const currentTitle = computed(() => { const p = pages.find(x => isActive(x.path)); return p ? t('menu.' + p.key) : 'AIMS' })
const initial = computed(() => (auth.user?.full_name || auth.user?.username || '?').slice(0, 1).toUpperCase())

// 时钟（对应旧版 updateClock）
const now = ref('')
const tick = () => { now.value = new Date().toLocaleString(app.lang === 'zh' ? 'zh-CN' : 'en-US', { hour12: false }) }
tick()
const clock = setInterval(tick, 1000)

// 未确认报警数：导航角标 + 桌面托盘提示（客户端由 Rust 侧画托盘菜单）
const activeAlarms = ref(0)
async function pollAlarms() {
  try {
    const list = await http.get<unknown[]>('/alarms?status=active&limit=200')
    const n = list.length
    if (n > activeAlarms.value && activeAlarms.value >= 0 && isApp) notifyNew(n - activeAlarms.value)
    activeAlarms.value = n
    invoke('set_alarm_count', { count: n })
  } catch { /* 离线时不打扰 */ }
}
let first = true
async function notifyNew(delta: number) {
  if (first) { first = false; return } // 启动时不弹
  try {
    const n = await import('@tauri-apps/plugin-notification')
    if (!(await n.isPermissionGranted()) && (await n.requestPermission()) !== 'granted') return
    n.sendNotification({ title: 'AIMS', body: t('shell.newAlarms', [delta]) })
  } catch { /* 通知插件不可用时忽略 */ }
}
let poll: ReturnType<typeof setInterval>
let unlisten: (() => void) | undefined
const updOpen = ref(false)
let stopUpd: () => void = () => {}
onMounted(async () => {
  window.addEventListener('resize', onResize)
  app.loadUiSettings()
  pollAlarms()
  poll = setInterval(pollAlarms, Math.max(15, app.refreshInterval) * 1000)
  // 托盘菜单“打开报警 / 打开设置”等：Rust 发 navigate 事件过来
  stopUpd = scheduleUpdateChecks(() => { updOpen.value = true })
  unlisten = await listen('navigate', p => router.push(String(p)))
  invoke('set_close_to_tray', { enabled: localStorage.getItem('aims_close_to_tray') !== '0' })
})
watch(() => route.path, () => { if (route.path === '/alarms') pollAlarms() })
onBeforeUnmount(() => { stopUpd(); window.removeEventListener('resize', onResize); clearInterval(clock); clearInterval(poll); unlisten?.() })

const THEMES = ['system', 'light', 'dark'] as const
async function onCmd(c: string) {
  if (c === 'theme') app.theme = THEMES[(THEMES.indexOf(app.theme) + 1) % 3]
  if (c === 'lang') app.lang = app.lang === 'zh' ? 'en' : 'zh'
  if (c === 'pwd') router.push('/change-password')
  if (c === 'server') { await auth.logout(); router.replace('/connect') }
  if (c === 'logout') { await auth.logout(); router.replace('/login') }
  moreOpen.value = false
}
</script>

<style scoped>
.shell { display: flex; height: 100vh; background: var(--md-surface); }
.shell.bar { flex-direction: column; }

/* ---------- 侧边栏 / 窄导航栏 ---------- */
.side { width: 240px; flex-shrink: 0; display: flex; flex-direction: column; padding: 12px 12px 8px; transition: width .2s; background: var(--md-surface); }
.side.rail { width: 84px; padding: 12px 6px 8px; }
.brand { display: flex; align-items: center; gap: 10px; height: 48px; padding: 0 12px; cursor: pointer; user-select: none; }
.rail .brand { justify-content: center; padding: 0; }
.logo { width: 36px; height: 36px; border-radius: 12px; background: var(--md-primary); color: #fff; font-weight: 800; display: grid; place-items: center; }
.name { font-size: 20px; font-weight: 700; letter-spacing: .5px; }
.nav-scroll { flex: 1; margin-top: 8px; }
.item { position: relative; display: flex; align-items: center; gap: 12px; height: 52px; padding: 0 16px; margin: 2px 0; border-radius: 26px;
  color: var(--md-on-surface); text-decoration: none; font-size: 14px; font-weight: 500; }
.item:hover { background: var(--md-surface-2); }
.item.active { background: color-mix(in srgb, var(--md-primary) 16%, transparent); color: var(--md-primary); font-weight: 600; }
.pill { display: grid; place-items: center; position: relative; }
.rail .item { flex-direction: column; justify-content: center; gap: 4px; height: 64px; padding: 0; border-radius: 16px; font-size: 11px; }
.rail .item.active { background: transparent; }
.rail .item .pill { width: 56px; height: 32px; border-radius: 16px; }
.rail .item.active .pill { background: color-mix(in srgb, var(--md-primary) 18%, transparent); }
.rail .label { max-width: 76px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
.badge { position: absolute; right: 14px; }
.rail .badge { top: 4px; right: 10px; }
.foot { padding-top: 8px; border-top: 1px solid var(--el-border-color-lighter); }
.me { display: flex; align-items: center; gap: 10px; padding: 8px; border-radius: 16px; cursor: pointer; }
.me:hover { background: var(--md-surface-2); }
.rail .me { justify-content: center; }
.me-text { min-width: 0; }
.me-name { font-weight: 600; font-size: 13px; }
.me-sub { font-size: 11px; color: var(--el-text-color-secondary); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; max-width: 150px; }

/* ---------- 内容区 ---------- */
.content { flex: 1; min-width: 0; display: flex; flex-direction: column; background: var(--el-bg-color); border-radius: 28px 0 0 0; overflow: hidden; }
.bar .content { border-radius: 0; }
.topbar { display: flex; align-items: center; gap: 12px; height: 64px; padding: 0 24px; flex-shrink: 0; }
.bar .topbar { height: 56px; padding: 0 16px; }
.title { margin: 0; font-size: 22px; font-weight: 600; }
.bar .title { font-size: 20px; }
.spacer { flex: 1; }
.clock { color: var(--el-text-color-secondary); font-variant-numeric: tabular-nums; font-size: 13px; }
.page { flex: 1; overflow: auto; padding: 0 24px 24px; }
.bar .page { padding: 0 12px calc(12px + env(safe-area-inset-bottom)); }
.mb { margin: 0 24px 12px; }

/* ---------- 底部导航栏 ---------- */
.bottom { display: flex; height: calc(72px + env(safe-area-inset-bottom)); padding-bottom: env(safe-area-inset-bottom); background: var(--md-surface-1); flex-shrink: 0; }
.tab { flex: 1; display: flex; flex-direction: column; align-items: center; justify-content: center; gap: 4px; color: var(--md-on-surface); text-decoration: none; font-size: 12px; cursor: pointer; }
.tab .pill { width: 64px; height: 32px; border-radius: 16px; }
.tab.active .pill { background: color-mix(in srgb, var(--md-primary) 20%, transparent); color: var(--md-primary); }
.tab.active { font-weight: 600; }
.tab .badge { position: absolute; top: -4px; right: 8px; }

/* ---------- “更多”底部面板 ---------- */
.grip { width: 32px; height: 4px; border-radius: 2px; background: var(--md-outline); margin: 4px auto 16px; }
.more-grid { display: grid; grid-template-columns: repeat(4, 1fr); gap: 8px; }
.more-item { display: flex; flex-direction: column; align-items: center; gap: 6px; padding: 12px 4px; border-radius: 16px; color: var(--md-on-surface); text-decoration: none; font-size: 12px; text-align: center; }
.more-item:hover { background: var(--md-surface-2); }
.more-item .pill { width: 48px; height: 48px; border-radius: 16px; background: var(--md-surface-2); }
.more-actions { display: flex; flex-wrap: wrap; justify-content: center; gap: 4px; margin-top: 12px; padding-bottom: env(safe-area-inset-bottom); }
</style>
