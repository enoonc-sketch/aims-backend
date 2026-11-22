import { i18n } from '@/i18n'
const loc = () => (i18n.global.locale.value === 'zh' ? 'zh-CN' : 'en-US')
export const fmtTime = (s?: string | null) => (s ? new Date(s).toLocaleString(loc(), { hour12: false }) : '—')
export const fmtNum = (v?: number | null, d = 2) => (v == null || Number.isNaN(v) ? '—' : Number(v).toLocaleString(loc(), { maximumFractionDigits: d }))
export function fmtBytes(n?: number | null) {
  if (!n) return '—'
  const u = ['B', 'KB', 'MB', 'GB', 'TB']
  let i = 0
  let v = n
  while (v >= 1024 && i < u.length - 1) { v /= 1024; i++ }
  return v.toFixed(i ? 1 : 0) + ' ' + u[i]
}
export function fmtLag(sec?: number | null) {
  if (sec == null) return '—'
  if (sec < 60) return sec + 's'
  if (sec < 3600) return Math.round(sec / 60) + 'min'
  if (sec < 86400) return (sec / 3600).toFixed(1) + 'h'
  return (sec / 86400).toFixed(1) + 'd'
}
/** datetime-local 值 → 带时区 ISO，避免后端按 UTC 误读 */
export const toIso = (v: string | Date) => new Date(v).toISOString()
