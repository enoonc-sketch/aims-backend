<script setup lang="ts">
import { ref } from 'vue';
import { useRouter } from 'vue-router';
import { useAuthStore } from '@/app/state/auth.store';

const auth = useAuthStore();
const router = useRouter();

const currentPassword = ref('');
const newPassword = ref('');
const confirmPassword = ref('');
const error = ref('');
const busy = ref(false);

async function onSubmit(): Promise<void> {
  error.value = '';
  if (newPassword.value !== confirmPassword.value) {
    error.value = '两次输入的新密码不一致';
    return;
  }
  busy.value = true;
  try {
    await auth.changePassword(currentPassword.value, newPassword.value);
    await router.push('/dash');
  } catch (e) {
    error.value = e instanceof Error ? e.message : '改密失败，请重试';
  } finally {
    busy.value = false;
  }
}
</script>

<template>
  <div class="login-wrap">
    <form class="login-card" @submit.prevent="onSubmit">
      <h1>修改密码</h1>
      <p class="login-sub">当前账号仍在使用默认口令，改密后才能继续使用。</p>
      <label>
        当前密码
        <input v-model="currentPassword" type="password" autocomplete="current-password" required />
      </label>
      <label>
        新密码
        <input v-model="newPassword" type="password" autocomplete="new-password" required />
      </label>
      <label>
        确认新密码
        <input v-model="confirmPassword" type="password" autocomplete="new-password" required />
      </label>
      <p v-if="error" class="form-error">{{ error }}</p>
      <button class="btn btn-primary" type="submit" :disabled="busy">
        {{ busy ? '提交中…' : '确认修改' }}
      </button>
    </form>
  </div>
</template>
