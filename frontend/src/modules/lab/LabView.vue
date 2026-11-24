<script setup lang="ts">
import { computed, onMounted, ref } from 'vue';
import { useRouter } from 'vue-router';
import { http } from '@/services/http';
import { useAuthStore } from '@/app/state/auth.store';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { downloadTemplate, errMsg, fmtDate, fmtNum, fmtTime } from '@/modules/shared/format';

/**
 * 实验室模块（阶段 D 第五期）。
 * 旧页面 lab 三个页签（js/12-ai-studio/03-rag-and-lab.js + 04-cert-and-chat.js）：
 * - Correlation：设备+组分+窗口±分钟（1–1440）+聚合（mean/median/nearest），
 *   可选验收标准（min_pairs/min_r2/max_mape_pct/max_abs_bias_pct/valid_days）；
 *   「Compare」POST /lab/analysis-compare（lab.write，60s）→ 统计卡
 *   （pairs/R²/slope/intercept/bias/bias%/MAPE/RMSE/LoA）+ 散点图（y=x 虚线 +
 *   回归线）+ 配对表 + 未匹配列表；「AI Certify」POST /lab/certify（lab.write，
 *   180s）→ 认证结论（status/score/逐项 checks/valid_until/叙述/免责声明），
 *   failed/conditional 时可一键建标定工单（旧页按角色 maintainer/admin 显隐；
 *   Vue 版按后端实际校验的 maintenance.create 显隐，标定类工单后端另查
 *   calibration.write，见报告差异说明）。
 * - Comparison：GET /lab/certifications?latest=true&limit=200 最新认证表 +
 *   详情 + 重新认证（切回 Correlation 页签预填并重跑 certify）。
 * - 批量导入：模板 + POST /lab/samples/import（lab.write）+ 样本表
 *   （GET /lab/samples?limit=100）。本期按后端接口补齐：手动新增样本
 *   （POST /lab/samples）、删除样本（DELETE /lab/samples/{id}）。
 */

const auth = useAuthStore();
const router = useRouter();

const tab = ref<'corr' | 'compare' | 'import'>('corr');

// ---------- Correlation ----------
interface LabPair {
  sample_id?: number | null;
  sample_no?: string | null;
  sampled_at?: string | null;
  lab: number;
  online: number;
  n_points: number;
  nearest_delta_min: number;
  diff: number;
  diff_pct?: number | null;
}

interface LabCheck {
  code: string;
  ok: boolean;
  hard: boolean;
  zh: string;
  en: string;
}

interface LabCompareResult {
  device_id: number;
  device_code: string;
  component_name: string;
  window_minutes: number;
  aggregate: string;
  sample_count: number;
  pairs: LabPair[];
  unmatched: { sample_id?: number | null; sample_no?: string | null; reason: string }[];
  stats: Record<string, number | null>;
}

interface LabCertifyResult extends LabCompareResult {
  status: string;
  score: number;
  checks: LabCheck[];
  disclaimer: Record<string, string>;
  narrative: string;
  generated_by: string;
  notes: string[];
  certification_id?: number | null;
  valid_until?: string | null;
}

const deviceId = ref<number | null>(null);
const component = ref('');
const windowMin = ref(30);
const aggregate = ref('mean');
const crit = ref({ min_pairs: '', min_r2: '', max_mape_pct: '', max_abs_bias_pct: '', valid_days: '' });

const running = ref(false);
const compare = ref<LabCompareResult | null>(null);
const cert = ref<LabCertifyResult | null>(null);
const corrError = ref('');
const woMsg = ref('');
const woBusy = ref(false);

function buildBody(withCriteria: boolean): Record<string, unknown> | null {
  corrError.value = '';
  if (deviceId.value == null) {
    corrError.value = '请先选择一台来自数据库的设备';
    return null;
  }
  if (!component.value) {
    corrError.value = '请选择组分';
    return null;
  }
  const body: Record<string, unknown> = {
    device_id: deviceId.value,
    component_name: component.value,
    window_minutes: Math.max(1, Math.min(1440, windowMin.value || 30)),
    aggregate: aggregate.value,
    lang: 'zh',
  };
  if (withCriteria) {
    const c: Record<string, number> = {};
    const num = (v: string): number | null => {
      const n = parseFloat(v);
      return Number.isNaN(n) ? null : n;
    };
    const mp = num(crit.value.min_pairs);
    const r2 = num(crit.value.min_r2);
    const mape = num(crit.value.max_mape_pct);
    const bias = num(crit.value.max_abs_bias_pct);
    const vd = num(crit.value.valid_days);
    if (mp != null) c.min_pairs = Math.round(mp);
    if (r2 != null) c.min_r2 = r2;
    if (mape != null) c.max_mape_pct = mape;
    if (bias != null) c.max_abs_bias_pct = bias;
    if (Object.keys(c).length) body.criteria = c;
    if (vd != null) body.valid_days = Math.max(1, Math.min(365, Math.round(vd)));
  }
  return body;
}

