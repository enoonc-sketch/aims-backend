import { fileURLToPath, URL } from 'node:url';
import { defineConfig } from 'vite';
import vue from '@vitejs/plugin-vue';

// 后端把构建产物挂在 /ui 下（见 app/main.py 双挂载），所以 base 必须是 /ui/，
// 产物里的资源地址会是 /ui/assets/*，与后端静态挂载对齐。
// 开发模式下 Vite 跑 5173，把 /api 代理到本地后端 8000。
export default defineConfig({
  base: '/ui/',
  plugins: [vue()],
  resolve: {
    alias: {
      '@': fileURLToPath(new URL('./src', import.meta.url)),
    },
  },
  server: {
    port: 5173,
    proxy: {
      '/api': { target: 'http://127.0.0.1:8000', changeOrigin: true },
      '/health': { target: 'http://127.0.0.1:8000', changeOrigin: true },
    },
  },
});
