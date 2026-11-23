<script setup lang="ts">
import { ref } from 'vue';
import { TOKEN_KEY } from '@/services/http';
import { downloadJson } from '@/modules/shared/format';

/**
 * 功能测试面板（阶段 D 第五期，对应旧 sys「Function Test」页签）。
 * 在页面里直接跑：可用测试账号登录（令牌只放内存、用完即丢，不影响页面登录态）
 * 或用当前登录态；只发 GET，不改数据。连通性逐个打各页面的数据接口
 * （403/404 记 skip），稳定性对成功接口做并发压测统计错误率与 P50/P95/P99，
 * 最后再测一次 /health。接口清单与旧 ST_ENDPOINTS 一致。
 */

const ST_ENDPOINTS: [string, string][] = [
  ['基础', '/auth/me'], ['基础', '/system/settings'], ['基础', '/system/advanced'],
  ['仪表盘', '/dashboard/stats'], ['仪表盘', '/dashboard/health-overview'],
  ['设备', '/devices?limit=20'], ['网关', '/gateways?limit=20'], ['通讯', '/communication/sync-status'],
  ['报警', '/alarms?limit=20'], ['报警', '/alarms/stats'], ['报警', '/alarms/rules'], ['报警', '/alarms/shelves'],
  ['报警', '/alarms/maintenance-windows'], ['数据', '/measurements/imports'], ['数据分析', '/analysis/datasets'],
  ['AI', '/ai/models'], ['AI', '/ai/engine'], ['AI', '/ai/cores'], ['AI', '/ai/feedback/stats'],
  ['知识库', '/knowledge/documents'], ['模板', '/templates/categories'], ['维护', '/maintenance/work-orders'],
  ['维护', '/maintenance/spare-parts'], ['维护', '/maintenance/windows'], ['资产', '/assets'],
  ['实验室', '/lab/samples'], ['实验室', '/lab/data-coverage'], ['标定', '/calibration/due'],
  ['云数据', '/external/sources'], ['系统', '/system/components'], ['系统', '/system/users'],
  ['系统', '/system/audit-logs?limit=5'],
];

interface StResult {
  cat: string;
  name: string;
  res: 'pass' | 'fail' | 'skip';
  detail: string;
}

const testUser = ref('admin');
const testPw = ref('admin');
const useSession = ref(false);
const doConn = ref(true);
const doStab = ref(true);
const conc = ref(10);
const rounds = ref(3);

const running = ref(false);
const stopFlag = ref(false);
const results = ref<StResult[]>([]);
const summary = ref('');
const summaryKind = ref<'normal' | 'warning' | 'critical'>('normal');
let testToken: string | null = null;
let startedAt = 0;

function add(cat: string, name: string, res: StResult['res'], detail = ''): void {
  results.value = [...results.value, { cat, name, res, detail }];
}

function setSummary(text: string, kind: typeof summaryKind.value = 'normal'): void {
  summary.value = text;
  summaryKind.value = kind;
}

async function healthCheck(): Promise<{ ok: boolean; status?: number; msg?: string; ms: number }> {
  const t0 = Date.now();
  try {
    const r = await fetch('/health', { cache: 'no-store' });
    return { ok: r.ok, status: r.status, msg: r.ok ? '' : `HTTP ${r.status}`, ms: Date.now() - t0 };
  } catch (e) {
    return { ok: false, msg: e instanceof Error ? e.message : String(e), ms: Date.now() - t0 };
  }
}

async function testLogin(): Promise<{ ok: boolean; user?: string; mustChange?: boolean; status?: number; retry?: number; msg?: string }> {
  const u = testUser.value.trim() || 'admin';
  try {
    const r = await fetch('/api/v1/auth/login', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: u, password: testPw.value }),
    });
    const b = (await r.json().catch(() => ({}))) as { access_token?: string; must_change_password?: boolean };
    if (r.ok && b.access_token) {
      testToken = b.access_token;
      return { ok: true, user: u, mustChange: Boolean(b.must_change_password) };
    }
    return { ok: false, status: r.status, retry: parseInt(r.headers.get('Retry-After') ?? '', 10) || 0 };
  } catch (e) {
    return { ok: false, msg: e instanceof Error ? e.message : String(e) };
  }
}