async function runCompare(): Promise<void> {
  const body = buildBody(false);
  if (!body) return;
  running.value = true;
  compare.value = null;
  cert.value = null;
  woMsg.value = '';
  try {
    compare.value = (await http.post('/lab/analysis-compare', body, { timeout: 60000 })) as LabCompareResult;
  } catch (e) {
    corrError.value = errMsg(e, '比对失败');
  } finally {
    running.value = false;
  }
}

async function runCertify(): Promise<void> {
  const body = buildBody(true);
  if (!body) return;
  running.value = true;
  compare.value = null;
  cert.value = null;
  woMsg.value = '';
  try {
    const r = (await http.post('/lab/certify', body, { timeout: 180000 })) as LabCertifyResult;
    compare.value = r;
    cert.value = r;
    if (r.certification_id) void loadCerts();
  } catch (e) {
    corrError.value = errMsg(e, '认证失败');
  } finally {
    running.value = false;
  }
}

async function createWorkOrder(): Promise<void> {
  const c = cert.value;
  if (!c || woBusy.value) return;
  woBusy.value = true;
  woMsg.value = '';
  try {
    const title = `[AI Cert] ${c.device_code} ${c.component_name}: ${c.status}`.slice(0, 190);
    const row = (await http.post('/maintenance/work-orders', {
      device_id: c.device_id,
      title,
      order_type: 'calibration',
      priority: c.status === 'failed' ? 'high' : 'medium',
    })) as { id: number };
    woMsg.value = `已创建标定工单 #${row.id}`;
  } catch (e) {
    woMsg.value = `建工单失败：${errMsg(e)}`;
  } finally {
    woBusy.value = false;
  }
}

const UNMATCHED_REASON: Record<string, string> = {
  no_data_in_window: '窗口内无在线数据',
  no_lab_value: '无化验值',
  no_time: '无采样时间',
};

// 散点图（与旧 labScatter 一致：380×300、y=x 虚线、绿色回归线）
const scatter = computed(() => {
  const r = compare.value;
  if (!r || r.pairs.length === 0) return null;
  const W = 380;
  const H = 300;
  const P = 44;
  const all: number[] = [];
  r.pairs.forEach((p) => all.push(p.lab, p.online));
  let lo = Math.min(...all);
  let hi = Math.max(...all);
  if (hi === lo) {
    hi += 1;
    lo -= 1;
  }
  const pad = (hi - lo) * 0.05;
  lo -= pad;
  hi += pad;
  const x = (v: number) => P + ((v - lo) / (hi - lo)) * (W - 2 * P);
  const y = (v: number) => H - P - ((v - lo) / (hi - lo)) * (H - 2 * P);
  const s = r.stats;
  const reg =
    s.slope != null && s.intercept != null
      ? { x1: x(lo), y1: y(Number(s.slope) * lo + Number(s.intercept)), x2: x(hi), y2: y(Number(s.slope) * hi + Number(s.intercept)) }
      : null;
  return {
    W,
    H,
    P,
    lo,
    hi,
    dots: r.pairs.map((p) => ({ cx: x(p.lab), cy: y(p.online), title: `${p.sample_no ?? ''}: ${p.lab} → ${p.online}` })),
    diag: { x1: x(lo), y1: y(lo), x2: x(hi), y2: y(hi) },
    reg,
  };
});

function statusLabel(s: string): string {
  return { certified: '已认证', conditional: '有条件通过', failed: '未通过', insufficient: '数据不足' }[s] || s;
}

// ---------- Comparison ----------
interface LabCertificationOut {
  id: number;
  device_id: number;
  device_code?: string | null;
  component_name: string;
  status: string;
  score?: number | null;
  sample_count: number;
  pair_count: number;
  r_squared?: number | null;
  bias_pct?: number | null;
  mape_pct?: number | null;
  narrative?: string | null;
  checks?: LabCheck[] | null;
  certified_at?: string | null;
  valid_until?: string | null;
  expired: boolean;
  disclaimer: Record<string, string>;
}

