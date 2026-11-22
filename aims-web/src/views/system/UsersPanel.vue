<template>
  <div>
    <div class="toolbar"><el-button @click="load">{{ t('common.refresh') }}</el-button><div class="grow" /><el-button type="primary" @click="openNew">{{ t('sys.newUser') }}</el-button></div>
    <el-table v-cards v-loading="loading" :data="users" border size="small">
      <el-table-column prop="username" :label="t('login.user')" width="130" />
      <el-table-column prop="full_name" :label="t('sys.fullName')" width="120" />
      <el-table-column prop="email" :label="t('sys.email')" min-width="160" />
      <el-table-column :label="t('sys.roles')" min-width="220">
        <template #default="{ row }">
          <el-tag v-if="row.is_superuser" type="danger" size="small">{{ t('sys.superuser') }}</el-tag>
          <el-select v-else :model-value="row.roles" multiple size="small" style="width: 100%" :disabled="row.id === auth.user?.id" @change="(v: string[]) => setRoles(row, v)">
            <el-option v-for="r in roles" :key="r.code" :value="r.code" :label="r.name" />
          </el-select>
        </template>
      </el-table-column>
      <el-table-column :label="t('dev.status')" width="130">
        <template #default="{ row }">
          <el-switch :model-value="row.is_active" :disabled="row.id === auth.user?.id" @change="(v: any) => toggle(row, !!v)" />
          <el-tag v-if="row.must_change_password" size="small" type="warning" class="ml">{{ t('sys.mustChange') }}</el-tag>
        </template>
      </el-table-column>
      <el-table-column :label="t('sys.lastLogin')" width="160"><template #default="{ row }">{{ fmtTime(row.last_login_at) }}</template></el-table-column>
      <el-table-column :label="t('common.actions')" width="160">
        <template #default="{ row }">
          <el-button link type="warning" @click="resetPw(row)">{{ t('sys.resetPw') }}</el-button>
          <el-button link type="danger" :disabled="row.id === auth.user?.id" @click="remove(row)">{{ t('common.delete') }}</el-button>
        </template>
      </el-table-column>
    </el-table>

    <el-dialog v-model="newOpen" :title="t('sys.newUser')" width="480px">
      <el-form label-width="90px">
        <el-form-item :label="t('login.user')" required><el-input v-model.trim="nu.username" /></el-form-item>
        <el-form-item :label="t('login.pass')" required><PasswordInput v-model="nu.password" autocomplete="new-password" /><div class="sub">{{ t('sys.pwRule') }}</div></el-form-item>
        <el-form-item :label="t('sys.fullName')"><el-input v-model.trim="nu.full_name" /></el-form-item>
        <el-form-item :label="t('sys.email')"><el-input v-model.trim="nu.email" /></el-form-item>
        <el-form-item :label="t('sys.roles')"><el-select v-model="nu.roles" multiple style="width: 100%"><el-option v-for="r in roles" :key="r.code" :value="r.code" :label="r.name" /></el-select></el-form-item>
      </el-form>
      <template #footer><el-button @click="newOpen = false">{{ t('common.cancel') }}</el-button><el-button type="primary" :disabled="!nu.username || nu.password.length < 12" @click="create">{{ t('common.save') }}</el-button></template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { onMounted, reactive, ref } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { sysApi } from '@/api/system'
import type { Role, User } from '@/api/types3'
import { useAuthStore } from '@/stores/auth'
import { fmtTime } from '@/utils/format'
import PasswordInput from '@/components/PasswordInput.vue'

// 密码强度由后端 validate_password_strength 校验，这里只做长度预检
const { t } = useI18n()
const auth = useAuthStore()
const users = ref<User[]>([]), roles = ref<Role[]>([]), loading = ref(false)
async function load() { loading.value = true; try { [users.value, roles.value] = await Promise.all([sysApi.users(), sysApi.roles()]) } catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false } }
onMounted(load)
async function setRoles(u: User, v: string[]) { try { await sysApi.setRoles(u.id, v); u.roles = v; ElMessage.success(t('common.saved')) } catch (e: any) { ElMessage.error(e.message) } }
async function toggle(u: User, v: boolean) { try { await sysApi.updateUser(u.id, { is_active: v }); u.is_active = v } catch (e: any) { ElMessage.error(e.message) } }
async function resetPw(u: User) {
  const { value } = await ElMessageBox.prompt(t('sys.resetPrompt', [u.username]), t('sys.resetPw'), { inputType: 'password', inputPattern: /^.{12,}$/, inputErrorMessage: t('pwd.errShort', [12]) })
  try { await sysApi.updateUser(u.id, { password: value }); ElMessage.success(t('sys.resetDone')); load() } catch (e: any) { ElMessage.error(e.message) }
}
async function remove(u: User) {
  await ElMessageBox.confirm(t('sys.confirmDeleteUser', [u.username]), t('common.delete'), { type: 'warning' })
  try { await sysApi.removeUser(u.id); load() } catch (e: any) { ElMessage.error(e.message) }
}
const newOpen = ref(false)
const nu = reactive({ username: '', password: '', full_name: '', email: '', roles: ['viewer'] as string[] })
function openNew() { Object.assign(nu, { username: '', password: '', full_name: '', email: '', roles: ['viewer'] }); newOpen.value = true }
async function create() {
  try { await sysApi.createUser({ ...nu, full_name: nu.full_name || null, email: nu.email || null }); ElMessage.success(t('common.saved')); newOpen.value = false; load() }
  catch (e: any) { ElMessage.error(e.message) }
}
</script>

<style scoped>
.toolbar { display: flex; gap: 8px; align-items: center; margin-bottom: 12px; flex-wrap: wrap; }
.grow { flex: 1; }
.mb { margin-bottom: 12px; }
.mt { margin-top: 12px; }
.sub { color: var(--el-text-color-secondary); font-size: 12px; }
.pre { white-space: pre-wrap; line-height: 1.7; }
.hdr { display: flex; justify-content: space-between; align-items: center; gap: 8px; }
.ml { margin-left: 6px; }
</style>
