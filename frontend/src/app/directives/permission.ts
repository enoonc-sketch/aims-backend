import type { Directive } from 'vue';
import { useAuthStore } from '@/app/state/auth.store';

/**
 * v-permission 指令：无权限时把元素从 DOM 移除（仅作交互体验优化，
 * 安全底线在后端 require_permission）。
 *
 * 用法：<button v-permission="'device.write'">新增设备</button>
 *       <button v-permission="['device.write', 'device.read']">…</button>（任一满足即显示）
 */
export const vPermission: Directive<HTMLElement, string | string[]> = {
  mounted(el, binding) {
    const auth = useAuthStore();
    const codes = Array.isArray(binding.value) ? binding.value : [binding.value];
    const ok = codes.some((code) => code && auth.hasPermission(code));
    if (!ok) {
      el.parentNode?.removeChild(el);
    }
  },
};