const certs = ref<LabCertificationOut[]>([]);
const certDetail = ref<LabCertificationOut | null>(null);
const certError = ref('');

async function loadCerts(): Promise<void> {
  certError.value = '';
  try {
    const rows = (await http.get('/lab/certifications', { params: { latest: true, limit: 200 } })) as LabCertificationOut[];
    certs.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    certError.value = errMsg(e, '认证列表加载失败');
  }
}

function recert(c: LabCertificationOut): void {
  tab.value = 'corr';
  deviceId.value = c.device_id;
  component.value = c.component_name;
  void runCertify();
}

// ---------- 批量导入 / 样本 ----------
interface LabSampleOut {
  id: number;
  device_id?: number | null;
  component_name?: string | null;
  sample_no?: string | null;
  lab_value?: number | null;
  online_value?: number | null;
  sampled_at?: string | null;
}

interface ImportResult {
  file_name: string;
  row_count: number;
  inserted: number;
  updated: number;
  skipped: number;
  status: string;
  warnings: string[];
}

const samples = ref<LabSampleOut[]>([]);
const sampleError = ref('');
const importStatus = ref('');
const fileInput = ref<HTMLInputElement | null>(null);
const sampleForm = ref({ sample_no: '', lab_value: '', online_value: '' });
const sampleDeviceId = ref<number | null>(null);
const sampleComponent = ref('');

async function loadSamples(): Promise<void> {
  sampleError.value = '';
  try {
    const rows = (await http.get('/lab/samples', { params: { limit: 100 } })) as LabSampleOut[];
    samples.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    sampleError.value = errMsg(e, '样本加载失败');
  }
}

async function uploadImport(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  importStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    const r = (await http.post('/lab/samples/import', fd)) as ImportResult;
    importStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，更新 ${r.updated}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await loadSamples();
  } catch (e) {
    importStatus.value = `导入失败：${errMsg(e)}`;
  }
}

async function addSample(): Promise<void> {
  sampleError.value = '';
  try {
    await http.post('/lab/samples', {
      device_id: sampleDeviceId.value,
      component_name: sampleComponent.value || null,
      sample_no: sampleForm.value.sample_no || null,
      lab_value: sampleForm.value.lab_value ? Number(sampleForm.value.lab_value) : null,
      online_value: sampleForm.value.online_value ? Number(sampleForm.value.online_value) : null,
    });
    sampleForm.value = { sample_no: '', lab_value: '', online_value: '' };
    await loadSamples();
  } catch (e) {
    sampleError.value = errMsg(e, '新增样本失败');
  }
}

async function removeSample(s: LabSampleOut): Promise<void> {
  if (!window.confirm(`删除样本 #${s.id}？`)) return;
  try {
    await http.delete(`/lab/samples/${s.id}`);
    await loadSamples();
  } catch (e) {
    sampleError.value = errMsg(e, '删除失败');
  }
}

function switchTab(t: typeof tab.value): void {
  tab.value = t;
  if (t === 'compare') void loadCerts();
  if (t === 'import') void loadSamples();
}

onMounted(() => {
  void loadCerts();
  void loadSamples();
});
</script>

