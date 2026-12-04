// 有 ANDROID_KEYSTORE_BASE64 时写入 keystore.properties，让 release 包用正式签名；
// 没有就什么都不做（Tauri 会出 debug 签名的 APK，可直接装机测试，但不能上应用商店）。
import { writeFileSync, readFileSync, existsSync } from 'node:fs'

const b64 = process.env.ANDROID_KEYSTORE_BASE64
if (!b64) { console.log('未配置 ANDROID_KEYSTORE_BASE64：使用 debug 签名'); process.exit(0) }
const dir = 'src-tauri/gen/android'
writeFileSync(dir + '/release.keystore', Buffer.from(b64, 'base64'))
writeFileSync(dir + '/keystore.properties',
  `storeFile=../release.keystore\nstorePassword=${process.env.ANDROID_KEY_PASSWORD}\nkeyAlias=${process.env.ANDROID_KEY_ALIAS}\nkeyPassword=${process.env.ANDROID_KEY_PASSWORD}\n`)

const gradle = dir + '/app/build.gradle.kts'
if (existsSync(gradle)) {
  let g = readFileSync(gradle, 'utf8')
  if (!g.includes('keystore.properties')) {
    g = g.replace('android {', `import java.util.Properties
import java.io.FileInputStream

android {
    signingConfigs {
        create("release") {
            val p = Properties().apply { load(FileInputStream(rootProject.file("keystore.properties"))) }
            storeFile = file(p["storeFile"] as String)
            storePassword = p["storePassword"] as String
            keyAlias = p["keyAlias"] as String
            keyPassword = p["keyPassword"] as String
        }
    }`)
    g = g.replace(/getByName\("release"\)\s*\{/, 'getByName("release") {\n            signingConfig = signingConfigs.getByName("release")')
    writeFileSync(gradle, g)
  }
}
console.log('已配置 release 签名')
