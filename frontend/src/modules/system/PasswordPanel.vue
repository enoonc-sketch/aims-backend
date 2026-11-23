<script setup lang="ts">
import { ref } from 'vue';
import { useRouter } from 'vue-router';
import { useAuthStore } from '@/app/state/auth.store';
import { errMsg } from '@/modules/shared/format';

/**
 * 修改密码面板（阶段 D 第五期，对应旧 sys「Change Password」+「Login」页签）。
 * Vue 版登录是独立页面（/login），这里展示当前会话（账号/权限）+ 退出登录 +
 * 改密表单（走 auth store 的 changePassword，与 /change-password 页同一接口
 * POST /auth/change-password）。口令策略提示与旧页面一致。
 */

const auth = useAuthStore();
const router = useRouter();

const current = ref('');
const next = ref('');
const confirmPw = ref('');
const msg = ref('');
const msgOk = ref(true);
const busy = ref(false);

async function submit(): Promise<void> {
  msg.value = '';
  if (!current.value || !next.value || !confirmPw.value) {
    msgOk.value = false;
    msg.value = '请填写完整。';
    return;
  }
  if (next.value !== confirmPw.value) {
    msgOk.value = false;
    msg.value = '两次输入的新密码不一致。';
    return;
  }
  if (next.value === current.value) {
    msgOk.value = false;
    msg.value = '新密码不能与当前密码相同。';
    return;
  }
  if (next.value.length < 12) {
    msgOk.value = false;
    msg.value = '新密码至少 12 个字符。';
    return;
  }
  busy.value = true;
  try {
    await auth.changePassword(current.value, next.value);
    current.value = '';
    next.value = '';
    confirmPw.value = '';
    msgOk.value = true;
    msg.value = '密码已修改。';
  } catch (e) {
    msgOk.value = false;
    msg.value = errMsg(e, '修改失败');
  } finally {
    busy.value = false;
  }
}

async function logout(): Promise<void> {
  await auth.logout();
  await router.push('/login');
}
</script>

<template>
  <div>
    <h3>当前会话</h3>
    <p style="font-size: 14px">
      已登录为 <strong>{{ auth.user?.username }}</strong>
      <span class="muted">（{{ auth.user?.permission || '-' }}）</span>
    </p>
    <div class="toolbar">
      <button class="btn" @click="logout">退出登录</button>
    </div>

    <h3>修改密码</h3>
    <p v-if="auth.user?.must_change_password" class="alert-item alert-warning">
      首次使用默认账号登录：必须先修改密码才能使用系统其余功能。
    </p>
    <p class="muted">至少 12 个字符，混合小写/大写/数字/符号中的至少 3 类；不能是常见密码，也不能包含用户名。</p>
    <div class="form-grid" style="max-width: 420px">
      <label>当前密码<input v-model="current" class="input" type="password" autocomplete="current-password" /></label>
      <label>新密码<input v-model="next" class="input" type="password" autocomplete="new-password" /></label>
      <label>确认新密码<input v-model="confirmPw" class="input" type="password" autocomplete="new-password" @keydown.enter="submit" /></label>
    </div>
    <div class="panel-actions">
      <button class="btn btn-primary" :disabled="busy" @click="submit">修改密码</button>
    </div>
    <p v-if="msg" :style="{ color: msgOk ? '#389e0d' : '#cf1322', fontSize: '13px' }">{{ msg }}</p>
  </div>
</template>
