/// <reference types="vitest/config" />
import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import { fileURLToPath, URL } from 'node:url'
import { readFileSync, existsSync, writeFileSync, readdirSync } from 'node:fs'
import { join } from 'node:path'

/** 构建时把实际打进包的第三方依赖及其许可证全文写到 web_dist/THIRD_PARTY_LICENSES.txt（LICENSES.txt 第 9 节引用） */
function thirdPartyLicenses(outDir: string) {
  return {
    name: 'aims-third-party-licenses',
    apply: 'build' as const,
    closeBundle() {
      const pkg = JSON.parse(readFileSync('package.json', 'utf8'))
      const out: string[] = ['AIMS Web UI - third-party components bundled in web_dist/assets', '']
      for (const name of Object.keys(pkg.dependencies ?? {}).sort()) {
        const dir = join('node_modules', name)
        if (!existsSync(dir)) continue
        const meta = JSON.parse(readFileSync(join(dir, 'package.json'), 'utf8'))
        const lic = readdirSync(dir).find(f => /^(licen[cs]e|copying)(\.|$)/i.test(f))
        out.push('='.repeat(78), `${name} ${meta.version}  (${meta.license ?? 'see below'})`, '='.repeat(78))
        out.push(lic ? readFileSync(join(dir, lic), 'utf8').trim() : '(no license file shipped in the package)', '')
      }
      writeFileSync(join(outDir, 'THIRD_PARTY_LICENSES.txt'), out.join('\n'))
    },
  }
}

// 构建产物输出到 ../web_dist，由 FastAPI 以静态文件提供（替代 frontend.html）
// 两种构建：
//  - 默认：给 FastAPI 托管，挂在 /app/，产物 ../web_dist（随后端安装包分发）
//  - --mode tauri：给桌面/安卓客户端，根路径 /，产物 dist-tauri（打进 Tauri 安装包）
export default defineConfig(({ mode }) => {
  const tauri = mode === 'tauri'
  const outDir = tauri ? 'dist-tauri' : '../web_dist'
  return {
  plugins: [vue(), thirdPartyLicenses(outDir)],
  base: tauri ? '/' : '/app/',
  // Tauri dev：固定端口，不清屏，好看 Rust 日志
  clearScreen: !tauri,
  resolve: { alias: { '@': fileURLToPath(new URL('./src', import.meta.url)) } },
  server: {
    port: 5173,
    strictPort: true,
    proxy: { '/api': { target: 'http://127.0.0.1:8000', changeOrigin: true } },
  },
  build: {
    outDir, emptyOutDir: true, target: tauri ? ['es2021', 'chrome105', 'safari15'] : 'es2020',
    // 拆出大依赖，入口包从 ~1.2MB 降下来；改依赖版本时这些块的哈希不变，缓存命中更好
    rollupOptions: {
      output: {
        manualChunks(id: string) {
          if (!id.includes('node_modules')) return
          // element-plus 整包 ~940KB：图标单独一块；组件按“表格/表单/弹层/其它”拆，单块都在 500KB 以内（测试报告 IND-02）
          if (id.includes('@element-plus/icons-vue')) return 'ep-icons'
          if (id.includes('element-plus')) {
            if (/[\\/]components[\\/](table|table-v2|pagination|tree|tree-select|virtual-list)[\\/]/.test(id)) return 'ep-table'
            if (/[\\/]components[\\/](date-picker|time-picker|time-select|calendar|color-picker|cascader|select|select-v2|input-number|slider|upload|transfer)[\\/]/.test(id)) return 'ep-form'
            if (/[\\/]components[\\/](dialog|drawer|message|message-box|notification|popover|tooltip|popper|dropdown|overlay|loading)[\\/]/.test(id)) return 'ep-overlay'
            return 'element-plus'
          }
          if (id.includes('chart.js') || id.includes('chartjs-adapter') || id.includes('date-fns')) return 'charts'
          if (id.includes('@tauri-apps')) return 'tauri'
          if (/[\\/]node_modules[\\/](vue|@vue|vue-router|pinia|vue-i18n|@intlify)[\\/]/.test(id)) return 'vue'
        },
      },
    },
    chunkSizeWarningLimit: 600,
  },
  test: { environment: 'jsdom', include: ['tests/**/*.spec.ts'] },
  }
})