async function timedGet(path: string): Promise<{ ok: boolean; ms: number; status?: number; msg?: string }> {
  const t0 = performance.now();
  const token = testToken ?? sessionStorage.getItem(TOKEN_KEY);
  const ctl = new AbortController();
  const timer = setTimeout(() => ctl.abort(), 15000);
  try {
    const r = await fetch(`/api/v1${path}`, {
      headers: token ? { Authorization: `Bearer ${token}` } : {},
      signal: ctl.signal,
    });
    clearTimeout(timer);
    const ms = Math.round(performance.now() - t0);
    if (r.ok) return { ok: true, ms };
    const b = (await r.json().catch(() => ({}))) as { detail?: unknown };
    return { ok: false, ms, status: r.status, msg: typeof b.detail === 'string' ? b.detail : `HTTP ${r.status}` };
  } catch (e) {
    clearTimeout(timer);
    return { ok: false, ms: Math.round(performance.now() - t0), msg: e instanceof Error ? e.message : String(e) };
  }
}

function stop(): void {
  if (running.value) {
    stopFlag.value = true;
    setSummary('已停止', 'warning');
  }
}

async function run(): Promise<void> {
  if (running.value) return;
  if (useSession.value && !sessionStorage.getItem(TOKEN_KEY)) {
    setSummary('请先登录，或取消「用当前登录态」。', 'warning');
    return;
  }
  const concurrency = Math.max(1, Math.min(50, Math.round(conc.value) || 10));
  const roundCount = Math.max(1, Math.min(20, Math.round(rounds.value) || 3));
  running.value = true;
  stopFlag.value = false;
  results.value = [];
  testToken = null;
  startedAt = Date.now();
  setSummary('运行中…');

  const okPaths: string[] = [];

  const h = await healthCheck();
  add('基础', 'GET /health', h.ok ? 'pass' : 'fail', h.ok ? `${h.ms} ms` : String(h.status ?? h.msg ?? ''));
  if (!useSession.value && !stopFlag.value) {
    const l = await testLogin();
    if (l.ok && l.mustChange) {
      stopFlag.value = true;
      add('基础', '测试账号', 'fail', '测试账号仍需先改密码，无法继续');
    } else if (l.ok) {
      add('基础', '测试账号', 'pass', `已登录：${l.user}`);
    } else {
      stopFlag.value = true;
      add(
        '基础', '测试账号', 'fail',
        l.status === 429 ? `登录被锁定，约 ${l.retry || 900} 秒后重试` : l.status === 401 ? '用户名或密码不对' : `${l.status ?? ''} ${l.msg ?? ''}`,
      );
    }
  }

  if (doConn.value) {
    for (let i = 0; i < ST_ENDPOINTS.length; i++) {
      if (stopFlag.value) break;
      const [cat, path] = ST_ENDPOINTS[i];
      setSummary(`运行中 ${i + 1}/${ST_ENDPOINTS.length}…`);
      const r = await timedGet(path);
      if (r.ok) {
        okPaths.push(path);
        add('连通性', `${cat} GET ${path}`, 'pass', `${r.ms} ms${r.ms > 2000 ? '（偏慢）' : ''}`);
      } else if (r.status === 403 || r.status === 404) {
        add('连通性', `${cat} GET ${path}`, 'skip', `${r.status} ${r.msg ?? ''}`);
      } else {
        add('连通性', `${cat} GET ${path}`, 'fail', `${r.status ?? ''} ${r.msg ?? ''}`);
      }
    }
  }

  if (doStab.value && !stopFlag.value) {
    const targets = okPaths.length ? okPaths : ['/auth/me', '/dashboard/stats'];
    const queue: string[] = [];
    for (let k = 0; k < roundCount; k++) queue.push(...targets);
    const lat: number[] = [];
    let errs = 0;
    let done = 0;
    const total = queue.length;
    const t0 = Date.now();
    const worker = async (): Promise<void> => {
      while (!stopFlag.value && queue.length) {
        const p = queue.shift()!;
        const r = await timedGet(p);
        done++;
        lat.push(r.ms);
        if (!r.ok && r.status !== 429) errs++;
        if (done % 10 === 0) setSummary(`运行中 ${done}/${total}…`);
      }
    };
    await Promise.all(Array.from({ length: concurrency }, () => worker()));
    if (lat.length) {
      lat.sort((a, b) => a - b);
      const q = (x: number) => lat[Math.min(lat.length - 1, Math.floor(lat.length * x))];
      const rate = errs / lat.length;
      const secs = (Date.now() - t0) / 1000;
      add('稳定性', `${lat.length} 请求 / ${concurrency} 并发`, rate <= 0.01 ? 'pass' : 'fail',
        `错误率 ${(rate * 100).toFixed(1)}%，吞吐 ${(lat.length / secs).toFixed(1)} req/s`);
      add('稳定性', 'P50 / P95 / P99', q(0.95) <= 2000 ? 'pass' : 'fail', `${q(0.5)} / ${q(0.95)} / ${q(0.99)} ms`);
      const h2 = await healthCheck();
      add('稳定性', '压测后 /health', h2.ok ? 'pass' : 'fail', h2.ok ? `${h2.ms} ms` : String(h2.status ?? h2.msg ?? ''));
    }
  }

  running.value = false;
  testToken = null;
  if (stopFlag.value) {
    setSummary('已停止', 'warning');
    return;
  }
  let p = 0;
  let f = 0;
  let s = 0;
  for (const r of results.value) {
    if (r.res === 'pass') p++;
    else if (r.res === 'skip') s++;
    else f++;
  }
  setSummary(`完成：通过 ${p}，失败 ${f}，跳过 ${s}，耗时 ${((Date.now() - startedAt) / 1000).toFixed(1)} 秒`, f ? 'critical' : 'normal');
}

