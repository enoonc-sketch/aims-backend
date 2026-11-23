import { TOKEN_KEY } from '@/services/http';

/** 阶段 D 第五期共享格式化/下载工具（与旧前端 calibFmt/extFmt/studioNum 口径一致）。 */

export function fmtTime(t?: string | null): string {
  return t ? String(t).replace('T', ' ').slice(0, 19) : '-';
}

export function fmtDate(t?: string | null): string {
  return t ? String(t).slice(0, 10) : '-';
}

export function fmtNum(v: unknown, digits = 4): string {
  if (v == null || v === '') return '-';
  const n = Number(v);
  return Number.isFinite(n) ? n.toFixed(digits) : String(v);
}

export function errMsg(e: unknown, fallback = '操作失败'): string {
  return e instanceof Error ? e.message : fallback;
}

/** 导入模板下载：模板接口无权限码（登录即可），与旧 downloadTemplate 一致直接开新窗口。 */
export function downloadTemplate(path: string): void {
  window.open(`/api/v1${path}`, '_blank');
}

/** 带 Bearer 的二进制下载（审计导出/高级设置导出等，与旧 sysExportAudit/advExport 一致）。 */
export async function blobDownload(path: string, fallbackName: string): Promise<void> {
  const token = sessionStorage.getItem(TOKEN_KEY);
  const r = await fetch(`/api/v1${path}`, {
    headers: token ? { Authorization: `Bearer ${token}` } : {},
  });
  if (!r.ok) {
    throw new Error(r.status === 403 ? '没有导出权限' : `HTTP ${r.status}`);
  }
  const blob = await r.blob();
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  const cd = r.headers.get('Content-Disposition') ?? '';
  const m = /filename\*?=(?:UTF-8'')?"?([^";]+)"?/i.exec(cd);
  a.download = m ? decodeURIComponent(m[1]) : fallbackName;
  document.body.appendChild(a);
  a.click();
  setTimeout(() => {
    URL.revokeObjectURL(url);
    a.remove();
  }, 1000);
}

/** 浏览器本地 JSON 导出（自检报告/安全检测报告，与旧 stExport/secExport 一致）。 */
export function downloadJson(data: unknown, filename: string): void {
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' }));
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  setTimeout(() => {
    URL.revokeObjectURL(a.href);
    a.remove();
  }, 1000);
}
