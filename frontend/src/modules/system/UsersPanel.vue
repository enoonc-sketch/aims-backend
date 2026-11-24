<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import { errMsg } from '@/modules/shared/format';
import type { SysUser } from './types';

/**
 * 用户管理面板（阶段 D 第五期，对应旧 sys「Users」页签，js/21-system-admin.js）。
 * GET /system/users?limit=200（超管接口），列 ID/用户名/邮箱/状态/超级管理员；
 * 启用/停用 PATCH {is_active}，删除 DELETE（不能删自己，后端同样拦截）。
 * 与「账号与设置」页签的账号表是同一批接口的两个视图（旧界面亦然）。
 */

const auth = useAuthStore();
const isSuper = computed(() => Boolean(auth.user?.is_superuser));
const users = ref<SysUser[]>([]);
const loading = ref(true);
const error = ref('');

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const rows = (await http.get('/system/users', { params: { limit: 200 } })) as SysUser[];
    users.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = errMsg(e, '用户加载失败');
  } finally {
    loading.value = false;
  }
}

async function toggle(u: SysUser): Promise<void> {
  if (!window.confirm(u.is_active ? '停用该用户？停用后无法登录。' : '启用该用户？')) return;
  try {
    await http.patch(`/system/users/${u.id}`, { is_active: !u.is_active });
    await load();
  } catch (e) {
    window.alert(`操作失败：${errMsg(e)}`);
  }
}

async function remove(u: SysUser): Promise<void> {
  if (!window.confirm(`删除账号“${u.username}”？删除后无法恢复。`)) return;
  try {
    await http.delete(`/system/users/${u.id}`);
    await load();
  } catch (e) {
    window.alert(`删除失败：${errMsg(e)}`);
    await load();
  }
}

onMounted(() => {
  if (isSuper.value) void load();
  else loading.value = false;
});
</script>

<template>
  <div>
    <h3>用户管理</h3>
    <p v-if="!isSuper" class="muted">用户列表仅超级管理员可查看（后端 /system/users 为超管接口）。</p>
    <template v-else>
      <p v-if="loading" class="muted">加载中…</p>
      <p v-else-if="error" class="form-error">{{ error }}</p>
      <table v-else class="table">
        <thead><tr><th>ID</th><th>用户名</th><th>邮箱</th><th>状态</th><th>超级管理员</th><th>操作</th></tr></thead>
        <tbody>
          <tr v-for="u in users" :key="u.id">
            <td>{{ u.id }}</td>
            <td>{{ u.username }}</td>
            <td>{{ u.email || '-' }}</td>
            <td><span class="tag" :class="u.is_active ? 'tag-g' : 'tag-o'">{{ u.is_active ? '启用' : '停用' }}</span></td>
            <td>{{ u.is_superuser ? '是' : '否' }}</td>
            <td class="row-actions">
              <button class="btn btn-small" @click="toggle(u)">{{ u.is_active ? '停用' : '启用' }}</button>
              <button v-if="u.id !== auth.user?.id" class="btn btn-small btn-danger" @click="remove(u)">删除</button>
            </td>
          </tr>
          <tr v-if="users.length === 0"><td colspan="6" class="muted">无用户</td></tr>
        </tbody>
      </table>
    </template>
  </div>
</template>
