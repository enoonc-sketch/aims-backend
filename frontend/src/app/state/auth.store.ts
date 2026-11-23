import { computed, ref } from 'vue';
import { defineStore } from 'pinia';
import { http, TOKEN_KEY, REFRESH_KEY } from '@/services/http';

/** /api/v1/auth/me 返回的用户信息（与后端 UserOut 对齐）。 */
export interface UserProfile {
  id: number;
  username: string;
  full_name?: string | null;
  email?: string | null;
  is_active: boolean;
  is_superuser: boolean;
  must_change_password: boolean;
  roles: string[];
  /** 允许打开的页面 id；null = 不限制（超管或无角色老账号） */
  pages: string[] | null;
  /** 给人看的权限说明，如「超级管理员（全部权限）」 */
  permission?: string | null;
  /** 全部权限码；超管为 ["*"] */
  permissions: string[];
}

interface TokenResponse {
  access_token: string;
  token_type: string;
  expires_in: number;
  refresh_token?: string | null;
  refresh_expires_in?: number | null;
  must_change_password: boolean;
}

export const useAuthStore = defineStore('auth', () => {
  const token = ref<string | null>(sessionStorage.getItem(TOKEN_KEY));
  const user = ref<UserProfile | null>(null);
  const meLoaded = ref(false);

  const isAuthenticated = computed(() => Boolean(token.value));

  /** 权限码校验：支持 *（全部）与 domain.*（域通配），与后端 deps.has_permission 口径一致。 */
  function hasPermission(requiredCode: string): boolean {
    if (!user.value) return false;
    if (user.value.is_superuser) return true;
    const perms = user.value.permissions ?? [];
    if (perms.includes('*') || perms.includes(requiredCode)) return true;
    const domain = requiredCode.split('.')[0];
    return perms.includes(`${domain}.*`);
  }

  /** 页面是否可打开：pages 为 null 表示不限制；sys 页（改密/退出）永远可达。 */
  function canOpenPage(pageId: string): boolean {
    if (pageId === 'sys') return true;
    if (!user.value) return false;
    if (user.value.pages === null) return true;
    return user.value.pages.includes(pageId);
  }

  function setTokens(tokens: TokenResponse): void {
    token.value = tokens.access_token;
    sessionStorage.setItem(TOKEN_KEY, tokens.access_token);
    if (tokens.refresh_token) {
      sessionStorage.setItem(REFRESH_KEY, tokens.refresh_token);
    }
  }

  function clearSession(): void {
    token.value = null;
    user.value = null;
    meLoaded.value = false;
    sessionStorage.removeItem(TOKEN_KEY);
    sessionStorage.removeItem(REFRESH_KEY);
  }

  async function login(username: string, password: string): Promise<TokenResponse> {
    const tokens = (await http.post('/auth/login', { username, password })) as TokenResponse;
    setTokens(tokens);
    await fetchMe();
    return tokens;
  }

  async function fetchMe(): Promise<UserProfile> {
    const me = (await http.get('/auth/me')) as UserProfile;
    // 老后端（无 permissions 字段）兜底：用 pages 拼 page.* 权限码，保证菜单过滤仍可用
    if (!Array.isArray(me.permissions)) {
      me.permissions = me.is_superuser ? ['*'] : (me.pages ?? []).map((p) => `page.${p}`);
    }
    user.value = me;
    meLoaded.value = true;
    return me;
  }

  async function changePassword(currentPassword: string, newPassword: string): Promise<void> {
    const tokens = (await http.post('/auth/change-password', {
      current_password: currentPassword,
      new_password: newPassword,
    })) as TokenResponse;
    setTokens(tokens);
    await fetchMe();
  }

  async function logout(): Promise<void> {
    try {
      await http.post('/auth/logout', { refresh_token: sessionStorage.getItem(REFRESH_KEY) });
    } catch {
      // 登出接口失败也要清本地会话
    }
    clearSession();
  }

  return {
    token,
    user,
    meLoaded,
    isAuthenticated,
    hasPermission,
    canOpenPage,
    login,
    fetchMe,
    changePassword,
    logout,
    clearSession,
  };
});
