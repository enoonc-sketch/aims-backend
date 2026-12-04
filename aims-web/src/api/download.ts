import { request } from './http'
import { isTauri } from '@/platform'

/** 带令牌下载（模板、导出），替代旧版 downloadTemplate */
export async function downloadFile(path: string, fallbackName = 'download') {
  const resp = await request<Response>(path, { raw: true, timeout: 60000 })
  const cd = resp.headers.get('Content-Disposition') || ''
  const m = /filename\*=UTF-8''([^;]+)|filename="?([^";]+)"?/i.exec(cd)
  const name = m ? decodeURIComponent(m[1] || m[2]) : fallbackName
  saveBlob(await resp.blob(), name)
}
/** 保存文件：浏览器里触发下载；客户端里弹"另存为"对话框（WebView 的 <a download> 在各平台表现不一致） */
export async function saveBlob(blob: Blob, name: string) {
  if (isTauri) {
    const { save } = await import('@tauri-apps/plugin-dialog')
    const path = await save({ defaultPath: name })
    if (!path) return
    const { writeFile } = await import('@tauri-apps/plugin-fs')
    await writeFile(path, new Uint8Array(await blob.arrayBuffer()))
    return
  }
  const url = URL.createObjectURL(blob)
  const a = document.createElement('a')
  a.href = url
  a.download = name
  a.click()
  setTimeout(() => URL.revokeObjectURL(url), 1000)
}
export function toCsv(rows: Record<string, unknown>[], cols: { key: string; label: string }[]) {
  const esc = (v: unknown) => {
    let s = v == null ? '' : String(v)
    if (/^[=+\-@]/.test(s)) s = "'" + s // 防 CSV 公式注入
    return /[",\n]/.test(s) ? '"' + s.replace(/"/g, '""') + '"' : s
  }
  const lines = [cols.map(c => esc(c.label)).join(','), ...rows.map(r => cols.map(c => esc(r[c.key])).join(','))]
  return new Blob(['\ufeff' + lines.join('\r\n')], { type: 'text/csv;charset=utf-8' })
}
