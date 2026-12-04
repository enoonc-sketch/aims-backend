<template>
  <el-tabs v-model="tab" :tab-position="narrow ? 'top' : 'left'" class="sys">
    <el-tab-pane :label="t('sys.profile')" name="profile"><ProfilePanel /></el-tab-pane>
    <el-tab-pane :label="t('sys.client')" name="client" lazy><ClientPanel /></el-tab-pane>
    <template v-if="auth.user?.is_superuser">
      <el-tab-pane :label="t('sys.users')" name="users" lazy><UsersPanel /></el-tab-pane>
      <el-tab-pane :label="t('sys.roles')" name="roles" lazy><RolesPanel /></el-tab-pane>
      <el-tab-pane :label="t('sys.advanced')" name="advanced" lazy><AdvancedPanel /></el-tab-pane>
      <el-tab-pane :label="t('sys.network')" name="network" lazy><NetworkPanel /></el-tab-pane>
      <el-tab-pane :label="t('sys.security')" name="security" lazy><SecurityPanel /></el-tab-pane>
    </template>
    <el-tab-pane v-if="auth.user?.is_superuser || auth.hasRole('auditor')" :label="t('sys.audit')" name="audit" lazy><AuditPanel /></el-tab-pane>
    <el-tab-pane :label="t('sys.selftest')" name="selftest" lazy><SelfTestPanel /></el-tab-pane>
    <el-tab-pane :label="t('sys.about')" name="about" lazy><AboutPanel /></el-tab-pane>
  </el-tabs>
</template>

<script setup lang="ts">
import { ref, watch } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { useAuthStore } from '@/stores/auth'
import ProfilePanel from './ProfilePanel.vue'
import ClientPanel from './ClientPanel.vue'
import UsersPanel from './UsersPanel.vue'
import RolesPanel from './RolesPanel.vue'
import AdvancedPanel from './AdvancedPanel.vue'
import NetworkPanel from './NetworkPanel.vue'
import SecurityPanel from './SecurityPanel.vue'
import AuditPanel from './AuditPanel.vue'
import AboutPanel from './AboutPanel.vue'
import SelfTestPanel from './SelfTestPanel.vue'

const { t } = useI18n()
const auth = useAuthStore()
const route = useRoute(), router = useRouter()
const tab = ref((route.query.tab as string) || 'profile')
const narrow = ref(window.innerWidth < 900)
window.addEventListener('resize', () => { narrow.value = window.innerWidth < 900 })
watch(tab, v => router.replace({ query: { tab: v } }))
</script>

<style scoped>.sys { min-height: calc(100vh - 120px); }</style>
