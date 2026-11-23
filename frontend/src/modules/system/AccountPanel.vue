<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { errMsg } from '@/modules/shared/format';
import type { PermissionDef, RolePermissions, SysRole, SysUser } from './types';

/**
 * 账号与设置面板（阶段 D 第五期，对应旧 sys「Settings」页签）。
 * - 界面设置：API 端点 + 自动刷新间隔存后端 /system/settings（ui.api_endpoint /
 *   ui.refresh_interval，PUT 仅超管），localStorage 只做离线兜底；保存失败且
 *   连不上后端时只写本机并如实告知，403 不写本机（与旧 saveSettings 一致）。
 * - 我的资料：PATCH /auth/me 改姓名/邮箱（本人）。
 * - 账号管理（仅超管）：新建账号（POST /system/users）、账号表（角色下拉
 *   PUT /users/{id}/roles、设置密码 PATCH {password}、启用/停用 PATCH
 *   {is_active}、删除 DELETE，不能删自己）。
 * - 权限设置（仅超管）：选角色勾选权限（页面访问/接口权限两组），
 *   PUT /system/roles/{id}/permissions；admin 角色恒全权限不可改。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));

// ---------- 界面设置 ----------
const apiEndpoint = ref('');
const refreshInterval = ref('60');
const settingsMsg = ref('');
const settingsKind = ref<'normal' | 'warning' | 'critical'>('normal');

function showSettings(kind: typeof settingsKind.value, text: string): void {
  settingsKind.value = kind;
  settingsMsg.value = text;
}

async function loadSettings(): Promise<void> {
  try {
    const rows = (await http.get('/system/settings')) as { key: string; value: string }[];
    const map = new Map((rows || []).map((s) => [s.key, s.value]));
    if (map.get('ui.api_endpoint')) {
      apiEndpoint.value = map.get('ui.api_endpoint')!;
      try {
        localStorage.setItem('aims_api_endpoint', apiEndpoint.value);
      } catch { /* ignore */ }
    }
    const iv = map.get('ui.refresh_interval');
    if (iv != null && iv !== '') {
      refreshInterval.value = iv;
      try {
        localStorage.setItem('aims_refresh_interval', iv);
      } catch { /* ignore */ }
    }
  } catch {
    try {
      const ep = localStorage.getItem('aims_api_endpoint');
      if (ep && !apiEndpoint.value) apiEndpoint.value = ep;
      const iv = localStorage.getItem('aims_refresh_interval');
      if (iv && !refreshInterval.value) refreshInterval.value = iv;
    } catch { /* ignore */ }
    showSettings('warning', '后端设置读取失败，已使用本机保存的值。');
  }
}

async function saveSettings(): Promise<void> {
  const endpoint = apiEndpoint.value.trim();
  const n = Number(refreshInterval.value);
  if (!/^\d+$/.test(String(refreshInterval.value).trim()) || n < 5 || n > 3600) {
    showSettings('critical', '自动刷新间隔必须是 5–3600 秒之间的整数。');
    return;
  }
  showSettings('normal', '保存中…');
  const put = (key: string, value: string) =>
    http.put(`/system/settings/${encodeURIComponent(key)}`, { value: String(value) }, { timeout: 15000 });
  try {
    await Promise.all([put('ui.api_endpoint', endpoint), put('ui.refresh_interval', String(n))]);
    try {
      localStorage.setItem('aims_api_endpoint', endpoint);
      localStorage.setItem('aims_refresh_interval', String(n));
    } catch { /* ignore */ }
    showSettings('normal', `已保存：API 端点 ${endpoint || '（默认 /api/v1）'}，刷新间隔 ${n} 秒。`);
  } catch (e) {
    const info = (e as Error & { httpInfo?: { status: number } }).httpInfo;
    if (info?.status === 403) {
      showSettings('critical', '只有超级管理员能保存系统设置。');
      return;
    }
    if (info?.status) {
      showSettings('critical', '保存失败。');
      return;
    }
    try {
      localStorage.setItem('aims_api_endpoint', endpoint);
      localStorage.setItem('aims_refresh_interval', String(n));
    } catch { /* ignore */ }
    showSettings('warning', '连不上后端，已只保存到本机。');
  }
}

