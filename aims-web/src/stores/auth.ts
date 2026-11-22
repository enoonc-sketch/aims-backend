import { defineStore } from 'pinia'
import { computed, ref } from 'vue'
import { authApi, type Me } from '@/api/auth'
import { tokens } from '@/api/tokens'
import { storeTokens, scheduleRefresh, cancelRefresh, onSessionExpired, onTokensChanged, onMustChangePassword, reportUiState, migrateLegacyTokens, ApiError } from '@/api/http'

export const useAuthStore = defineStore('auth', () => {
  const user = ref<Me | null>(null)
  const mustChangePassword = ref(tokens.mustChangePassword())
  const expired = ref(false) // 用于登录页显示"会话已过期"

  const loggedIn = computed(() => !!user.value)
  const isAdmin = computed(() => !!user.value?.is_superuser || hasRole('admin'))

  /** 后端 access.PAGE_IDS 里登记了 page.* 权限的页面；不在其中的页面（calib 标定、sys 系统设置）
   *  没有页面级权限，由各接口自己的权限控制（例如标定写入需要 calibration.write） */
  const GATED_PAGES = ['dash', 'dev', 'comm', 'alarm', 'data', 'danal', 'ai', 'know', 'tpl', 'maint', 'asset', 'lab', 'ext']
  /** 按后端 /auth/me 的 pages 判断页面权限（系统设置 › 角色权限里配置的 page.*）；pages 为 null = 不限制 */
  function canSeePage(legacyId: string) {
    const pages = user.value?.pages
    if (!Array.isArray(pages) || !GATED_PAGES.includes(legacyId)) return true
    return pages.includes(legacyId)
  }

  function hasRole(code: string) {
    if (!user.value) return false
    if (user.value.is_superuser) return true
    return (user.value.roles || []).includes(code)
  }
  // 与旧版 aimsCan* 保持一致
  const can = {
    ack: () => hasRole('operator') || hasRole('maintainer') || hasRole('admin'),
    resolve: () => hasRole('maintainer') || hasRole('admin'),
    calibrate: () => hasRole('maintainer') || hasRole('admin'),
    ruleWrite: () => hasRole('admin'),
    deleteData: () => hasRole('admin'),
  }

  onTokensChanged(() => { mustChangePassword.value = tokens.mustChangePassword() })
  onMustChangePassword(() => { mustChangePassword.value = true })
  onSessionExpired(() => {
    user.value = null
    mustChangePassword.value = false
    expired.value = true
  })

  async function loadMe() {
    const me = await authApi.me()
    user.value = me
    if (me.must_change_password !== undefined) {
      tokens.setMustChangePassword(!!me.must_change_password)
      mustChangePassword.value = !!me.must_change_password
    }
    return me
  }

  /** 启动时恢复会话 */
  async function bootstrap() {
    await migrateLegacyTokens()          // 1.3：旧版 localStorage 令牌 → HttpOnly Cookie
    if (!tokens.hasSession()) return
    try {
      await loadMe()
      scheduleRefresh()
      reportUiState()
    } catch {
      /* 令牌失效：http 层已清理，留在未登录状态 */
    }
  }

  async function login(username: string, password: string) {
    const d = await authApi.login(username, password)
    storeTokens(d)
    expired.value = false
    return loadMe()
  }

  async function logout() {
    await authApi.logout(tokens.refresh())
    tokens.clear()
    cancelRefresh()
    reportUiState()
    user.value = null
    mustChangePassword.value = false
  }

  async function changePassword(current: string, next: string) {
    const d = await authApi.changePassword(current, next)
    storeTokens(d) // 新令牌里 must_change_password=false，标志随之清除
    mustChangePassword.value = tokens.mustChangePassword()
    return d
  }

  return { user, mustChangePassword, expired, loggedIn, isAdmin, hasRole, canSeePage, can, bootstrap, login, logout, changePassword, loadMe }
})

export { ApiError }
