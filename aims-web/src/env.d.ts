/// <reference types="vite/client" />
declare module '*.vue' {
  import type { DefineComponent } from 'vue'
  const c: DefineComponent<object, object, unknown>
  export default c
}

interface ImportMetaEnv {
  readonly VITE_APP_VERSION?: string
}
interface ImportMeta {
  readonly env: ImportMetaEnv
}

declare module 'element-plus/es/locale/lang/zh-cn' {
  const l: import('element-plus').Language
  export default l
}
declare module 'element-plus/es/locale/lang/en' {
  const l: import('element-plus').Language
  export default l
}
