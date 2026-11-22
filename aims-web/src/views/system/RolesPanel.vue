<template>
  <div v-loading="loading">
    <div class="toolbar">
      <el-select v-model="roleId" style="width: 220px"><el-option v-for="r in rolePerms" :key="r.id" :value="r.id" :label="r.name + ' (' + r.code + ')'" /></el-select>
      <el-button type="primary" :disabled="!dirty" :loading="saving" @click="save">{{ t('common.save') }}</el-button>
      <el-button :disabled="!dirty" @click="resetSel">{{ t('sys.discard') }}</el-button>
      <div class="grow" />
      <el-button @click="newOpen = true">{{ t('sys.newRole') }}</el-button>
      <el-button type="danger" :disabled="!current || BUILTIN.includes(current.code)" @click="removeRole">{{ t('sys.deleteRole') }}</el-button>
    </div>
    <el-alert v-if="current && current.code === 'admin'" type="warning" :title="t('sys.adminRoleTip')" :closable="false" class="mb" />
    <el-card v-for="(perms, mod) in grouped" :key="mod" shadow="never" class="mb">
      <template #header>
        <el-checkbox :model-value="perms.every(p => selected.has(p.code))" :indeterminate="perms.some(p => selected.has(p.code)) && !perms.every(p => selected.has(p.code))" @change="(v: any) => perms.forEach(p => toggle(p.code, !!v))">
          <b>{{ mod }}</b>
        </el-checkbox>
      </template>
      <el-checkbox v-for="p in perms" :key="p.code" :model-value="selected.has(p.code)" @change="(v: any) => toggle(p.code, !!v)">{{ p.name }} <span class="sub">{{ p.code }}</span></el-checkbox>
    </el-card>
    <el-dialog v-model="newOpen" :title="t('sys.newRole')" width="420px">
      <el-form label-width="70px">
        <el-form-item :label="t('sys.code')" required><el-input v-model.trim="nr.code" placeholder="e.g. shift_lead" /></el-form-item>
        <el-form-item :label="t('dev.name')" required><el-input v-model.trim="nr.name" /></el-form-item>
        <el-form-item :label="t('tpl.desc')"><el-input v-model.trim="nr.description" /></el-form-item>
      </el-form>
      <template #footer><el-button @click="newOpen = false">{{ t('common.cancel') }}</el-button><el-button type="primary" :disabled="!/^[a-z][a-z0-9_]{1,30}$/.test(nr.code) || !nr.name" @click="createRole">{{ t('common.save') }}</el-button></template>
    </el-dialog>
  </div>
</template>

<script setup lang="ts">
import { computed, onMounted, reactive, ref, watch } from 'vue'
import { useI18n } from 'vue-i18n'
import { ElMessage, ElMessageBox } from 'element-plus'
import { sysApi } from '@/api/system'
import type { Permission, RolePerms } from '@/api/types3'

const BUILTIN = ['admin', 'maintainer', 'operator', 'viewer', 'auditor']
const { t } = useI18n()
const loading = ref(false), saving = ref(false)
const rolePerms = ref<RolePerms[]>([]), perms = ref<Permission[]>([])
const roleId = ref<number | null>(null)
const selected = ref(new Set<string>())
const current = computed(() => rolePerms.value.find(r => r.id === roleId.value))
const grouped = computed(() => perms.value.reduce((m, p) => { (m[p.module || 'other'] ||= []).push(p); return m }, {} as Record<string, Permission[]>))
const dirty = computed(() => !!current.value && (current.value.permissions.length !== selected.value.size || current.value.permissions.some(p => !selected.value.has(p))))
async function load() {
  loading.value = true
  try { [rolePerms.value, perms.value] = await Promise.all([sysApi.rolePerms(), sysApi.permissions()]); if (!roleId.value) roleId.value = rolePerms.value[0]?.id ?? null; resetSel() }
  catch (e: any) { ElMessage.error(e.message) } finally { loading.value = false }
}
onMounted(load)
function resetSel() { selected.value = new Set(current.value?.permissions ?? []) }
watch(roleId, resetSel)
function toggle(code: string, on: boolean) { const s = new Set(selected.value); on ? s.add(code) : s.delete(code); selected.value = s }
async function save() {
  saving.value = true
  try { await sysApi.setRolePerms(roleId.value!, [...selected.value]); ElMessage.success(t('common.saved')); load() } catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
const newOpen = ref(false), nr = reactive({ code: '', name: '', description: '' })
async function createRole() {
  try { const r = await sysApi.createRole({ ...nr, description: nr.description || null }); newOpen.value = false; Object.assign(nr, { code: '', name: '', description: '' }); roleId.value = r.id; load() }
  catch (e: any) { ElMessage.error(e.message) }
}
async function removeRole() {
  await ElMessageBox.confirm(t('sys.confirmDeleteRole', [current.value!.name]), t('common.delete'), { type: 'warning' })
  try { await sysApi.removeRole(roleId.value!); roleId.value = null; load() } catch (e: any) { ElMessage.error(e.message) }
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
.el-checkbox { margin-right: 18px; }
</style>
