<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { errMsg } from '@/modules/shared/format';
import type { PermissionDef, RolePermissions, SysUser } from './types';

/**
 * 角色面板（阶段 D 第五期，对应旧 sys「Roles」页签）。
 * - 实时权限矩阵：行是权限（页面访问 + 接口权限两组）、列是角色，✓/– 取自
 *   GET /system/role-permissions + /system/permissions（均超管接口；非超管
 *   旧页面同样拉不到，这里直接提示）。
 * - 新建角色（超管）：POST /system/roles，code 只允许小写字母/数字/下划线，
 *   新角色初始无权限；删除角色（admin 不可删、在用不可删，后端拦截）。
 * - 重置他人密码（超管）：PATCH /system/users/{id} {password}，目标用户所有
 *   会话失效、下次登录必须改密。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));

const rolePerms = ref<RolePermissions[]>([]);
const permDefs = ref<PermissionDef[]>([]);
const error = ref('');
const loading = ref(true);

const pagePerms = computed(() => permDefs.value.filter((p) => p.module === 'page'));
const apiPerms = computed(() => permDefs.value.filter((p) => p.module !== 'page'));

function has(role: RolePermissions, code: string): boolean {
  return role.permissions?.includes(code) ?? false;
}

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const [rp, pd] = await Promise.all([
      http.get('/system/role-permissions') as Promise<RolePermissions[]>,
      http.get('/system/permissions') as Promise<PermissionDef[]>,
    ]);
    rolePerms.value = Array.isArray(rp) ? rp : [];
    permDefs.value = Array.isArray(pd) ? pd : [];
  } catch (e) {
    error.value = errMsg(e, '角色权限加载失败');
  } finally {
    loading.value = false;
  }
}

// ---------- 新建 / 删除角色 ----------
const roleForm = ref({ code: '', name: '', description: '' });
const roleMsg = ref('');

async function createRole(): Promise<void> {
  roleMsg.value = '';
  const code = roleForm.value.code.trim().toLowerCase();
  const name = roleForm.value.name.trim();
  if (!code || !name) {
    roleMsg.value = '请填写角色代号和名称。';
    return;
  }
  if (!/^[a-z0-9_]+$/.test(code)) {
    roleMsg.value = '角色代号只允许小写字母、数字、下划线。';
    return;
  }
  try {
    await http.post('/system/roles', { code, name, description: roleForm.value.description.trim() || null });
    roleMsg.value = `角色已创建：${code}`;
    roleForm.value = { code: '', name: '', description: '' };
    await load();
  } catch (e) {
    const info = (e as Error & { httpInfo?: { status: number } }).httpInfo;
    roleMsg.value =
      info?.status === 409 ? '该角色代号已存在。' : info?.status === 422 ? '角色代号或名称不符合要求。' : `创建失败：${errMsg(e)}`;
  }
}

async function deleteRole(r: RolePermissions): Promise<void> {
  if (!window.confirm(`删除角色“${r.code}”？正在使用的角色删不掉，请先把用这个角色的账号移走。`)) return;
  try {
    await http.delete(`/system/roles/${r.id}`);
    await load();
  } catch (e) {
    window.alert(`删除失败：${errMsg(e)}`);
  }
}

// ---------- 重置他人密码 ----------
const rpUsers = ref<SysUser[]>([]);
const rpUserId = ref('');
const rpNew = ref('');
const rpConfirm = ref('');
const rpMsg = ref('');

async function loadRpUsers(): Promise<void> {
  try {
    const rows = (await http.get('/system/users', { params: { limit: 200 } })) as SysUser[];
    rpUsers.value = (Array.isArray(rows) ? rows : []).filter((u) => u.id !== auth.user?.id);
    if (!rpUserId.value && rpUsers.value.length) rpUserId.value = String(rpUsers.value[0].id);
  } catch (e) {
    rpMsg.value = `加载失败：${errMsg(e)}`;
  }
}

async function resetPassword(): Promise<void> {
  rpMsg.value = '';
  const target = rpUsers.value.find((u) => String(u.id) === rpUserId.value);
  if (!target) {
    rpMsg.value = '请选择用户。';
    return;
  }
  if (!rpNew.value || !rpConfirm.value) {
    rpMsg.value = '请输入新密码。';
    return;
  }
  if (rpNew.value !== rpConfirm.value) {
    rpMsg.value = '两次输入的新密码不一致。';
    return;
  }
  if (rpNew.value.length < 12) {
    rpMsg.value = '新密码至少 12 个字符。';
    return;
  }
  if (!window.confirm(`确认重置用户“${target.username}”的密码？该用户会被退出所有登录。`)) return;
  try {
    await http.patch(`/system/users/${target.id}`, { password: rpNew.value });
    rpNew.value = '';
    rpConfirm.value = '';
    rpMsg.value = `已重置 ${target.username} 的密码。该用户下次登录时必须先修改密码。`;
  } catch (e) {
    const info = (e as Error & { httpInfo?: { status: number } }).httpInfo;
    rpMsg.value = info?.status === 403 ? '没有权限（仅超级管理员）。' : errMsg(e, '重置失败');
  }
}

onMounted(async () => {
  if (!isSuper.value) {
    loading.value = false;
    return;
  }
  await Promise.all([load(), loadRpUsers()]);
});
</script>

<template>
  <div>
    <h3>角色权限</h3>
    <p v-if="!isSuper" class="muted">角色权限矩阵仅超级管理员可查看（后端 /system/role-permissions 与 /system/permissions 为超管接口）。</p>
    <template v-else>
      <p v-if="loading" class="muted">加载中…</p>
      <p v-else-if="error" class="form-error">{{ error }}</p>
      <template v-else>
        <div v-for="group in [
          { title: '页面访问', items: pagePerms },
          { title: '接口权限', items: apiPerms },
        ]" :key="group.title" style="margin-bottom: 16px">
          <div style="font-weight: 600; margin-bottom: 6px">{{ group.title }}</div>
          <table class="table">
            <thead>
              <tr>
                <th>权限</th>
                <th v-for="r in rolePerms" :key="r.id" style="text-align: center">{{ r.name }}</th>
              </tr>
            </thead>
            <tbody>
              <tr v-for="p in group.items" :key="p.code">
                <td>{{ p.module === 'page' ? p.code.replace(/^page\./, '') : p.name }}</td>
                <td v-for="r in rolePerms" :key="r.id" style="text-align: center">{{ has(r, p.code) ? '✓' : '-' }}</td>
              </tr>
            </tbody>
          </table>
        </div>
        <div class="toolbar">
          <button
            v-for="r in rolePerms.filter((x) => x.code !== 'admin')"
            :key="r.id"
            class="btn btn-small"
            @click="deleteRole(r)"
          >删除角色：{{ r.name }}</button>
        </div>

        <div class="panel" style="max-width: 420px">
          <h3>新建角色</h3>
          <p class="muted">新建的角色初始没有任何权限，建完后去「账号与设置」页签的权限设置里勾选。角色代号只允许小写字母、数字、下划线。</p>
          <div class="form-grid">
            <label>角色代号<input v-model="roleForm.code" class="input" placeholder="例如：auditor" /></label>
            <label>角色名称<input v-model="roleForm.name" class="input" placeholder="例如：审计员" /></label>
            <label>说明（可选）<input v-model="roleForm.description" class="input" /></label>
          </div>
          <div class="panel-actions"><button class="btn btn-primary" @click="createRole">新建角色</button></div>
          <p v-if="roleMsg" class="muted">{{ roleMsg }}</p>
        </div>

        <div class="panel" style="max-width: 420px">
          <h3>重置用户密码</h3>
          <p class="muted">仅超级管理员。给另一个账号设置新密码并让其在所有设备退出登录。改自己的密码请用「修改密码」页签。</p>
          <div class="form-grid">
            <label>用户
              <select v-model="rpUserId" class="input">
                <option v-for="u in rpUsers" :key="u.id" :value="String(u.id)">
                  {{ u.username }}{{ u.is_active ? '' : '（停用）' }}
                </option>
                <option v-if="rpUsers.length === 0" value="">（无其他用户）</option>
              </select>
            </label>
            <label>新密码<input v-model="rpNew" class="input" type="password" autocomplete="new-password" /></label>
            <label>确认新密码<input v-model="rpConfirm" class="input" type="password" autocomplete="new-password" @keydown.enter="resetPassword" /></label>
          </div>
          <div class="panel-actions"><button class="btn btn-primary" @click="resetPassword">重置密码</button></div>
          <p v-if="rpMsg" class="muted">{{ rpMsg }}</p>
        </div>
      </template>
    </template>
  </div>
</template>
