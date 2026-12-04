<template>
  <el-card :header="t('sys.profile')" style="max-width: 560px">
    <el-descriptions :column="1" border size="small" class="mb">
      <el-descriptions-item :label="t('login.user')">{{ auth.user?.username }}</el-descriptions-item>
      <el-descriptions-item :label="t('sys.roles')">{{ auth.user?.is_superuser ? t('sys.superuser') : (auth.user?.roles ?? []).join(', ') }}</el-descriptions-item>
    </el-descriptions>
    <el-form label-width="80px">
      <el-form-item :label="t('sys.fullName')"><el-input v-model.trim="fullName" /></el-form-item>
      <el-form-item :label="t('sys.email')"><el-input v-model.trim="email" /></el-form-item>
      <el-button type="primary" :loading="saving" @click="save">{{ t('common.save') }}</el-button>
      <el-button @click="router.push('/change-password')">{{ t('app.changePwd') }}</el-button>
    </el-form>
  </el-card>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { ElMessage } from 'element-plus'
import { http } from '@/api/http'
import { useAuthStore } from '@/stores/auth'

// 对应旧版 doSaveMyProfile：PATCH /auth/me
const { t } = useI18n()
const auth = useAuthStore()
const router = useRouter()
const fullName = ref(''), email = ref(''), saving = ref(false)
onMounted(() => { fullName.value = auth.user?.full_name ?? ''; email.value = (auth.user as any)?.email ?? '' })
async function save() {
  saving.value = true
  try { await http.patch('/auth/me', { full_name: fullName.value || null, email: email.value || null }); await auth.loadMe(); ElMessage.success(t('common.saved')) }
  catch (e: any) { ElMessage.error(e.message) } finally { saving.value = false }
}
</script>

<style scoped>.mb { margin-bottom: 16px; }</style>
