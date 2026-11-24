<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { http } from '@/services/http';

/**
 * 仪表盘只读样板页（阶段 D 第一期）。
 * 数据来源与旧界面 frontend_src/js/08-dashboard.js 完全一致：
 *   GET /dashboard/stats、GET /dashboard/health-overview、GET /devices?limit=200
 */
interface DashboardStats {
  total_devices: number;
  online_devices: number;
  warning_devices: number;
  fault_devices: number;
  alarms_today: number;
  open_work_orders: number;
}

interface DeviceHealthPoint {
  device_code: string;
  health_score: number;
  status: string;
}

interface DeviceRow {
  id: number;
  device_code?: string;
  name: string;
  model_id?: number | null;
  protocol?: string | null;
  status?: string | null;
  health_score?: number | null;
  location?: string | null;
}

const stats = ref<DashboardStats | null>(null);
const health = ref<DeviceHealthPoint[]>([]);
const devices = ref<DeviceRow[]>([]);
const error = ref('');
const loading = ref(true);

const statusCounts = computed(() => {
  const counts: Record<string, number> = { online: 0, warning: 0, fault: 0, offline: 0 };
  for (const h of health.value) {
    counts[h.status] = (counts[h.status] ?? 0) + 1;
  }
  return counts;
});

const statusBars = computed(() => {
  const total = Math.max(health.value.length, 1);
  return [
    { key: 'online', label: '在线', color: '#52c41a', value: statusCounts.value.online ?? 0 },
    { key: 'warning', label: '警告', color: '#faad14', value: statusCounts.value.warning ?? 0 },
    { key: 'fault', label: '故障', color: '#f5222d', value: statusCounts.value.fault ?? 0 },
    { key: 'offline', label: '离线', color: '#888888', value: statusCounts.value.offline ?? 0 },
  ].map((b) => ({ ...b, pct: Math.round((b.value / total) * 100) }));
});

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const [s, h, d] = await Promise.all([
      http.get('/dashboard/stats') as Promise<DashboardStats>,
      http.get('/dashboard/health-overview') as Promise<DeviceHealthPoint[]>,
      http.get('/devices', { params: { limit: 200 } }) as Promise<DeviceRow[]>,
    ]);
    stats.value = s;
    health.value = Array.isArray(h) ? h : [];
    devices.value = Array.isArray(d) ? d : [];
  } catch (e) {
    error.value = e instanceof Error ? e.message : '数据加载失败';
  } finally {
    loading.value = false;
  }
}

onMounted(load);
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>仪表盘</h2>
      <div>
        <!-- v-permission 样例：无 device.write 权限时此按钮不渲染；设备模块已于第二期迁移，跳设备页新增 -->
        <button v-permission="'device.write'" class="btn btn-primary" @click="$router.push('/dev')">新增设备</button>
        <button class="btn" @click="load">刷新</button>
      </div>
    </div>

    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>

    <template v-else>
      <div class="kpi-grid">
        <div class="kpi"><span>设备总数</span><strong>{{ stats?.total_devices ?? 0 }}</strong></div>
        <div class="kpi"><span>在线</span><strong>{{ stats?.online_devices ?? 0 }}</strong></div>
        <div class="kpi"><span>警告</span><strong>{{ stats?.warning_devices ?? 0 }}</strong></div>
        <div class="kpi"><span>故障</span><strong>{{ stats?.fault_devices ?? 0 }}</strong></div>
        <div class="kpi"><span>今日报警</span><strong>{{ stats?.alarms_today ?? 0 }}</strong></div>
        <div class="kpi"><span>未结工单</span><strong>{{ stats?.open_work_orders ?? 0 }}</strong></div>
      </div>

      <h3>设备健康分布</h3>
      <div class="bars">
        <div v-for="b in statusBars" :key="b.key" class="bar-row">
          <span class="bar-label">{{ b.label }}</span>
          <div class="bar-track"><div class="bar-fill" :style="{ width: `${b.pct}%`, background: b.color }"></div></div>
          <span class="bar-value">{{ b.value }}（{{ b.pct }}%）</span>
        </div>
      </div>

      <h3>设备概览</h3>
      <table class="table">
        <thead>
          <tr><th>编号</th><th>名称</th><th>协议</th><th>状态</th><th>健康分</th><th>位置</th></tr>
        </thead>
        <tbody>
          <tr v-for="d in devices" :key="d.id">
            <td>{{ d.device_code || `DEV-${d.id}` }}</td>
            <td>{{ d.name }}</td>
            <td>{{ d.protocol || '-' }}</td>
            <td>{{ d.status || 'offline' }}</td>
            <td>{{ Math.round(d.health_score ?? 0) }}%</td>
            <td>{{ d.location || '-' }}</td>
          </tr>
          <tr v-if="devices.length === 0"><td colspan="6" class="muted">暂无设备</td></tr>
        </tbody>
      </table>
    </template>
  </section>
</template>
