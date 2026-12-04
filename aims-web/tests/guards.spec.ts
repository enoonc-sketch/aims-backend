/**
 * 旧版 tests/test_frontend_*.py 里对 frontend.html 做的静态检查，迁到新前端后对应的保证。
 * 下线 frontend.html 时这些 Python 测试一起删除，由本文件接替。
 */
import { describe, it, expect, beforeEach, vi } from 'vitest'
import { readFileSync, readdirSync, statSync } from 'node:fs'
import { join, dirname } from 'node:path'
import { fileURLToPath } from 'node:url'
import { request } from '@/api/http'
import { tokens, setAuthMode } from '@/api/tokens'

const SRC = join(dirname(fileURLToPath(import.meta.url)), '..', 'src')
function walk(d: string): string[] {
  return readdirSync(d).flatMap(f => { const p = join(d, f); return statSync(p).isDirectory() ? walk(p) : [p] })
}
const files = walk(SRC).filter(f => /\.(ts|vue)$/.test(f))
const all = files.map(f => readFileSync(f, 'utf8')).join('\n')

describe('安全（原 test_security_hardening / test_frontend_escaping）', () => {
  it('源码里没有演示账号或默认密码', () => {
    expect(all).not.toMatch(/admin123|demo[_-]?login|password\s*[:=]\s*['"]admin/i)
  })
  it('登录页指向 first-login.txt、不印默认口令（安全报告 H-01）', () => {
    const zh = readFileSync(join(SRC, 'i18n', 'zh.ts'), 'utf8')
    expect(zh).toContain('first-login.txt')
    expect(readFileSync(join(SRC, 'views', 'LoginView.vue'), 'utf8')).toContain("t('login.firstLogin')")
  })
  it('测试登录按钮只在后端报告测试模式时显示，口令不以明文常量出现在源码里', () => {
    const v = readFileSync(join(SRC, 'views', 'LoginView.vue'), 'utf8')
    expect(v).toContain('v-if="testMode"')
    expect(v).toContain("authApi.testMode()")
    expect(all).not.toMatch(/password\.value\s*=\s*['"][a-z]+['"]/)
  })
  it('不使用 v-html / innerHTML（Vue 插值自动转义，取代旧版 escHtml 扫描）', () => {
    const hits = files.filter(f => /v-html|\.innerHTML\s*=/.test(readFileSync(f, 'utf8')))
    expect(hits).toEqual([])
  })
  it('所有表格上传都先经过前端预检（FileImport.precheck）', () => {
    const fi = readFileSync(join(SRC, 'components', 'FileImport.vue'), 'utf8')
    expect(fi.indexOf('precheck(f)')).toBeGreaterThan(-1)
    expect(fi.indexOf('precheck(f)')).toBeLessThan(fi.indexOf('props.upload(f)'))
  })
})

describe('网络（原 test_network_fix_p1）', () => {
  beforeEach(() => { localStorage.clear(); vi.restoreAllMocks(); setAuthMode('bearer') })
  it('默认超时 15 秒而不是 4 秒', () => {
    expect(readFileSync(join(SRC, 'api', 'http.ts'), 'utf8')).toMatch(/timeout = 15000/)
  })
  it('保存的端点连不上时回退到页面地址，只重试 GET', async () => {
    tokens.saveEndpoint('http://10.9.9.9:1/api/v1')
    const f = vi.spyOn(globalThis, 'fetch')
      .mockRejectedValueOnce(new TypeError('Failed to fetch'))
      .mockResolvedValueOnce(new Response('{"ok":1}', { status: 200, headers: { 'Content-Type': 'application/json' } }))
    await expect(request('/x')).resolves.toEqual({ ok: 1 })
    expect(String(f.mock.calls[1][0])).not.toContain('10.9.9.9')
  })
  it('写请求在回退时不重放', async () => {
    tokens.saveEndpoint('http://10.9.9.9:1/api/v1')
    const f = vi.spyOn(globalThis, 'fetch').mockRejectedValue(new TypeError('Failed to fetch'))
    await expect(request('/x', { method: 'POST', body: {} })).rejects.toBeTruthy()
    expect(f).toHaveBeenCalledTimes(1)
  })
})

describe('页面与功能入口（原 test_frontend_gating / test_advanced_settings / test_network_config_p1 / test_security_check_p1 / test_calibration_1013 / test_ai_traceability_1013）', () => {
  const sys = readFileSync(join(SRC, 'views', 'system', 'SystemView.vue'), 'utf8')
  it.each(['advanced', 'network', 'security', 'audit', 'users', 'roles', 'selftest'])('系统设置有 %s 页签', name => {
    expect(sys).toContain(`name="${name}"`)
  })
  it('AI 中心有模型/引擎页签且仅管理员可见', () => {
    const ai = readFileSync(join(SRC, 'views', 'ai', 'AiView.vue'), 'utf8')
    expect(ai).toMatch(/v-if="auth.isAdmin"[^>]*name="models"/)
  })
  it('诊断结果展示模型版本与证据', () => {
    const d = readFileSync(join(SRC, 'views', 'ai', 'DiagnosePanel.vue'), 'utf8')
    expect(d).toContain('model_version'); expect(d).toContain('rule_pack_version'); expect(d).toContain('res.evidence')
  })
  it('标定页有到期、趋势、记录三块', () => {
    const c = readFileSync(join(SRC, 'views', 'calibration', 'CalibrationView.vue'), 'utf8')
    for (const k of ['calibrationApi.due', 'calibrationApi.trend', 'calibrationApi.list']) expect(c).toContain(k)
  })
  it('旧版 #page=dev&device=N 深链接仍可用（原 test_launcher_tray_p1，托盘"打开设备"用）', () => {
    // 具体改写规则见 legacy-route.spec.ts
    expect(readFileSync(join(SRC, 'views', 'devices', 'DevicesView.vue'), 'utf8')).toContain('route.query.device')
  })
  it('登录/退出会向托盘上报状态（/auth/ui-state）', () => {
    expect(readFileSync(join(SRC, 'api', 'http.ts'), 'utf8')).toContain("/auth/ui-state")
  })
})
