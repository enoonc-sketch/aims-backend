<template>
  <el-config-provider :locale="locale">
    <NetBanner />
    <router-view />
  </el-config-provider>
</template>

<script setup lang="ts">
import { computed } from 'vue'
import zhCn from 'element-plus/es/locale/lang/zh-cn'
import en from 'element-plus/es/locale/lang/en'
import NetBanner from '@/components/NetBanner.vue'
import { useAppStore } from '@/stores/app'

const app = useAppStore()
const locale = computed(() => (app.lang === 'zh' ? zhCn : en))
</script>
