#!/usr/bin/env node
/**
 * 把本机 / CI 构建出的客户端更新包发布到 AIMS 服务器（现场内网离线也能自动更新）。
 *
 *   node scripts/publish-update.mjs --server http://192.168.1.20:8000 --user admin --notes "修复xxx" [--dir 产物目录] [--apk app.apk]
 *
 * 步骤：扫描 src-tauri/target/** /release/bundle 下的更新包与 .sig → 生成 latest.json → 登录 → POST /api/v1/client/publish
 * 密码从环境变量 AIMS_PUBLISH_PASSWORD 读（不放在命令行）。需要超级管理员账号。
 */
import { readFileSync, readdirSync, statSync, existsSync } from 'node:fs'
import { join, basename } from 'node:path'

const args = Object.fromEntries(process.argv.slice(2).reduce((acc, a, i, all) => (a.startsWith('--') ? [...acc, [a.slice(2), all[i + 1]?.startsWith('--') ? true : all[i + 1] ?? true]] : acc), []))
const server = String(args.server || '').replace(/\/+$/, '')
const user = args.user || 'admin'
const password = process.env.AIMS_PUBLISH_PASSWORD || ''
if (!server || !password) {
  console.error('用法：AIMS_PUBLISH_PASSWORD=*** node scripts/publish-update.mjs --server http://host:8000 [--user admin] [--notes "..."] [--dir 目录] [--apk x.apk]')
  process.exit(2)
}
const version = JSON.parse(readFileSync('src-tauri/tauri.conf.json', 'utf8')).version

// ---- 找更新包：Windows nsis *-setup.exe(.sig)、macOS *.app.tar.gz(.sig)、Linux *.AppImage(.sig) ----
function walk(d) { return existsSync(d) ? readdirSync(d).flatMap(f => { const p = join(d, f); return statSync(p).isDirectory() ? walk(p) : [p] }) : [] }
const roots = args.dir ? [String(args.dir)] : ['src-tauri/target']
const files = roots.flatMap(walk).filter(p => /release[\\/]bundle/.test(p) || args.dir)
const RULES = [
  [/_x64-setup\.exe$/, 'windows-x86_64'],
  [/_arm64-setup\.exe$/, 'windows-aarch64'],
  [/universal.*\.app\.tar\.gz$|\.app\.tar\.gz$/, 'darwin-universal'],
  [/_amd64\.AppImage$/, 'linux-x86_64'],
  [/_aarch64\.AppImage$/, 'linux-aarch64'],
]
const platforms = {}
const upload = []
for (const [re, key] of RULES) {
  const pkg = files.find(p => re.test(basename(p)) && existsSync(p + '.sig'))
  if (!pkg) continue
  platforms[key] = { url: basename(pkg), signature: readFileSync(pkg + '.sig', 'utf8').trim() }
  upload.push(pkg, pkg + '.sig')
  if (key === 'darwin-universal') {
    platforms['darwin-x86_64'] = platforms[key]
    platforms['darwin-aarch64'] = platforms[key]
  }
}
if (!Object.keys(platforms).length) {
  console.error('没找到带 .sig 的更新包：构建时要设置 TAURI_SIGNING_PRIVATE_KEY，且 tauri.conf.json 里 bundle.createUpdaterArtifacts=true')
  process.exit(1)
}
const manifest = { version, notes: String(args.notes || ''), pub_date: new Date().toISOString(), platforms }
if (args.apk) {
  manifest.android = { url: basename(String(args.apk)) }
  upload.push(String(args.apk))
}

// ---- 登录 + 上传 ----
const login = await fetch(server + '/api/v1/auth/login', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ username: user, password }) })
if (!login.ok) { console.error('登录失败：' + login.status + ' ' + (await login.text())); process.exit(1) }
const { access_token: token } = await login.json()
const fd = new FormData()
fd.append('manifest', new Blob([JSON.stringify(manifest, null, 2)], { type: 'application/json' }), 'latest.json')
for (const p of upload) fd.append('files', new Blob([readFileSync(p)]), basename(p))
console.log(`发布 ${version}：${Object.keys(platforms).join(', ')}${args.apk ? ' + android' : ''}（${upload.length} 个文件）…`)
const r = await fetch(server + '/api/v1/client/publish', { method: 'POST', headers: { Authorization: 'Bearer ' + token }, body: fd })
const body = await r.text()
if (!r.ok) { console.error('发布失败：' + r.status + ' ' + body); process.exit(1) }
console.log('完成：' + body)
