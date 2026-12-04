<template>
  <div class="auth-page">
    <el-card class="auth-card">
      <template #header>
        <div class="hdr">
          <span>{{ t('app.title') }}</span>
          <el-select v-model="app.lang" size="small" style="width: 90px">
            <el-option label="中文" value="zh" /><el-option label="English" value="en" />
          </el-select>
        </div>
      </template>
      <el-alert v-if="auth.expired && !msg" type="warning" :title="t('login.expired')" :closable="false" show-icon class="mb" />
      <el-form label-position="top" @submit.prevent="submit">
        <el-form-item :label="t('login.user')">
          <el-input v-model.trim="username" autocomplete="username" autofocus data-testid="login-user" />
        </el-form-item>
        <el-form-item :label="t('login.pass')">
          <PasswordInput v-model="password" data-testid="login-pass" @enter="submit" />
        </el-form-item>
        <el-alert v-if="msg" :type="msgType" :title="msg" :closable="false" class="mb" />
        <el-button type="primary" native-type="submit" :loading="busy" :disabled="lock.remaining.value > 0" style="width: 100%" data-testid="login-submit">
          {{ lock.remaining.value > 0 ? t('login.locked', [lock.remaining.value]) : t('login.submit') }}
        </el-button>
        <!-- 测试模式：后端开着 TEST_ADMIN_DEFAULT（仅本机 + 非生产）时才出现，一键用 admin/admin 登录 -->
        <template v-if="testMode">
          <el-divider>{{ t('login.testDivider') }}</el-divider>
          <div class="test-accounts">
            <el-button v-for="a in testAccounts" :key="a.username" plain :type="a.role === 'superuser' ? 'warning' : 'default'"
              :loading="busy && picked === a.username" :data-testid="'login-test-' + a.username" @click="testLogin(a.username)">
              {{ t('login.testRole.' + a.role, a.role) }}<span class="acct">{{ a.username }}</span>
            </el-button>
          </div>
          <div class="hint warn">{{ t('login.testTip') }}</div>
        </template>
        <!-- 安全报告 H-01：不显示任何默认口令，只指向安装时生成的 first-login.txt -->
        <div v-else class="hint">{{ t('login.firstLogin') }}</div>
        <div v-if="isApp" class="hint"><el-button link size="small" @click="router.push('/connect')">{{ t('conn.change') }} · {{ serverUrl() }}</el-button></div>
      </el-form>
    </el-card>
  </div>
</template>

<script setup lang="ts">
import { onMounted, ref } from 'vue'
import { useRoute, useRouter } from 'vue-router'
import { useI18n } from 'vue-i18n'
import { useAuthStore, ApiError } from '@/stores/auth'
import { authApi } from '@/api/auth'
import { useAppStore } from '@/stores/app'
import { useLockout } from '@/composables/useLockout'
import PasswordInput from '@/components/PasswordInput.vue'
import { isApp, serverUrl } from '@/platform'

const { t } = useI18n()
const auth = useAuthStore()
const app = useAppStore()
const router = useRouter()
const route = useRoute()
const lock = useLockout()

const username = ref('')
const password = ref('')
const busy = ref(false)
const msg = ref('')
const msgType = ref<'error' | 'success' | 'info'>('info')

function fail(text: string) { msgType.value = 'error'; msg.value = text }

// 测试模式：问后端是否开着测试默认账号；口令不在前端代码里，只在测试模式开启时由按钮填入
const testMode = ref(false)
const testAccounts = ref<{ username: string; role: string }[]>([])
const picked = ref('')
onMounted(async () => {
  try {
    const r = await authApi.testMode()
    testMode.value = r.enabled === true
    // 老后端只返回 username，没有 accounts：至少给 admin
    testAccounts.value = r.accounts?.length ? r.accounts : [{ username: 'admin', role: 'superuser' }]
  } catch { testMode.value = false }
})
/** 约定：测试账号密码 = 用户名（admin/admin、operator/operator…），只在后端报告测试模式时可用 */
function testLogin(user: string) {
  picked.value = user
  username.value = user
  password.value = user
  submit()
}

async function submit() {
  if (busy.value || lock.remaining.value > 0) return
  if (!username.value || !password.value) return fail(t('login.errEmpty'))
  busy.value = true
  msgType.value = 'info'
  msg.value = t('login.signingIn')
  try {
    await auth.login(username.value, password.value)
    password.value = ''
    msg.value = ''
    // 强制改密由路由守卫拦截到 /change-password
    router.replace((route.query.redirect as string) || '/dashboard')
  } catch (e) {
    // 刻意不提供离线"演示登录"：只有服务端签发的会话才算登录
    const err = e as ApiError
    const st = err.httpStatus
    if (st === 429) { msg.value = ''; lock.start(err.retryAfter || 900) }
    else if (st === 401) fail(t('login.errBadCreds'))
    else if (st === 403 && /disabled/i.test(err.message)) fail(t('login.errDisabled'))
    else if (st === 403) fail(t('login.errRefused', [err.message]))
    else if (st === 422) fail(t('login.errInvalid', [err.message]))
    else if (st) fail(t('login.errFailed', [err.message]))
    else if (err.message === 'timeout') fail(t('login.errTimeout'))
    else fail(t('login.errNetwork'))
  } finally {
    busy.value = false
  }
}
</script>

<style scoped>
.auth-page { min-height: 100vh; display: flex; align-items: center; justify-content: center; background: #f0f2f5; }
.auth-card { width: 380px; }
.hdr { display: flex; justify-content: space-between; align-items: center; font-weight: 600; }
.mb { margin-bottom: 12px; }
.test-accounts { display: grid; grid-template-columns: repeat(auto-fill, minmax(150px, 1fr)); gap: 8px; }
.test-accounts .el-button { margin: 0; }
.acct { margin-left: 6px; font-size: 12px; opacity: .7; }
.warn { color: var(--el-color-warning-dark-2); }
.hint { margin-top: 12px; font-size: 12px; color: var(--el-text-color-secondary); text-align: center; }
</style>
