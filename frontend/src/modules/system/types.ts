/** 系统模块共享类型（阶段 D 第五期，与后端 schemas/auth.py 对齐）。 */

export interface SysUser {
  id: number;
  username: string;
  full_name?: string | null;
  email?: string | null;
  is_active: boolean;
  is_superuser: boolean;
  roles: string[];
}

export interface SysRole {
  id: number;
  code: string;
  name: string;
  description?: string | null;
}

export interface RolePermissions extends SysRole {
  permissions: string[];
}

export interface PermissionDef {
  code: string;
  name: string;
  module?: string | null;
}