function exportReport(): void {
  if (!results.value.length) {
    setSummary('还没有结果可导出。', 'warning');
    return;
  }
  downloadJson(
    { tool: 'AIMS 页面功能测试', at: new Date().toISOString(), page: location.origin, results: results.value },
    `aims-function-test-${new Date().toISOString().slice(0, 19).replace(/[:T]/g, '-')}.json`,
  );
}

function resColor(r: StResult['res']): string {
  return r === 'pass' ? '#52c41a' : r === 'skip' ? '#d48806' : '#f5222d';
}
</script>

<template>
  <div>
    <h3>功能测试</h3>
    <p class="muted">
      在本页直接跑。用测试账号登录（默认 admin / admin，可改）或用当前登录态。不需要后端设置；只读：除登录外只发 GET 请求，不改数据。
    </p>
    <div class="toolbar">
      <label class="check-label">测试账号<input v-model="testUser" class="input" style="width: 110px" /></label>
      <label class="check-label">密码<input v-model="testPw" class="input" type="password" style="width: 110px" /></label>
      <label class="check-label"><input v-model="useSession" type="checkbox" /> 改用当前页面登录态</label>
    </div>
    <div class="toolbar">
      <label class="check-label"><input v-model="doConn" type="checkbox" /> 连通性（每个页面的数据接口）</label>
      <label class="check-label"><input v-model="doStab" type="checkbox" /> 稳定性（并发压测）</label>
      <label class="check-label">并发<input v-model.number="conc" class="input" type="number" min="1" max="50" style="width: 60px" /></label>
      <label class="check-label">轮次<input v-model.number="rounds" class="input" type="number" min="1" max="20" style="width: 60px" /></label>
      <button class="btn btn-primary" :disabled="running" @click="run">运行测试</button>
      <button class="btn" @click="stop">停止</button>
      <button class="btn" @click="exportReport">导出报告</button>
    </div>
    <div v-if="summary" class="alert-item" :class="`alert-${summaryKind}`">{{ summary }}</div>
    <table class="table">
      <thead><tr><th>类型</th><th>检查项</th><th>结果</th><th>详情</th></tr></thead>
      <tbody>
        <tr v-for="(r, i) in results" :key="i">
          <td>{{ r.cat }}</td>
          <td class="cell-msg">{{ r.name }}</td>
          <td :style="{ color: resColor(r.res), fontWeight: '600' }">{{ r.res === 'pass' ? '通过' : r.res === 'skip' ? '跳过' : '失败' }}</td>
          <td class="cell-msg">{{ r.detail }}</td>
        </tr>
        <tr v-if="results.length === 0"><td colspan="4" class="muted">尚未运行</td></tr>
      </tbody>
    </table>
  </div>
</template>