<template>
  <section class="page">
    <h2>实验室</h2>
    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'corr' }" @click="switchTab('corr')">化验-在线比对</button>
      <button class="tab-btn" :class="{ active: tab === 'compare' }" @click="switchTab('compare')">认证总览</button>
      <button class="tab-btn" :class="{ active: tab === 'import' }" @click="switchTab('import')">批量导入</button>
    </div>

    <div v-if="tab === 'corr'">
      <p class="muted">把实验室化验值与采样时刻附近的在线分析数据配对，评估在线仪表的准确性；AI 认证按验收标准逐项判定并留档。</p>
      <div class="toolbar">
        <DeviceSelect v-model="deviceId" v-model:component="component" :component-allow-any="false" />
        <label class="check-label">窗口 ± 分钟<input v-model.number="windowMin" class="input" type="number" min="1" max="1440" style="width: 80px" /></label>
        <select v-model="aggregate" class="input" style="width: 110px">
          <option value="mean">mean</option>
          <option value="median">median</option>
          <option value="nearest">nearest</option>
        </select>
      </div>
      <details style="margin-bottom: 12px">
        <summary class="muted">验收标准（可选，留空用默认）</summary>
        <div class="toolbar" style="margin-top: 8px">
          <label class="check-label">最少配对数<input v-model="crit.min_pairs" class="input" type="number" placeholder="5" min="3" style="width: 80px" /></label>
          <label class="check-label">最小 R²<input v-model="crit.min_r2" class="input" type="number" placeholder="0.95" step="0.01" style="width: 80px" /></label>
          <label class="check-label">最大 MAPE %<input v-model="crit.max_mape_pct" class="input" type="number" placeholder="5" step="0.1" style="width: 80px" /></label>
          <label class="check-label">最大 |bias| %<input v-model="crit.max_abs_bias_pct" class="input" type="number" placeholder="3" step="0.1" style="width: 80px" /></label>
          <label class="check-label">有效期（天）<input v-model="crit.valid_days" class="input" type="number" placeholder="30" min="1" max="365" style="width: 80px" /></label>
        </div>
      </details>
      <div class="toolbar">
        <button v-permission="'lab.write'" class="btn btn-primary" :disabled="running" @click="runCompare">比对（分析数据）</button>
        <button v-permission="'lab.write'" class="btn" :disabled="running" @click="runCertify">AI 认证</button>
        <span v-if="running" class="muted">计算中…</span>
      </div>
      <p v-if="corrError" class="form-error">{{ corrError }}</p>

      <div v-if="compare">
        <div class="ai-meta">
          <b>{{ compare.device_code }}</b> · {{ compare.component_name }} · ±{{ compare.window_minutes }} min ·
          {{ compare.aggregate }} · 配对 {{ compare.pairs.length }}/{{ compare.sample_count }}
        </div>

        <div v-if="cert" class="panel" style="margin-top: 8px">
          <div class="ai-card-h">
            <span class="tag" :class="cert.status === 'certified' ? 'tag-g' : cert.status === 'failed' ? 'tag-r' : 'tag-w'">
              {{ statusLabel(cert.status) }}
            </span>
            <span>{{ Math.round(cert.score || 0) }}% 标准通过</span>
            <span v-if="cert.valid_until" class="muted">有效期至 {{ fmtDate(cert.valid_until) }}</span>
          </div>
          <div v-for="(x, i) in cert.checks" :key="i" class="ai-r" :class="x.ok ? 'ok' : 'no'" style="display: block">
            {{ x.ok ? '✓ ' : '✗ ' }}{{ x.zh }}<span v-if="x.hard" class="muted"> [必需]</span>
          </div>
          <div v-if="cert.narrative" style="white-space: pre-wrap; font-size: 13px; margin: 8px 0">{{ cert.narrative }}</div>
          <div class="muted">生成方式：{{ cert.generated_by }}</div>
          <div v-for="(n, i) in cert.notes" :key="i" class="muted">{{ n }}</div>
          <div v-if="cert.disclaimer?.zh" class="muted" style="margin-top: 8px">{{ cert.disclaimer.zh }}</div>
          <div
            v-if="(cert.status === 'failed' || cert.status === 'conditional') && auth.hasPermission('maintenance.create')"
            class="panel-actions"
          >
            <button class="btn btn-primary" :disabled="woBusy" @click="createWorkOrder">创建标定工单</button>
            <button v-if="woMsg.startsWith('已创建')" class="btn btn-link" @click="router.push('/maint')">打开维护页 ↗</button>
          </div>
          <p v-if="woMsg" class="muted">{{ woMsg }}</p>
        </div>

        <div v-if="Number(compare.stats.pairs) >= 2" class="kpi-grid" style="margin-top: 12px">
          <div class="kpi"><span>配对数</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.pairs, 0) }}</strong></div>
          <div class="kpi"><span>R²</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.r_squared) }}</strong></div>
          <div class="kpi"><span>斜率</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.slope) }}</strong></div>
          <div class="kpi"><span>截距</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.intercept) }}</strong></div>
          <div class="kpi"><span>偏差</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.bias) }}</strong></div>
          <div class="kpi"><span>偏差 %</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.bias_pct, 2) }}</strong></div>
          <div class="kpi"><span>MAPE %</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.mape_pct, 2) }}</strong></div>
          <div class="kpi"><span>RMSE</span><strong style="font-size: 18px">{{ fmtNum(compare.stats.rmse) }}</strong></div>
          <div class="kpi"><span>一致性界限</span><strong style="font-size: 14px">{{ fmtNum(compare.stats.loa_low, 3) }} … {{ fmtNum(compare.stats.loa_high, 3) }}</strong></div>
        </div>

        <svg v-if="scatter" class="ai-svg" :viewBox="`0 0 ${scatter.W} ${scatter.H}`" style="max-width: 380px; margin-top: 12px" role="img">
          <rect :x="scatter.P" :y="scatter.P" :width="scatter.W - 2 * scatter.P" :height="scatter.H - 2 * scatter.P" fill="none" stroke="#e8e8e8" />
          <line :x1="scatter.diag.x1" :y1="scatter.diag.y1" :x2="scatter.diag.x2" :y2="scatter.diag.y2" stroke="#bfbfbf" stroke-dasharray="4 3" />
          <line v-if="scatter.reg" :x1="scatter.reg.x1" :y1="scatter.reg.y1" :x2="scatter.reg.x2" :y2="scatter.reg.y2" stroke="#52c41a" stroke-width="1.5" />
          <circle v-for="(d, i) in scatter.dots" :key="i" :cx="d.cx" :cy="d.cy" r="4" fill="#1890ff" fill-opacity="0.75">
            <title>{{ d.title }}</title>
          </circle>
          <text :x="scatter.P" :y="scatter.H - 12" font-size="10" fill="#999">{{ scatter.lo.toFixed(2) }}</text>
          <text :x="scatter.W - scatter.P" :y="scatter.H - 12" font-size="10" fill="#999" text-anchor="end">{{ scatter.hi.toFixed(2) }}</text>
          <text :x="scatter.W / 2" :y="scatter.H - 2" font-size="10" fill="#666" text-anchor="middle">化验值</text>
          <text x="12" :y="scatter.H / 2" font-size="10" fill="#666" text-anchor="middle" :transform="`rotate(-90 12 ${scatter.H / 2})`">在线值</text>
        </svg>

        <table v-if="compare.pairs.length" class="table" style="margin-top: 12px">
          <thead><tr><th>样品</th><th>采样时间</th><th>化验值</th><th>在线值</th><th>点数</th><th>最近点 Δmin</th><th>差值</th><th>差值 %</th></tr></thead>
          <tbody>
            <tr v-for="(p, i) in compare.pairs" :key="i">
              <td>{{ p.sample_no || p.sample_id }}</td>
              <td>{{ fmtTime(p.sampled_at).slice(0, 16) }}</td>
              <td>{{ fmtNum(p.lab) }}</td>
              <td>{{ fmtNum(p.online) }}</td>
              <td>{{ p.n_points }}</td>
              <td>{{ p.nearest_delta_min }}</td>
              <td>{{ fmtNum(p.diff) }}</td>
              <td>{{ p.diff_pct == null ? '-' : fmtNum(p.diff_pct, 2) }}</td>
            </tr>
          </tbody>
        </table>
        <div v-if="compare.unmatched.length" class="muted" style="margin-top: 8px">
          <b>未匹配（{{ compare.unmatched.length }}）</b><br />
          <span v-for="(u, i) in compare.unmatched" :key="i">
            {{ u.sample_no || u.sample_id || '?' }} — {{ UNMATCHED_REASON[u.reason] || u.reason }}<br />
          </span>
        </div>
      </div>
    </div>

    <div v-else-if="tab === 'compare'">
      <div class="toolbar">
        <h3 style="margin: 0">每台设备每个组分的最新认证</h3>
        <button class="btn" @click="loadCerts">刷新</button>
      </div>
      <p v-if="certError" class="form-error">{{ certError }}</p>
      <table v-else class="table">
        <thead><tr><th>设备</th><th>组分</th><th>状态</th><th>配对</th><th>R²</th><th>偏差 %</th><th>MAPE %</th><th>有效期至</th><th></th></tr></thead>
        <tbody>
          <tr v-for="c in certs" :key="c.id">
            <td>{{ c.device_code || c.device_id }}</td>
            <td>{{ c.component_name }}</td>
            <td><span class="tag" :class="c.status === 'certified' ? 'tag-g' : c.status === 'failed' ? 'tag-r' : 'tag-w'">{{ statusLabel(c.status) }}</span></td>
            <td>{{ c.pair_count }}/{{ c.sample_count }}</td>
            <td>{{ c.r_squared != null ? Number(c.r_squared).toFixed(4) : '-' }}</td>
            <td>{{ c.bias_pct != null ? Number(c.bias_pct).toFixed(2) : '-' }}</td>
            <td>{{ c.mape_pct != null ? Number(c.mape_pct).toFixed(2) : '-' }}</td>
            <td>{{ c.valid_until ? fmtDate(c.valid_until) : '-' }}<span v-if="c.expired" class="muted">（已过期）</span></td>
            <td class="row-actions">
              <button class="btn btn-small" @click="certDetail = c">详情</button>
              <button v-permission="'lab.write'" class="btn btn-small" @click="recert(c)">重新认证</button>
            </td>
          </tr>
          <tr v-if="certs.length === 0"><td colspan="9" class="muted">暂无认证记录</td></tr>
        </tbody>
      </table>
      <div v-if="certDetail" class="panel">
        <div class="ai-meta">
          <b>{{ certDetail.device_code }}</b> · {{ certDetail.component_name }} · {{ fmtTime(certDetail.certified_at).slice(0, 16) }}
        </div>
        <div class="ai-card-h">
          <span class="tag" :class="certDetail.status === 'certified' ? 'tag-g' : certDetail.status === 'failed' ? 'tag-r' : 'tag-w'">
            {{ statusLabel(certDetail.status) }}
          </span>
          <span>{{ Math.round(certDetail.score || 0) }}% 标准通过</span>
          <span v-if="certDetail.valid_until" class="muted">有效期至 {{ fmtDate(certDetail.valid_until) }}{{ certDetail.expired ? '（已过期）' : '' }}</span>
        </div>
        <div v-for="(x, i) in certDetail.checks || []" :key="i" class="ai-r" :class="x.ok ? 'ok' : 'no'" style="display: block">
          {{ x.ok ? '✓ ' : '✗ ' }}{{ x.zh }}<span v-if="x.hard" class="muted"> [必需]</span>
        </div>
        <div v-if="certDetail.narrative" style="white-space: pre-wrap; font-size: 13px; margin: 8px 0">{{ certDetail.narrative }}</div>
        <div v-if="certDetail.disclaimer?.zh" class="muted">{{ certDetail.disclaimer.zh }}</div>
        <div class="panel-actions"><button class="btn" @click="certDetail = null">关闭</button></div>
      </div>
    </div>

    <div v-else>
      <div class="toolbar">
        <button v-permission="'lab.write'" class="btn btn-primary" @click="fileInput?.click()">批量导入样本</button>
        <button class="btn btn-link" @click="downloadTemplate('/lab/samples/import/template')">下载导入模板</button>
        <button class="btn" @click="loadSamples">刷新</button>
        <input ref="fileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport" />
      </div>
      <p class="muted">支持 .csv / .xlsx / .xls，自动识别 设备编号/组分/化验值/在线值/采样时间。</p>
      <p v-if="importStatus" class="muted">{{ importStatus }}</p>
      <div class="toolbar">
        <DeviceSelect v-model="sampleDeviceId" v-model:component="sampleComponent" />
        <input v-model="sampleForm.sample_no" class="input" placeholder="样品号" style="width: 110px" />
        <input v-model="sampleForm.lab_value" class="input" type="number" step="any" placeholder="化验值" style="width: 100px" />
        <input v-model="sampleForm.online_value" class="input" type="number" step="any" placeholder="在线值" style="width: 100px" />
        <button v-permission="'lab.write'" class="btn" @click="addSample">手动新增样本</button>
      </div>
      <p v-if="sampleError" class="form-error">{{ sampleError }}</p>
      <table class="table">
        <thead><tr><th>设备</th><th>组分</th><th>化验值</th><th>在线值</th><th>采样时间</th><th></th></tr></thead>
        <tbody>
          <tr v-for="s in samples" :key="s.id">
            <td>{{ s.device_id != null ? `#${s.device_id}` : '-' }}</td>
            <td>{{ s.component_name || '-' }}</td>
            <td>{{ fmtNum(s.lab_value) }}</td>
            <td>{{ fmtNum(s.online_value) }}</td>
            <td>{{ fmtTime(s.sampled_at) }}</td>
            <td class="row-actions">
              <button v-permission="'lab.write'" class="btn btn-small btn-danger" @click="removeSample(s)">删除</button>
            </td>
          </tr>
          <tr v-if="samples.length === 0"><td colspan="6" class="muted">暂无样本</td></tr>
        </tbody>
      </table>
    </div>
  </section>
</template>
