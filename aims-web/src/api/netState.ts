import { reactive } from 'vue'
import { tokens } from './tokens'

/** 后端连通状态（对应旧版 aimsShowNetBanner） */
export const netState = reactive({ offline: false })

// 网络恢复时先清掉横幅，下一次请求会重新判断
if (typeof window !== 'undefined') window.addEventListener('online', () => { netState.offline = false })

/** 横幅上的"恢复默认地址"：清掉本机保存的 API 端点（对应旧版 netBannerReset） */
export function resetEndpoint() {
  tokens.saveEndpoint(null)
  location.reload()
}