// ---------- 我的资料 ----------
const myFull = ref('');
const myEmail = ref('');
const profileMsg = ref('');

async function saveProfile(): Promise<void> {
  profileMsg.value = '';
  try {
    await http.patch('/auth/me', {
      full_name: myFull.value.trim() || null,
      email: myEmail.value.trim() || null,
    });
    await auth.fetchMe();
    profileMsg.value = '资料已保存。';
  } catch (e) {
    profileMsg.value = `保存失败：${errMsg(e)}`;
  }
}

// ---------- 账号管理 ----------
const users = ref<SysUser[]>([]);
const roles = ref<SysRole[]>([]);
const acctError = ref('');
const newUser = ref({ username: '', password: '', full_name: '', role: 'engineer', is_superuser: false });
const acctMsg = ref('');

async function loadAccounts(): Promise<void> {
  acctError.value = '';
  try {
    const [u, r] = await Promise.all([
      http.get('/system/users', { params: { limit: 200 } }) as Promise<SysUser[]>,
      http.get('/system/roles') as Promise<SysRole[]>,
    ]);
    users.value = Array.isArray(u) ? u : [];
    roles.value = Array.isArray(r) ? r : [];
    if (!roles.value.some((x) => x.code === newUser.value.role)) {
      newUser.value.role = roles.value[0]?.code ?? '';
    }
  } catch (e) {
    acctError.value = errMsg(e, '账号加载失败');
  }
}

async function createAccount(): Promise<void> {
  acctMsg.value = '';
  if (!newUser.value.username.trim() || !newUser.value.password) {
    acctMsg.value = '请填写用户名和密码。';
    return;
  }
  try {
    const body: Record<string, unknown> = {
      username: newUser.value.username.trim(),
      password: newUser.value.password,
      is_superuser: newUser.value.is_superuser,
      roles: newUser.value.role && !newUser.value.is_superuser ? [newUser.value.role] : [],
    };
    if (newUser.value.full_name.trim()) body.full_name = newUser.value.full_name.trim();
    await http.post('/system/users', body);
    acctMsg.value = `账号已创建：${newUser.value.username.trim()}`;
    newUser.value = { username: '', password: '', full_name: '', role: newUser.value.role, is_superuser: false };
    await loadAccounts();
  } catch (e) {
    const info = (e as Error & { httpInfo?: { status: number } }).httpInfo;
    acctMsg.value =
      info?.status === 409 ? '该用户名已存在。' : info?.status === 403 ? '没有权限（仅超级管理员）。' : errMsg(e, '创建失败');
  }
}

async function setRole(u: SysUser, code: string): Promise<void> {
  try {
    await http.put(`/system/users/${u.id}/roles`, { roles: code ? [code] : [] });
    await loadAccounts();
  } catch (e) {
    window.alert(`操作失败：${errMsg(e)}`);
    await loadAccounts();
  }
}

async function toggleUser(u: SysUser): Promise<void> {
  if (!window.confirm(u.is_active ? '停用该用户？停用后无法登录。' : '启用该用户？')) return;
  try {
    await http.patch(`/system/users/${u.id}`, { is_active: !u.is_active });
    await loadAccounts();
  } catch (e) {
    window.alert(`操作失败：${errMsg(e)}`);
  }
}

async function resetPw(u: SysUser): Promise<void> {
  const pw = window.prompt(
    '请输入该账号的新密码（至少 12 位，小写/大写/数字/符号至少三类）。该账号会在所有设备上被退出登录，下次登录时必须先改成自己的密码。',
  );
  if (!pw) return;
  try {
    await http.patch(`/system/users/${u.id}`, { password: pw });
    window.alert('密码已更新。该账号下次登录时必须先改成自己的密码。');
  } catch (e) {
    window.alert(errMsg(e, '设置密码失败'));
  }
}

async function deleteUser(u: SysUser): Promise<void> {
  if (!window.confirm(`删除账号“${u.username}”？删除后无法恢复。`)) return;
  try {
    await http.delete(`/system/users/${u.id}`);
    await loadAccounts();
  } catch (e) {
    window.alert(`删除失败：${errMsg(e)}`);
    await loadAccounts();
  }
}

