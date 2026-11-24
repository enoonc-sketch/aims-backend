<script setup lang="ts">
import { ref } from 'vue';
import { useRoute, useRouter } from 'vue-router';
import { useAuthStore } from '@/app/state/auth.store';

const auth = useAuthStore();
const router = useRouter();
const route = useRoute();

const username = ref('');
const password = ref('');
const error = ref('');
const busy = ref(false);

async function onSubmit(): Promise<void> {
  error.value = '';
  busy.value = true;
  try {
    const tokens = await auth.login(username.value.trim(), password.value);
    if (tokens.must_change_password || auth.user?.must_change_password) {
      await router.push('/change-password');
      return;
    }
    const redirect = typeof route.query.redirect === 'string' ? route.query.redirect : '/dash';
    await router.push(redirect);
  } catch (e) {
    error.value = e instanceof Error ? e.message : '登录失败，请重试';
  } finally {
    busy.value = false;
  }
}
</script>

<template>
  <div class="login-wrap">
    <form class="login-card" @submit.prevent="onSubmit">
      <h1>AIMS</h1>
      <p class="login-sub">工业分析仪智能运维平台</p>
      <label>
        用户名
        <input v-model="username" autocomplete="username" required />
      </label>
      <label>
        密码
        <input v-model="password" type="password" autocomplete="current-password" required />
      </label>
      <p v-if="error" class="form-error">{{ error }}</p>
      <button class="btn btn-primary" type="submit" :disabled="busy">
        {{ busy ? '登录中…' : '登录' }}
      </button>
    </form>
  </div>
</template>
