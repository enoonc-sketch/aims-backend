<template>
  <div class="auth-page">
    <el-card class="auth-card">
      <template #header><b>{{ t('pwd.title') }}</b></template>
      <el-alert v-if="auth.mustChangePassword" type="warning" :title="t('pwd.forceTip')" :closable="false" show-icon class="mb" />
      <el-form label-position="top" @submit.prevent="submit">
        <el-form-item :label="t('pwd.current')"><PasswordInput v-model="cur" data-testid="pwd-current" /></el-form-item>
        <el-form-item :label="t('pwd.next')"><PasswordInput v-model="next" autocomplete="new-password" data-testid="pwd-next" /></el-form-item>
        <el-form-item :label="t('pwd.confirm')"><PasswordInput v-model="confirm" autocomplete="new-password" data-testid="pwd-confirm" @enter="submit" /></el-form-item>
        <el-alert v-if="msg" :type="msgType" :title="msg" :closable="false" class="mb" />
        <el-button type="primary" native-type="submit" :loading="busy" :disabled="lock.remaining.value > 0" style="width: 100%" data-testid="pwd-submit">
          {{ lock.remaining.value > 0 ? t('pwd.locked', [lock.remaining.value]) : t('pwd.submit') }}
        </el-button>
        <div class="foot">
          <el-button v-if="!auth.mustChangePassword" link @click="router.back()">←</el-button>
          <el-button link type="danger" @click="logout">{{ t('app.logout') }}</el-button>
        </div>
      </el-form>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { ref } from 'vue'
import { useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { useAuthStore, ApiError } from '@/stores/auth'
import { useLockout } from '@/composables/useLockout'
import PasswordInput from '@/components/PasswordInput.vue'

const MIN_LEN = 12
const { t } = useI18n()
const auth = useAuthStore()
const router = useRouter()
const lock = useLockout()
const cur = ref(''), next = ref(''), confirm = ref('')
const busy = ref(false)
const msg = ref('')
const msgType = ref<'error' | 'success' | 'info'>('info')
const show = (type: typeof msgType.value, text: string) => { msgType.value = type; msg.value = text }

async function submit() {
  if (busy.value || lock.remaining.value > 0) return
  if (!cur.value || !next.value || !confirm.value) return show('error', t('pwd.errEmpty'))
  if (next.value !== confirm.value) return show('error', t('pwd.errMismatch'))
  if (next.value === cur.value) return show('error', t('pwd.errSame'))
  if (next.value.length < MIN_LEN) return show('error', t('pwd.errShort', [MIN_LEN]))
  busy.value = true
  show('info', t('pwd.changing'))
  try {
    await auth.changePassword(cur.value, next.value)
    cur.value = next.value = confirm.value = ''
    show('success', t('pwd.success'))
    setTimeout(() => router.replace('/dashboard'), 800)
  } catch (e) {
    const err = e as ApiError
    // 后端：400 当前密码错误；422 新密码不满足强度规则（detail 里写了原因）或与当前相同；429 尝试过多被锁
    if (err.httpStatus === 429) { msg.value = ''; lock.start(err.retryAfter || 900) }
    else if (err.httpStatus === 400) show('error', t('pwd.errBadCurrent'))
    else if (err.httpStatus === 422) show('error', /differ/i.test(err.message) ? t('pwd.errSame') : t('pwd.errWeak', [err.message]))
    else show('error', err.message)
  } finally {
    busy.value = false
  }
}
async function logout() {
  await auth.logout()
  router.replace('/login')
}
</script>

<style scoped>
.auth-page { min-height: 100vh; display: flex; align-items: center; justify-content: center; background: #f0f2f5; }
.auth-card { width: 400px; }
.mb { margin-bottom: 12px; }
.foot { display: flex; justify-content: space-between; margin-top: 8px; }
</style>
