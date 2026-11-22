// 打正式客户端包前的检查（build-client / CI 会调用）：
//  1. 三处版本号一致
//  2. updater 公钥不是占位符（否则装出去的客户端永远无法自动更新，而且事后补不回来）
//  3. 设置了签名私钥（否则不会生成 .sig，发布脚本也发不出去）
// 本地调试可加 --allow-unsigned 跳过 2、3。
import { readFileSync } from 'node:fs'
import { execFileSync } from 'node:child_process'

const allowUnsigned = process.argv.includes('--allow-unsigned')
execFileSync(process.execPath, ['scripts/check-version.mjs'], { stdio: 'inherit' })
const conf = JSON.parse(readFileSync('src-tauri/tauri.conf.json', 'utf8'))
const key = conf.plugins?.updater?.pubkey ?? ''
const problems = []
if (!key || key.startsWith('REPLACE_')) problems.push('src-tauri/tauri.conf.json 的 plugins.updater.pubkey 还是占位符：先运行 npm run signer:generate，把公钥内容填进去')
if (!process.env.TAURI_SIGNING_PRIVATE_KEY) problems.push('没有设置环境变量 TAURI_SIGNING_PRIVATE_KEY（签名私钥），不会生成更新包签名')
if (problems.length && !allowUnsigned) {
  console.error('\n不能打正式包：\n  - ' + problems.join('\n  - ') + '\n\n只是本地试装可以用 --allow-unsigned（这样装出的客户端不能自动更新）')
  process.exit(1)
}
if (problems.length) console.warn('⚠ 未签名构建：' + problems.join('；'))
