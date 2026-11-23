<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import { errMsg } from '@/modules/shared/format';

/**
 * 后台组件面板（阶段 D 第五期，对应旧 sys「Components」页签）。
 * GET /system/components（登录可读，首次采集目录占用可能数秒，超时放宽 20s）→
 * 应用/Python/平台 + 组件表（名称/版本/类别/状态/许可证/路径）+ 目录占用。
 */

interface ComponentRow {
  name: string;
  version?: string | null;
  category?: string | null;
  status?: string | null;
  license?: string | null;
  path?: string | null;
}

interface ComponentsResult {
  app_version: string;
  python_version: string;
  platform: string;
  components: ComponentRow[];
  disk_usage?: Record<string, number | null>;
}

const data = ref<ComponentsResult | null>(null);
const loading = ref(true);
const error = ref('');

function isOk(status?: string | null): boolean {
  return status === 'running' || status === 'enabled' || status === 'installed';
}

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    data.value = (await http.get('/system/components', { timeout: 20000 })) as ComponentsResult;
  } catch (e) {
    error.value = errMsg(e, '组件信息加载失败');
  } finally {
    loading.value = false;
  }
}

onMounted(() => void load());
</script>

<template>
  <div>
    <h3>后台组件（真实采集，不支持项如实显示）</h3>
    <div class="toolbar"><button class="btn" @click="load">刷新</button></div>
    <p v-if="loading" class="muted">加载中…（首次统计目录占用可能需要数秒）</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>
    <div v-else-if="data">
      <p class="muted">应用 {{ data.app_version }} · Python {{ data.python_version }} · {{ data.platform }}</p>
      <table class="table">
        <thead><tr><th>组件</th><th>版本</th><th>类别</th><th>状态</th><th>许可证</th><th>路径</th></tr></thead>
        <tbody>
          <tr v-for="(c, i) in data.components" :key="i">
            <td>{{ c.name }}</td>
            <td>{{ c.version || '-' }}</td>
            <td>{{ c.category || '-' }}</td>
            <td><span class="tag" :class="isOk(c.status) ? 'tag-g' : 'tag-w'">{{ c.status || '-' }}</span></td>
            <td>{{ c.license || '-' }}</td>
            <td class="cell-msg" style="font-size: 12px; color: #888">{{ c.path || '-' }}</td>
          </tr>
        </tbody>
      </table>
      <p v-if="data.disk_usage" class="muted" style="margin-top: 8px">
        目录占用 — {{ Object.entries(data.disk_usage).map(([k, v]) => `${k}: ${v == null ? '不可用' : `${v} MB`}`).join(' · ') }}
      </p>
    </div>
  </div>
</template>
