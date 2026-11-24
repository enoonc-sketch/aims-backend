<script setup lang="ts">
import { ref } from 'vue';
import AccountPanel from './AccountPanel.vue';
import RolesPanel from './RolesPanel.vue';
import UsersPanel from './UsersPanel.vue';
import AuditPanel from './AuditPanel.vue';
import ComponentsPanel from './ComponentsPanel.vue';
import AdvancedPanel from './AdvancedPanel.vue';
import SelftestPanel from './SelftestPanel.vue';
import NetworkPanel from './NetworkPanel.vue';
import SecurityPanel from './SecurityPanel.vue';
import PasswordPanel from './PasswordPanel.vue';

/**
 * 系统模块（阶段 D 第五期）。
 * 旧页面 sys 十一个页签（Login/Roles/Settings/Users/Audit Log/Components/
 * Advanced/Function Test/Network/Security Check/Change Password）对应关系：
 * - Login + Change Password 合并为「账号会话」页签（Vue 登录是独立 /login 页，
 *   这里展示会话+退出+改密，与旧 sys-login/sys-password 两页签等价）；
 * - Settings →「账号与设置」（界面设置/我的资料/账号管理/权限设置）；
 * - Roles →「角色」（权限矩阵/新建删除角色/重置他人密码）；
 * - Users →「用户」；Audit Log →「审计日志」（本期加分页）；
 * - Components →「后台组件」；Advanced →「高级设置」；
 * - Function Test →「功能测试」；Network →「网络」；Security Check →「安全检测」。
 * 多数后端接口为超级管理员依赖（无权限码），各面板按 is_superuser 显隐并说明；
 * 审计导出按 audit.export 权限码显隐。
 */

const tab = ref<'account' | 'roles' | 'users' | 'audit' | 'components' | 'advanced' | 'selftest' | 'network' | 'security' | 'password'>('account');
</script>

<template>
  <section class="page">
    <h2>系统设置</h2>
    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'account' }" @click="tab = 'account'">账号与设置</button>
      <button class="tab-btn" :class="{ active: tab === 'roles' }" @click="tab = 'roles'">角色</button>
      <button class="tab-btn" :class="{ active: tab === 'users' }" @click="tab = 'users'">用户</button>
      <button class="tab-btn" :class="{ active: tab === 'audit' }" @click="tab = 'audit'">审计日志</button>
      <button class="tab-btn" :class="{ active: tab === 'components' }" @click="tab = 'components'">后台组件</button>
      <button class="tab-btn" :class="{ active: tab === 'advanced' }" @click="tab = 'advanced'">高级设置</button>
      <button class="tab-btn" :class="{ active: tab === 'selftest' }" @click="tab = 'selftest'">功能测试</button>
      <button class="tab-btn" :class="{ active: tab === 'network' }" @click="tab = 'network'">网络</button>
      <button class="tab-btn" :class="{ active: tab === 'security' }" @click="tab = 'security'">安全检测</button>
      <button class="tab-btn" :class="{ active: tab === 'password' }" @click="tab = 'password'">账号会话</button>
    </div>
    <AccountPanel v-if="tab === 'account'" />
    <RolesPanel v-else-if="tab === 'roles'" />
    <UsersPanel v-else-if="tab === 'users'" />
    <AuditPanel v-else-if="tab === 'audit'" />
    <ComponentsPanel v-else-if="tab === 'components'" />
    <AdvancedPanel v-else-if="tab === 'advanced'" />
    <SelftestPanel v-else-if="tab === 'selftest'" />
    <NetworkPanel v-else-if="tab === 'network'" />
    <SecurityPanel v-else-if="tab === 'security'" />
    <PasswordPanel v-else />
  </section>
</template>
