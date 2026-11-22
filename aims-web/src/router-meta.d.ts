// 路由 meta 的类型（单独成模块文件，避免把 env.d.ts 变成模块而丢掉全局声明）
import 'vue-router'

declare module 'vue-router' {
  interface RouteMeta {
    key?: string
    legacy?: string
    roles?: string[]
    public?: boolean
  }
}
export {}
