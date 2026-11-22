// 页面清单：菜单、路由、页面权限（legacy = 后端 access.PAGE_IDS / 旧版 page-xxx）共用
export interface PageMeta {
  key: string          // 菜单 i18n key，同时对应旧版 page-xxx
  legacy: string       // 旧版 page id，用于深链接兼容
  roles?: string[]     // 需要的角色（任一即可）；超级管理员总能访问
  icon?: string
}

export const pages: (PageMeta & { path: string })[] = [
  { path: 'dashboard', key: 'dashboard', legacy: 'dash' },
  { path: 'devices', key: 'devices', legacy: 'dev' },
  { path: 'comm', key: 'comm', legacy: 'comm' },
  { path: 'alarms', key: 'alarms', legacy: 'alarm' },
  { path: 'data', key: 'data', legacy: 'data' },
  { path: 'analysis', key: 'analysis', legacy: 'danal' },
  { path: 'ai', key: 'ai', legacy: 'ai' },
  { path: 'knowledge', key: 'knowledge', legacy: 'know' },
  { path: 'maintenance', key: 'maintenance', legacy: 'maint' },
  { path: 'assets', key: 'assets', legacy: 'asset' },
  { path: 'lab', key: 'lab', legacy: 'lab' },
  { path: 'calibration', key: 'calibration', legacy: 'calib' },
  { path: 'templates', key: 'templates', legacy: 'tpl' },
  { path: 'external', key: 'external', legacy: 'ext', roles: ['admin'] },
  { path: 'system', key: 'system', legacy: 'sys' },
]