// ---------- 权限设置 ----------
const rolePerms = ref<RolePermissions[]>([]);
const permDefs = ref<PermissionDef[]>([]);
const permRoleId = ref('');
const permChecked = ref<Set<string>>(new Set());
const permMsg = ref('');

const permRole = computed(() => rolePerms.value.find((r) => String(r.id) === permRoleId.value) ?? null);
const isAdminRole = computed(() => permRole.value?.code === 'admin');
const pagePerms = computed(() => permDefs.value.filter((p) => p.module === 'page'));
const apiPerms = computed(() => permDefs.value.filter((p) => p.module !== 'page'));

async function loadPerms(): Promise<void> {
  try {
    const [rp, pd] = await Promise.all([
      http.get('/system/role-permissions') as Promise<RolePermissions[]>,
      http.get('/system/permissions') as Promise<PermissionDef[]>,
    ]);
    rolePerms.value = Array.isArray(rp) ? rp : [];
    permDefs.value = Array.isArray(pd) ? pd : [];
    if (!permRoleId.value && rolePerms.value.length) permRoleId.value = String(rolePerms.value[0].id);
    renderPerms();
  } catch (e) {
    permMsg.value = `权限加载失败：${errMsg(e)}`;
  }
}

function renderPerms(): void {
  const role = permRole.value;
  permChecked.value = new Set(role?.permissions ?? []);
}

async function savePerms(): Promise<void> {
  if (!permRole.value || isAdminRole.value) return;
  try {
    await http.put(`/system/roles/${permRole.value.id}/permissions`, { permissions: [...permChecked.value] });
    permMsg.value = '权限已保存。受影响的用户下次登录后生效。';
    await loadPerms();
  } catch (e) {
    permMsg.value = `保存失败：${errMsg(e)}`;
  }
}

function togglePerm(code: string, checked: boolean): void {
  const next = new Set(permChecked.value);
  if (checked) next.add(code);
  else next.delete(code);
  permChecked.value = next;
}

onMounted(async () => {
  await loadSettings();
  myFull.value = auth.user?.full_name ?? '';
  myEmail.value = auth.user?.email ?? '';
  if (isSuper.value) {
    await Promise.all([loadAccounts(), loadPerms()]);
  }
});
</script>

