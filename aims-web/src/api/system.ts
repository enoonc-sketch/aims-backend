import { http, request } from './http'
import { qs } from './devices'
import type { AdvSnapshot, AuditLog, NetSnapshot, Permission, Role, RolePerms, SecResult, User } from './types3'

export const sysApi = {
  users: () => http.get<User[]>('/system/users'),
  createUser: (d: { username: string; password: string; full_name?: string | null; email?: string | null; is_superuser?: boolean; roles: string[] }) => http.post<User>('/system/users', d),
  updateUser: (id: number, d: Partial<{ full_name: string | null; email: string | null; is_active: boolean; password: string }>) => http.patch<User>(`/system/users/${id}`, d),
  setRoles: (id: number, roles: string[]) => http.put<User>(`/system/users/${id}/roles`, { roles }),
  removeUser: (id: number) => http.del(`/system/users/${id}`),
  roles: () => http.get<Role[]>('/system/roles'),
  createRole: (d: { code: string; name: string; description?: string | null }) => http.post<Role>('/system/roles', d),
  removeRole: (id: number) => http.del(`/system/roles/${id}`),
  permissions: () => http.get<Permission[]>('/system/permissions'),
  rolePerms: () => http.get<RolePerms[]>('/system/role-permissions'),
  setRolePerms: (id: number, permissions: string[]) => http.put<RolePerms>(`/system/roles/${id}/permissions`, { permissions }),
  advanced: () => http.get<AdvSnapshot>('/system/advanced'),
  saveAdvanced: (values: Record<string, unknown>) => http.put<Record<string, any>>('/system/advanced', { values }),
  resetAdvanced: (keys: string[]) => http.post<Record<string, any>>('/system/advanced/reset', { keys }),
  exportAdvanced: () => http.get<Record<string, any>>('/system/advanced/export'),
  importAdvanced: (payload: Record<string, unknown>, dry_run: boolean) => http.post<Record<string, any>>('/system/advanced/import' + qs({ dry_run }), payload),
  retentionPreview: (overrides?: Record<string, number>) => http.post<{ items: Record<string, any>[] }>('/system/advanced/retention/preview', overrides ?? {}),
  retentionRun: () => http.post<{ deleted: Record<string, number>; total: number }>('/system/advanced/retention/run' + qs({ confirm: true }), undefined, { timeout: 600000 }),
  network: () => http.get<NetSnapshot>('/system/network'),
  saveNetwork: (values: Record<string, string>, confirm_lan: boolean) => http.put<Record<string, any>>('/system/network', { values, confirm_lan }),
  networkTest: (target?: string) => http.post<Record<string, any>>('/system/network/test', target ? { target } : {}, { timeout: 60000 }),
  dns: (names: string[]) => http.post<{ results: Record<string, any>[] }>('/system/network/dns', { names }, { timeout: 30000 }),
  checkGateways: () => http.post<Record<string, any>>('/system/network/gateways', undefined, { timeout: 120000 }),
  securityCheck: () => http.post<SecResult>('/system/security-check', undefined, { timeout: 60000 }),
  auditLogs: (q: { skip?: number; limit?: number; action?: string; user_id?: number } = {}) => http.get<AuditLog[]>('/system/audit-logs' + qs(q)),
  auditExport: (q: { start?: string; end?: string; action?: string; limit?: number }) => request<Response>('/system/audit/export' + qs({ format: 'csv', ...q }), { raw: true, timeout: 120000 }),
  components: () => http.get<Record<string, any>>('/system/components'),
}
