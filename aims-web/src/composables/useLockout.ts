import { ref, onBeforeUnmount } from 'vue'

/** 429 锁定倒计时（对应旧版 aimsStartLockout / aimsPwStartLockout） */
export function useLockout() {
  const remaining = ref(0)
  let timer: ReturnType<typeof setInterval> | null = null
  function start(seconds: number) {
    stop()
    remaining.value = Math.max(1, Math.round(seconds))
    timer = setInterval(() => {
      remaining.value -= 1
      if (remaining.value <= 0) stop()
    }, 1000)
  }
  function stop() {
    if (timer) clearInterval(timer)
    timer = null
    remaining.value = 0
  }
  onBeforeUnmount(stop)
  return { remaining, start, stop }
}
