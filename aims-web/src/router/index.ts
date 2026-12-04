import { createRouter, createWebHashHistory } from 'vue-router'
import { routes, pages } from './routes'
import { legacyRoute } from './legacy'
export { legacyRoute }
import { useAuthStore } from '@/stores/auth'
import { needsServer } from '@/platform'
import { onSessionExpired, onMustChangePassword } from '@/api/http'

// 用 hash 模式：桌面版通过 file:// 或任意端口打开都不需要后端做 history 回退
export const router = createRouter({ history: createWebHashHistory(), routes })



router.beforeEach(to => {
  const auth = useAuthStore()

  // 旧版深链接兼容（桌面托盘和文档里都在用）：
  //   #page=dev&device=123   → /devices?device=123
  //   #dev/<设备编号>         → /devices?q=<设备编号>   （托盘"最近报警"）
  //   #alarm                  → /alarms
  //   #sys/advanced、#sys/settings → /system?tab=advanced
  // 在 main.ts 里于路由初始化前完成改写（见 legacyRoute）

  // 客户端还没配置服务器：先去连接页
  if (needsServer()) return to.name === 'connect' ? true : { name: 'connect' }
  if (to.name === 'connect') return true
  if (to.meta.public) {
    return auth.loggedIn ? { path: (to.query.redirect as string) || '/dashboard' } : true
  }
  if (!auth.loggedIn) return { name: 'login', query: { redirect: to.fullPath } }

  // 强制改密：改掉默认密码之前只能访问改密页
  if (auth.mustChangePassword && to.name !== 'change-password') return { name: 'change-password' }

  // 页面权限：以后端 /auth/me 的 pages 为准（系统设置 › 角色权限里配的 page.*），meta.roles 只作附加限制
  const legacy = to.meta.legacy
  const roles = to.meta.roles
  const denied = (legacy && !auth.canSeePage(legacy)) || (roles && !roles.some(r => auth.hasRole(r)))
  if (denied) {
    const first = pages.find(p => auth.canSeePage(p.legacy) && (!p.roles || p.roles.some(r => auth.hasRole(r))))
    const target = first ? '/' + first.path : '/system'
    return to.path === target ? true : { path: target, query: { denied: String(to.name) } }
  }
  return true
})

// 会话过期：任意页面统一跳回登录页
onSessionExpired(() => {
  const cur = router.currentRoute.value
  if (!cur.meta.public) router.replace({ name: 'login', query: { redirect: cur.fullPath } })
})

// 服务端返回 password_change_required：立即带去改密页
onMustChangePassword(() => {
  if (router.currentRoute.value.name !== 'change-password') router.replace({ name: 'change-password' })
})
