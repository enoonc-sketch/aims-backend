/**
 * 旧版深链接改写（桌面托盘、文档、书签里都在用）：
 *   #page=dev&device=123   → /devices?device=123
 *   #dev/<设备编号>         → /devices?q=<设备编号>   （托盘"最近报警"）
 *   #alarm                  → /alarms
 *   #sys/advanced、#sys/settings → /system?tab=advanced
 * 单独成文件、只依赖页面清单，方便单测且不引入路由组件。
 */
import { pages } from './pages'

const SYS_TAB: Record<string, string> = { settings: 'advanced', advanced: 'advanced', network: 'network', security: 'security', audit: 'audit', users: 'users', roles: 'roles' }
export function legacyRoute(hash: string): { path: string; query?: Record<string, string> } | null {
  const h = hash.replace(/^#/, '')
  if (!h || h.startsWith('/')) return null
  if (h.startsWith('page=')) {
    const q = Object.fromEntries(new URLSearchParams(h))
    const p = pages.find(x => x.legacy === q.page)
    if (!p) return null
    delete q.page
    return { path: '/' + p.path, query: q }
  }
  const [page, sub] = h.split('/')
  const p = pages.find(x => x.legacy === page)
  if (!p) return null
  let arg = sub ?? ''
  try { arg = decodeURIComponent(arg) } catch { /* 保持原样 */ }
  if (page === 'dev' && arg) return { path: '/devices', query: { q: arg } }
  if (page === 'sys' && arg) return { path: '/system', query: { tab: SYS_TAB[arg] ?? arg } }
  return { path: '/' + p.path }
}
