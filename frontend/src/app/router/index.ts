import { createRouter, createWebHistory, type RouteRecordRaw } from 'vue-router';
import { useAuthStore } from '@/app/state/auth.store';

/** 与旧前端 showPage 页面 id 一一对应的菜单/路由定义（阶段 D 第一期）。 */
export interface PageDef {
  id: string;
  title: string;
  path: string;
}

export const PAGES: PageDef[] = [
  { id: 'dash', title: '仪表盘', path: '/dash' },
  { id: 'dev', title: '设备管理', path: '/dev' },
  { id: 'comm', title: '通信管理', path: '/comm' },
  { id: 'alarm', title: '报警管理', path: '/alarm' },
  { id: 'data', title: '数据管理', path: '/data' },
  { id: 'danal', title: '数据分析', path: '/danal' },
  { id: 'ai', title: 'AI 中心', path: '/ai' },
  { id: 'know', title: '知识库', path: '/know' },
  { id: 'tpl', title: '模板下载', path: '/tpl' },
  { id: 'maint', title: '维护管理', path: '/maint' },
  { id: 'asset', title: '资产管理', path: '/asset' },
  { id: 'lab', title: '实验室', path: '/lab' },
  { id: 'ext', title: '云数据', path: '/ext' },
  { id: 'sys', title: '系统设置', path: '/sys' },
];

// 已迁移的真实模块（阶段 D 第一期：dash；第二期：dev、alarm；第三期：comm、data、danal；
// 第四期：ai、know、tpl；第五期：maint、asset、lab、ext、sys——14 个页面全部迁完，
// 占位页 PlaceholderView 已删除；旧第 15 页 calib 并入 maint 页签，见 CalibrationPanel 头注）
const REAL_PAGES: Record<string, () => Promise<unknown>> = {
  dash: () => import('@/modules/dashboard/DashboardView.vue'),
  dev: () => import('@/modules/devices/DevicesView.vue'),
  comm: () => import('@/modules/comm/CommunicationView.vue'),
  alarm: () => import('@/modules/alarms/AlarmsView.vue'),
  data: () => import('@/modules/data/DataView.vue'),
  danal: () => import('@/modules/danal/DataAnalysisView.vue'),
  ai: () => import('@/modules/ai/AiView.vue'),
  know: () => import('@/modules/knowledge/KnowledgeView.vue'),
  tpl: () => import('@/modules/templates/TemplatesView.vue'),
  maint: () => import('@/modules/maint/MaintenanceView.vue'),
  asset: () => import('@/modules/assets/AssetsView.vue'),
  lab: () => import('@/modules/lab/LabView.vue'),
  ext: () => import('@/modules/external/ExternalView.vue'),
  sys: () => import('@/modules/system/SystemView.vue'),
};

const pageRoutes: RouteRecordRaw[] = PAGES.map((p) => ({
  path: p.path,
  name: p.id,
  component: REAL_PAGES[p.id],
  meta: { pageId: p.id, title: p.title },
}));

const routes: RouteRecordRaw[] = [
  { path: '/login', name: 'login', component: () => import('@/modules/auth/LoginView.vue'), meta: { public: true } },
  {
    path: '/change-password',
    name: 'change-password',
    component: () => import('@/modules/auth/ChangePasswordView.vue'),
  },
  {
    path: '/',
    component: () => import('@/layouts/MainLayout.vue'),
    redirect: '/dash',
    children: pageRoutes,
  },
  { path: '/:pathMatch(.*)*', redirect: '/dash' },
];

export const router = createRouter({
  // 构建产物挂在后端 /ui 下，BASE_URL 由 vite base=/ui/ 注入
  history: createWebHistory(import.meta.env.BASE_URL),
  routes,
});

router.beforeEach(async (to) => {
  const auth = useAuthStore();

  if (to.meta.public) {
    return auth.isAuthenticated && auth.meLoaded ? { path: '/dash' } : true;
  }

  if (!auth.isAuthenticated) {
    return { path: '/login', query: { redirect: to.fullPath } };
  }

  // 已有令牌但还没拉过 /auth/me（刷新页面后）：先补拉，失败视为会话失效
  if (!auth.meLoaded) {
    try {
      await auth.fetchMe();
    } catch {
      auth.clearSession();
      return { path: '/login', query: { redirect: to.fullPath } };
    }
  }

  // 默认口令账号必须先改密（与后端 enforce_password_change 口径一致）
  if (auth.user?.must_change_password && to.path !== '/change-password') {
    return { path: '/change-password' };
  }

  // 页面权限：无权打开的页面跳回第一个可达页面
  const pageId = to.meta.pageId as string | undefined;
  if (pageId && !auth.canOpenPage(pageId)) {
    const first = PAGES.find((p) => auth.canOpenPage(p.id));
    return { path: first ? first.path : '/sys' };
  }

  return true;
});