<template>
  <div>
    <h3>系统设置</h3>
    <div class="form-grid" style="max-width: 560px">
      <label>API 端点<input v-model="apiEndpoint" class="input" placeholder="留空 = /api/v1" /></label>
      <label>自动刷新间隔（秒）<input v-model="refreshInterval" class="input" type="number" min="5" max="3600" /></label>
    </div>
    <div class="panel-actions">
      <button class="btn btn-primary" @click="saveSettings">保存设置</button>
    </div>
    <div v-if="settingsMsg" class="alert-item" :class="`alert-${settingsKind}`" style="margin-top: 10px">{{ settingsMsg }}</div>

    <hr style="margin: 24px 0; border: 0; border-top: 1px solid #eee" />
    <h3>登录账号与密码</h3>
    <div style="font-size: 13px; line-height: 1.9">
      <div>当前登录账号：<strong>{{ auth.user?.username }}</strong></div>
      <div>使用权限：{{ auth.user?.permission || '-' }}</div>
    </div>
    <div class="panel" style="max-width: 420px">
      <h3>我的资料</h3>
      <div class="form-grid">
        <label>姓名（可选）<input v-model="myFull" class="input" /></label>
        <label>Email<input v-model="myEmail" class="input" /></label>
      </div>
      <div class="panel-actions"><button class="btn btn-primary" @click="saveProfile">保存资料</button></div>
      <p v-if="profileMsg" class="muted">{{ profileMsg }}</p>
    </div>

    <p v-if="!isSuper" class="muted" style="margin-top: 16px">只有超级管理员能添加账号和修改权限。</p>
    <template v-else>
      <h3>添加登录账号</h3>
      <div class="form-grid" style="max-width: 640px">
        <label>用户名<input v-model="newUser.username" class="input" /></label>
        <label>密码<input v-model="newUser.password" class="input" type="password" autocomplete="new-password" /></label>
        <label>显示名（可选）<input v-model="newUser.full_name" class="input" /></label>
        <label>角色
          <select v-model="newUser.role" class="input">
            <option value="">（无角色）</option>
            <option v-for="r in roles" :key="r.id" :value="r.code">{{ r.name }}</option>
          </select>
        </label>
      </div>
      <label class="check-label" style="margin-top: 8px">
        <input v-model="newUser.is_superuser" type="checkbox" /> 超级管理员（全部权限）
      </label>
      <div class="panel-actions"><button class="btn btn-primary" @click="createAccount">创建账号</button></div>
      <p v-if="acctMsg" class="muted">{{ acctMsg }}</p>

      <h3>账号列表</h3>
      <p v-if="acctError" class="form-error">{{ acctError }}</p>
      <table class="table">
        <thead><tr><th>ID</th><th>用户名</th><th>角色</th><th>状态</th><th>操作</th></tr></thead>
        <tbody>
          <tr v-for="u in users" :key="u.id">
            <td>{{ u.id }}</td>
            <td>{{ u.username }}<span v-if="u.is_superuser" class="tag tag-g" style="margin-left: 6px">超级管理员</span></td>
            <td>
              <span v-if="u.is_superuser">-</span>
              <select v-else class="input" style="padding: 4px" :value="u.roles[0] ?? ''" @change="setRole(u, ($event.target as HTMLSelectElement).value)">
                <option value="">（无角色）</option>
                <option v-for="r in roles" :key="r.id" :value="r.code">{{ r.name }}</option>
              </select>
            </td>
            <td><span class="tag" :class="u.is_active ? 'tag-g' : 'tag-o'">{{ u.is_active ? '启用' : '停用' }}</span></td>
            <td class="row-actions">
              <button class="btn btn-small" @click="resetPw(u)">设置密码</button>
              <template v-if="u.id !== auth.user?.id">
                <button class="btn btn-small" @click="toggleUser(u)">{{ u.is_active ? '停用' : '启用' }}</button>
                <button class="btn btn-small btn-danger" @click="deleteUser(u)">删除</button>
              </template>
            </td>
          </tr>
          <tr v-if="users.length === 0"><td colspan="5" class="muted">无用户</td></tr>
        </tbody>
      </table>

      <hr style="margin: 24px 0; border: 0; border-top: 1px solid #eee" />
      <h3>权限设置</h3>
      <div class="toolbar">
        <label class="check-label">角色
          <select v-model="permRoleId" class="input" @change="renderPerms">
            <option v-for="r in rolePerms" :key="r.id" :value="String(r.id)">{{ r.name }} ({{ r.code }})</option>
          </select>
        </label>
      </div>
      <div v-if="permRole">
        <div style="margin-bottom: 12px">
          <div style="font-weight: 600; margin-bottom: 6px">页面访问（由界面限制）</div>
          <div class="perm-grid">
            <label v-for="p in pagePerms" :key="p.code" class="check-label">
              <input
                type="checkbox"
                :checked="isAdminRole || permChecked.has(p.code)"
                :disabled="isAdminRole"
                @change="togglePerm(p.code, ($event.target as HTMLInputElement).checked)"
              />
              {{ p.code.replace(/^page\./, '') }}
            </label>
          </div>
        </div>
        <div style="margin-bottom: 12px">
          <div style="font-weight: 600; margin-bottom: 6px">接口权限（由服务端强制）</div>
          <div class="perm-grid">
            <label v-for="p in apiPerms" :key="p.code" class="check-label">
              <input
                type="checkbox"
                :checked="isAdminRole || permChecked.has(p.code)"
                :disabled="isAdminRole"
                @change="togglePerm(p.code, ($event.target as HTMLInputElement).checked)"
              />
              {{ p.name }} <span class="muted">{{ p.code }}</span>
            </label>
          </div>
        </div>
        <p v-if="isAdminRole" class="muted">管理员角色永远拥有全部权限，不可修改。</p>
        <div class="panel-actions">
          <button class="btn btn-primary" :disabled="isAdminRole" @click="savePerms">保存权限</button>
        </div>
        <p v-if="permMsg" class="muted">{{ permMsg }}</p>
      </div>
    </template>
  </div>
</template>
