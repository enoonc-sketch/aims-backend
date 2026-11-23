<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue';
import { RouterLink, RouterView, useRouter } from 'vue-router';
import { PAGES } from '@/app/router';
import { useAuthStore } from '@/app/state/auth.store';
import type { HttpErrorInfo } from '@/services/http';

const auth = useAuthStore();
const router = useRouter();

// 菜单按服务端下发的 pages（页面权限）过滤；pages=null 表示不限制
const visiblePages = computed(() => PAGES.filter((p) => auth.canOpenPage(p.id)));

const toast = ref('');
let toastTimer: number | undefined;

function onHttpError(event: Event): void {
  const info = (event as CustomEvent<HttpErrorInfo>).detail;
  toast.value = info.message;
  window.clearTimeout(toastTimer);
  toastTimer = window.setTimeout(() => {
    toast.value = '';
  }, 4000);
}

onMounted(() => window.addEventListener('aims:http-error', onHttpError));
onBeforeUnmount(() => window.removeEventListener('aims:http-error', onHttpError));

async function onLogout(): Promise<void> {
  await auth.logout();
  await router.push('/login');
}
</script>

<template>
  <div class="layout">
    <aside class="sidebar">
      <div class="brand">AIMS</div>
      <nav class="menu">
        <RouterLink
          v-for="p in visiblePages"
          :key="p.id"
          :to="p.path"
          class="menu-item"
          active-class="active"
        >
          {{ p.title }}
        </RouterLink>
      </nav>
      <div class="user-box">
        <div class="user-name">{{ auth.user?.full_name || auth.user?.username }}</div>
        <div class="user-perm">{{ auth.user?.permission || auth.user?.roles.join('、') }}</div>
        <button class="btn btn-ghost" @click="onLogout">退出登录</button>
      </div>
    </aside>
    <main class="content">
      <div v-if="toast" class="toast">{{ toast }}</div>
      <RouterView />
    </main>
  </div>
</template>
