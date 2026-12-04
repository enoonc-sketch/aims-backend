import { watchEffect, type Directive, type WatchStopHandle } from 'vue'
import { useAuthStore } from '@/stores/auth'

/**
 * 按权限显示元素，替代旧版散落的 aimsCan*：
 *   <el-button v-can="'ack'">确认</el-button>
 *   <el-button v-can="['maintainer','admin']">…</el-button>
 * 用 watchEffect 跟踪登录用户：角色晚到（刷新令牌、/auth/me 后返回）时按钮也会自动出现/消失。
 */
type CanValue = 'ack' | 'resolve' | 'calibrate' | 'ruleWrite' | 'deleteData' | string[]

function check(v: CanValue): boolean {
  const auth = useAuthStore()
  if (Array.isArray(v)) return v.some(r => auth.hasRole(r))
  const fn = (auth.can as Record<string, () => boolean>)[v]
  return fn ? fn() : false
}

const stops = new WeakMap<HTMLElement, WatchStopHandle>()
let current = new WeakMap<HTMLElement, CanValue>()

export const vCan: Directive<HTMLElement, CanValue> = {
  mounted(el, b) {
    current.set(el, b.value)
    stops.set(el, watchEffect(() => { el.style.display = check(current.get(el)!) ? '' : 'none' }))
  },
  updated(el, b) {
    current.set(el, b.value)
    el.style.display = check(b.value) ? '' : 'none'
  },
  unmounted(el) {
    stops.get(el)?.()
    stops.delete(el)
    current.delete(el)
  },
}
export function _resetForTest() { current = new WeakMap() }
