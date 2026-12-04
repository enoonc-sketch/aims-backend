// 安卓 9+ 默认禁止明文 HTTP。AIMS 服务器在内网通常是 http://192.168.x.x:8000，
// 所以在 tauri android init 生成的工程里打开 usesCleartextTraffic（仅影响本 App）。
// 有 HTTPS（例如 Caddy/Nginx 反代）的现场可以不跑这个脚本。
import { readFileSync, writeFileSync, existsSync } from 'node:fs'

const manifest = 'src-tauri/gen/android/app/src/main/AndroidManifest.xml'
if (!existsSync(manifest)) {
  console.error('未找到 ' + manifest + '：先运行 npx tauri android init')
  process.exit(1)
}
let xml = readFileSync(manifest, 'utf8')
if (!xml.includes('usesCleartextTraffic')) {
  xml = xml.replace('<application', '<application android:usesCleartextTraffic="true"')
  writeFileSync(manifest, xml)
  console.log('已开启 usesCleartextTraffic')
} else {
  console.log('usesCleartextTraffic 已存在，跳过')
}
