import { fileURLToPath, URL } from 'node:url'

import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
import vueJsx from '@vitejs/plugin-vue-jsx'
import vueDevTools from 'vite-plugin-vue-devtools'

// 后端（Drogon）地址，dev / preview 时把 /api 代理过去，避免跨域。
// 用 O431_BACKEND 覆盖（边缘服务器部署，或本机 loopback 不可用时）。
const backend = process.env.O431_BACKEND ?? 'http://127.0.0.1:5555'

const proxy = {
  '/api': {
    target: backend,
    changeOrigin: true,
    ws: true,          // 支持 /api/camera/live 的 WebSocket
  },
}

// Vite 默认只允许 localhost 访问。通过域名 / 隧道访问时，
// 需要把域名加入白名单；以 "." 开头可同时放行该域及其所有子域。
const allowedHosts = ['.o431.dpdns.org']

// https://vite.dev/config/
export default defineConfig({
  plugins: [vue(), vueJsx(), vueDevTools()],
  resolve: {
    alias: {
      '@': fileURLToPath(new URL('./src', import.meta.url)),
    },
  },
  server: {
    host: true, // 监听 0.0.0.0，允许局域网 / 隧道访问
    port: 5173,
    allowedHosts,
    proxy,
  },
  preview: {
    host: true,
    port: 4173,
    allowedHosts,
    proxy,
  },
})
