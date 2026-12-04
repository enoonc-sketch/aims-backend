import type { RouteRecordRaw } from 'vue-router'
import { pages } from './pages'
export { pages }
export type { PageMeta } from './pages'

const Placeholder = () => import('@/views/PlaceholderView.vue')
// 已迁移的页面；未列出的仍用占位页
const views: Record<string, () => Promise<unknown>> = {
  dashboard: () => import('@/views/dashboard/DashboardView.vue'),
  devices: () => import('@/views/devices/DevicesView.vue'),
  calibration: () => import('@/views/calibration/CalibrationView.vue'),
  comm: () => import('@/views/comm/CommView.vue'),
  assets: () => import('@/views/assets/AssetsView.vue'),
  alarms: () => import('@/views/alarms/AlarmsView.vue'),
  data: () => import('@/views/data/DataView.vue'),
  ai: () => import('@/views/ai/AiView.vue'),
  knowledge: () => import('@/views/knowledge/KnowledgeView.vue'),
  maintenance: () => import('@/views/maintenance/MaintenanceView.vue'),
  lab: () => import('@/views/lab/LabView.vue'),
  analysis: () => import('@/views/analysis/AnalysisView.vue'),
  templates: () => import('@/views/templates/TemplatesView.vue'),
  external: () => import('@/views/external/ExternalView.vue'),
  system: () => import('@/views/system/SystemView.vue'),
}

// 第 4 步：15 个页面全部迁移完成

export const routes: RouteRecordRaw[] = [
  { path: '/connect', name: 'connect', component: () => import('@/views/ConnectView.vue'), meta: { public: true } },
  { path: '/login', name: 'login', component: () => import('@/views/LoginView.vue'), meta: { public: true } },
  { path: '/change-password', name: 'change-password', component: () => import('@/views/ChangePasswordView.vue') },
  {
    path: '/',
    component: () => import('@/layouts/MainLayout.vue'),
    redirect: '/dashboard',
    children: pages.map(p => ({ path: p.path, name: p.key, component: (views[p.key] ?? Placeholder) as any, meta: { ...p } })),
  },
  { path: '/:pathMatch(.*)*', redirect: '/dashboard' },
]
