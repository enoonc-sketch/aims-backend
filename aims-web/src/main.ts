import { createApp } from 'vue'
import { createPinia } from 'pinia'
import ElementPlus from 'element-plus'
import 'element-plus/dist/index.css'
import 'element-plus/theme-chalk/dark/css-vars.css'
import './styles.css'
import App from './App.vue'
import { router, legacyRoute } from './router'
import { i18n } from './i18n'
import { vCan } from './directives/can'
import { vCards } from './directives/cards'
import { useAuthStore } from './stores/auth'

const app = createApp(App)
app.use(createPinia()).use(i18n)
// Element Plus 自带文案（分页“共 x 条”、日期选择器、确认框按钮）跟随界面语言，见 App.vue 的 ElConfigProvider
app.use(ElementPlus)
app.directive('can', vCan)
app.directive('cards', vCards)

// 先恢复会话（读本地令牌 + /auth/me），再挂路由，避免刷新页面时闪到登录页
// 旧版深链接（#dev/ABC、#alarm、#page=dev…）在路由初始化前改写成新地址，登录跳转后也能保留
const legacy = legacyRoute(location.hash)
if (legacy) {
  const qs = legacy.query ? '?' + new URLSearchParams(legacy.query).toString() : ''
  history.replaceState(null, '', location.pathname + location.search + '#' + legacy.path + qs)
}

useAuthStore().bootstrap().finally(() => {
  app.use(router)
  app.mount('#app')
})
