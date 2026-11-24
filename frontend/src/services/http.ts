import axios, { type AxiosError } from 'axios';

/**
 * 统一 HTTP 客户端（阶段 D 第一期）。
 *
 * 后端 403 的 detail 有两种形态（见 app/api/deps.py 与各路由）：
 *   1. 字符串：如 "Permission required: device.write"、"password_change_required"、
 *      "Superuser required"；
 *   2. 对象：如 { code: "PERMISSION_DENIED", message: "...", required_permission: "..." }。
 * 这里统一解析成可读文案，并通过 window 事件 `aims:http-error` 广播给布局层提示；
 * 调用方拿到的仍是 rejected Promise（Error.message 为解析后的文案）。
 */

export const TOKEN_KEY = 'aims_token';
export const REFRESH_KEY = 'aims_refresh_token';

export interface HttpErrorInfo {
  status: number;
  message: string;
  requiredPermission?: string;
  code?: string;
  /** 422 批量校验的逐项错误（如高级设置 detail.errors：{key: 原因}），阶段 D 第五期补 */
  errors?: Record<string, string>;
}

export function parseErrorDetail(error: AxiosError): HttpErrorInfo {
  const status = error.response?.status ?? 0;
  const data = error.response?.data as { detail?: unknown } | undefined;
  const detail = data?.detail;

  if (typeof detail === 'string') {
    // 形如 "Permission required: device.write"
    const m = detail.match(/Permission required:\s*([\w.*-]+)/);
    if (m) {
      return { status, message: `权限不足，需要权限：${m[1]}`, requiredPermission: m[1], code: 'PERMISSION_DENIED' };
    }
    if (detail === 'password_change_required') {
      return { status, message: '当前账号仍在使用默认口令，请先修改密码', code: 'PASSWORD_CHANGE_REQUIRED' };
    }
    if (detail === 'Superuser required') {
      return { status, message: '该操作仅限超级管理员', code: 'SUPERUSER_REQUIRED' };
    }
    return { status, message: detail };
  }

  if (detail && typeof detail === 'object' && !Array.isArray(detail)) {
    const d = detail as {
      code?: string;
      message?: string;
      required_permission?: string;
      errors?: Record<string, string>;
    };
    return {
      status,
      message: d.message ?? (d.required_permission ? `权限不足，需要权限：${d.required_permission}` : '请求被拒绝'),
      requiredPermission: d.required_permission,
      code: d.code,
      errors: d.errors,
    };
  }

  if (Array.isArray(detail)) {
    // FastAPI 422 校验错误数组
    const first = detail[0] as { msg?: string } | undefined;
    return { status, message: first?.msg ?? '参数校验失败' };
  }

  return { status, message: error.message || '网络请求失败' };
}

function notify(info: HttpErrorInfo): void {
  window.dispatchEvent(new CustomEvent<HttpErrorInfo>('aims:http-error', { detail: info }));
}

export const http = axios.create({
  baseURL: '/api/v1',
  timeout: 20000,
});

http.interceptors.request.use((config) => {
  const token = sessionStorage.getItem(TOKEN_KEY);
  if (token) {
    config.headers.Authorization = `Bearer ${token}`;
  }
  return config;
});

http.interceptors.response.use(
  (response) => response.data,
  (error: AxiosError) => {
    const info = parseErrorDetail(error);
    const url = error.config?.url ?? '';

    if (info.status === 401 && !url.includes('/auth/login')) {
      // 会话失效：清掉本地令牌并回到登录页（登录接口自身的 401 是口令错误，不跳转）
      sessionStorage.removeItem(TOKEN_KEY);
      sessionStorage.removeItem(REFRESH_KEY);
      if (!window.location.pathname.endsWith('/login')) {
        window.location.assign(`${import.meta.env.BASE_URL}login`);
      }
    } else if (info.status === 403) {
      notify(info);
    }
    const wrapped = new Error(info.message) as Error & { httpInfo?: HttpErrorInfo };
    wrapped.httpInfo = info;
    return Promise.reject(wrapped);
  },
);
