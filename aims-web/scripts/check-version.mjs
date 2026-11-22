// 版本号必须三处一致：package.json / src-tauri/tauri.conf.json / src-tauri/Cargo.toml
// 自动更新按 tauri.conf.json 的 version 比较，三处不一致会导致“装完还提示更新”或检测不到新版。
// 用法：node scripts/check-version.mjs [--set 1.2.1]
import { readFileSync, writeFileSync } from 'node:fs'
const set = process.argv.includes('--set') ? process.argv[process.argv.indexOf('--set') + 1] : null
const pkg = JSON.parse(readFileSync('package.json', 'utf8'))
const conf = JSON.parse(readFileSync('src-tauri/tauri.conf.json', 'utf8'))
let cargo = readFileSync('src-tauri/Cargo.toml', 'utf8')
const cv = /^version\s*=\s*"([^"]+)"/m.exec(cargo)?.[1]
if (set) {
  if (!/^\d+\.\d+\.\d+$/.test(set)) { console.error('版本号格式应为 x.y.z'); process.exit(2) }
  pkg.version = set; conf.version = set
  cargo = cargo.replace(/^version\s*=\s*"[^"]+"/m, `version = "${set}"`)
  writeFileSync('package.json', JSON.stringify(pkg, null, 2) + '\n')
  writeFileSync('src-tauri/tauri.conf.json', JSON.stringify(conf, null, 2) + '\n')
  writeFileSync('src-tauri/Cargo.toml', cargo)
  console.log('已统一为 ' + set)
  process.exit(0)
}
const all = { 'package.json': pkg.version, 'tauri.conf.json': conf.version, 'Cargo.toml': cv }
if (new Set(Object.values(all)).size !== 1) { console.error('版本号不一致：' + JSON.stringify(all)); process.exit(1) }
console.log('版本号一致：' + pkg.version)
