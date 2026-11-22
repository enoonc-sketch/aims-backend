/**
 * 客户端自动更新。
 *  - 桌面：Tauri updater，端点 = 当前连接的 AIMS 服务器 /api/v1/client/update/{{target}}/{{arch}}/{{current_version}}
 *    （内网离线可用；服务器没放包时回退到 tauri.conf.json 里的 GitHub 地址）。更新包必须通过公钥验签才会安装。
 *  - 安卓：Tauri updater 不支持安卓自更新，改为查询 /client/latest，有新版就提示下载 APK 手动安装。
 *  - Web 版：什么都不做（随服务器升级）。
 */
import { ref } from 'vue'
import { apiBase, http } from '@/api/http'
import { tokens } from '@/api/tokens'
import { invoke, isApp, listen, platform } from './index'

export interface UpdateInfo { version: string; notes: string; date?: string | null; apk?: string | null }
export const updateState = ref<'idle' | 'checking' | 'available' | 'downloading' | 'ready' | 'none' | 'error'>('idle')
export const updateInfo = ref<UpdateInfo | null>(null)
export const progress = ref(0)
export const updateError = ref('')

const K_SKIP = 'aims_update_skip'
const K_LAST = 'aims_update_last_check'

export async function currentVersion(): Promise<string> {
  if (!isApp) return import.meta.env.VITE_APP_VERSION ?? 'web'
  try { return await (await import('@tauri-apps/api/app')).getVersion() } catch { return '0.0.0' }
}

/** silent=true：启动时 / 定时检查，用户跳过的版本不再提示 */
export async function checkForUpdate(silent = false): Promise<UpdateInfo | null> {
  if (!isApp || !tokens.access()) return null
  updateState.value = 'checking'; updateError.value = ''
  localStorage.setItem(K_LAST, String(Date.now()))
  try {
    if (platform === 'android') {
      const r = await http.get<{ available: boolean; version?: string; notes?: string; pub_date?: string; android_apk?: string | null }>('/client/latest')
      const cur = await currentVersion()
      if (!r.available || !r.version || !newer(r.version, cur) || !r.android_apk) return none()
      return found({ version: r.version, notes: r.notes ?? '', date: r.pub_date, apk: r.android_apk }, silent)
    }
    // 桌面：由 Rust 侧检查（端点 = 当前服务器，只能在 Rust 里运行时设置）
    const u = await invoke<UpdateInfo | null>('check_update', { serverApi: apiBase(), token: tokens.access() })
    if (!u) return none()
    return found({ version: u.version, notes: u.notes ?? '', date: u.date }, silent)
  } catch (e: any) {
    updateState.value = 'error'
    updateError.value = String(e?.message ?? e)
    return null
  }
}
function none() { updateState.value = 'none'; updateInfo.value = null; return null }
function found(info: UpdateInfo, silent: boolean) {
  if (silent && localStorage.getItem(K_SKIP) === info.version) { updateState.value = 'none'; return null }
  updateInfo.value = info; updateState.value = 'available'
  return info
}
export function skipVersion(v: string) { localStorage.setItem(K_SKIP, v); updateState.value = 'none' }

/** 下载并安装；桌面装完重启（Windows 安装器会先关掉程序） */
export async function installUpdate() {
  if (platform === 'android') {
    const name = updateInfo.value?.apk
    if (!name) return
    const { openUrl } = await import('@tauri-apps/plugin-opener')
    await openUrl(apiBase() + '/client/files/' + encodeURIComponent(name))
    return
  }
  updateState.value = 'downloading'; progress.value = 0
  const off = await listen('update-progress', (p: any) => { progress.value = p?.total ? Math.round((p.downloaded / p.total) * 100) : 0 })
  try {
    await invoke('install_update') // 成功时 Rust 直接重启，不会返回
    updateState.value = 'ready'
  } catch (e: any) {
    updateState.value = 'error'; updateError.value = String(e?.message ?? e)
  } finally {
    off()
  }
}

/** 语义化版本比较 a > b */
export function newer(a: string, b: string): boolean {
  const p = (v: string) => v.replace(/^v/, '').split(/[.+-]/).slice(0, 3).map(x => parseInt(x, 10) || 0)
  const [x, y] = [p(a), p(b)]
  for (let i = 0; i < 3; i++) if (x[i] !== y[i]) return x[i] > y[i]
  return false
}

/** 启动 10 秒后检查一次，之后每 6 小时 */
export function scheduleUpdateChecks(onFound: (i: UpdateInfo) => void) {
  if (!isApp) return () => {}
  const run = async () => { const i = await checkForUpdate(true); if (i) onFound(i) }
  const t1 = setTimeout(run, 10_000)
  const t2 = setInterval(run, 6 * 3600_000)
  return () => { clearTimeout(t1); clearInterval(t2) }
}
