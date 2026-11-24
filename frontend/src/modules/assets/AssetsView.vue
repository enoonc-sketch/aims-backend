<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';
import DeviceSelect from '@/modules/shared/DeviceSelect.vue';
import { downloadTemplate, errMsg, fmtDate, fmtNum, fmtTime } from '@/modules/shared/format';

/**
 * 资产模块（阶段 D 第五期）。
 * 旧页面 asset 只有批量导入（POST /assets/import）+ 模板下载 + 只读列表
 * （GET /assets?limit=200，列 Asset ID/Name/Type/Location/Status/Install Date；
 * 后端不可达或为空时保留 3 行演示资产）。Vue 版不造演示数据（与前几期口径一致），
 * 并按后端既有接口补齐：新建/编辑/删除（asset.write）、单资产 ROI
 * （GET /assets/{id}/roi）、资产文档（GET/POST /assets/{id}/documents）。
 */

interface AssetOut {
  id: number;
  asset_code: string;
  device_id?: number | null;
  name: string;
  category?: string | null;
  purchase_date?: string | null;
  purchase_value?: number | null;
  depreciation_years: number;
  status: string;
  current_value?: number | null;
  created_at: string;
}

interface AssetRoi {
  asset_id: number;
  period_months: number;
  purchase_value: number;
  current_value: number;
  straight_line_monthly_depreciation: number;
  accumulated_depreciation: number;
  net_book_value: number;
  depreciation_pct: number;
}

interface AssetDocumentOut {
  id: number;
  asset_id: number;
  doc_name: string;
  doc_type?: string | null;
  file_path?: string | null;
  created_at: string;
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

const assets = ref<AssetOut[]>([]);
const loading = ref(true);
const error = ref('');
const search = ref('');

async function load(): Promise<void> {
  loading.value = true;
  error.value = '';
  try {
    const rows = (await http.get('/assets', { params: { limit: 200 } })) as AssetOut[];
    assets.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    error.value = errMsg(e, '资产加载失败');
  } finally {
    loading.value = false;
  }
}

function visible(): AssetOut[] {
  const q = search.value.trim().toLowerCase();
  if (!q) return assets.value;
  return assets.value.filter((a) => `${a.asset_code} ${a.name} ${a.category ?? ''}`.toLowerCase().includes(q));
}

// ---------- 新建 / 编辑 ----------
const formVisible = ref(false);
const editingId = ref<number | null>(null);
const form = ref({ asset_code: '', name: '', category: '', purchase_date: '', purchase_value: '', depreciation_years: '10', status: 'in_use', current_value: '' });
const formDeviceId = ref<number | null>(null);
const formError = ref('');
const saving = ref(false);

function openCreate(): void {
  editingId.value = null;
  form.value = { asset_code: '', name: '', category: '', purchase_date: '', purchase_value: '', depreciation_years: '10', status: 'in_use', current_value: '' };
  formDeviceId.value = null;
  formError.value = '';
  formVisible.value = true;
}

function openEdit(a: AssetOut): void {
  editingId.value = a.id;
  form.value = {
    asset_code: a.asset_code,
    name: a.name,
    category: a.category ?? '',
    purchase_date: a.purchase_date ? String(a.purchase_date).slice(0, 10) : '',
    purchase_value: a.purchase_value != null ? String(a.purchase_value) : '',
    depreciation_years: String(a.depreciation_years ?? 10),
    status: a.status,
    current_value: a.current_value != null ? String(a.current_value) : '',
  };
  formDeviceId.value = a.device_id ?? null;
  formError.value = '';
  formVisible.value = true;
}

async function save(): Promise<void> {
  formError.value = '';
  if (!form.value.name.trim()) {
    formError.value = '名称必填';
    return;
  }
  saving.value = true;
  try {
    if (editingId.value === null) {
      if (!form.value.asset_code.trim()) {
        formError.value = '资产编号必填';
        saving.value = false;
        return;
      }
      await http.post('/assets', {
        asset_code: form.value.asset_code.trim(),
        name: form.value.name.trim(),
        category: form.value.category || null,
        device_id: formDeviceId.value,
        purchase_date: form.value.purchase_date || null,
        purchase_value: form.value.purchase_value ? Number(form.value.purchase_value) : null,
        depreciation_years: Number(form.value.depreciation_years) || 10,
        status: form.value.status,
      });
    } else {
      // AssetUpdate 只含 name/category/status/current_value
      await http.patch(`/assets/${editingId.value}`, {
        name: form.value.name.trim(),
        category: form.value.category || null,
        status: form.value.status,
        current_value: form.value.current_value ? Number(form.value.current_value) : null,
      });
    }
    formVisible.value = false;
    await load();
  } catch (e) {
    formError.value = errMsg(e, '保存失败');
  } finally {
    saving.value = false;
  }
}

async function remove(a: AssetOut): Promise<void> {
  if (!window.confirm(`确认删除资产 ${a.asset_code}（${a.name}）？`)) return;
  try {
    await http.delete(`/assets/${a.id}`);
    await load();
  } catch (e) {
    error.value = errMsg(e, '删除失败');
  }
}

// ---------- 详情：ROI + 文档 ----------
const detail = ref<AssetOut | null>(null);
const roi = ref<AssetRoi | null>(null);
const roiMonths = ref(12);
const docs = ref<AssetDocumentOut[]>([]);
const docForm = ref({ doc_name: '', doc_type: '', file_path: '' });
const detailError = ref('');

async function openDetail(a: AssetOut): Promise<void> {
  detail.value = a;
  roi.value = null;
  docs.value = [];
  detailError.value = '';
  await Promise.all([loadRoi(), loadDocs()]);
}

async function loadRoi(): Promise<void> {
  if (!detail.value) return;
  try {
    roi.value = (await http.get(`/assets/${detail.value.id}/roi`, {
      params: { period_months: Math.max(1, Math.round(roiMonths.value) || 12) },
    })) as AssetRoi;
  } catch (e) {
    detailError.value = errMsg(e, 'ROI 加载失败');
  }
}

async function loadDocs(): Promise<void> {
  if (!detail.value) return;
  try {
    const rows = (await http.get(`/assets/${detail.value.id}/documents`)) as AssetDocumentOut[];
    docs.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    detailError.value = errMsg(e, '文档加载失败');
  }
}

async function addDoc(): Promise<void> {
  if (!detail.value || !docForm.value.doc_name.trim()) return;
  try {
    await http.post(`/assets/${detail.value.id}/documents`, {
      doc_name: docForm.value.doc_name.trim(),
      doc_type: docForm.value.doc_type || null,
      file_path: docForm.value.file_path || null,
    });
    docForm.value = { doc_name: '', doc_type: '', file_path: '' };
    await loadDocs();
  } catch (e) {
    detailError.value = errMsg(e, '添加文档失败');
  }
}

// ---------- 批量导入 ----------
const importStatus = ref('');
const fileInput = ref<HTMLInputElement | null>(null);

async function uploadImport(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  importStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    const r = (await http.post('/assets/import', fd)) as ImportResult;
    importStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，更新 ${r.updated}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await load();
  } catch (e) {
    importStatus.value = `导入失败：${errMsg(e)}`;
  }
}

function statusTag(s: string): string {
  return s === 'in_use' ? 'tag-g' : s === 'scrapped' ? 'tag-r' : 'tag-w';
}

onMounted(() => void load());
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>资产管理</h2>
      <div>
        <button v-permission="'asset.write'" class="btn btn-primary" @click="openCreate">新建资产</button>
        <button v-permission="'asset.write'" class="btn" @click="fileInput?.click()">批量导入</button>
        <button class="btn btn-link" @click="downloadTemplate('/assets/import/template')">下载导入模板</button>
        <button class="btn" @click="load">刷新</button>
        <input ref="fileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadImport" />
      </div>
    </div>
    <p v-if="importStatus" class="muted">{{ importStatus }}</p>
    <div class="toolbar">
      <input v-model="search" class="input" placeholder="搜索编号 / 名称 / 类别" style="width: 260px" />
    </div>
    <p v-if="loading" class="muted">加载中…</p>
    <p v-else-if="error" class="form-error">{{ error }}</p>
    <table v-else class="table">
      <thead>
        <tr><th>资产编号</th><th>名称</th><th>类别</th><th>关联设备</th><th>状态</th><th>采购日期</th><th>采购金额</th><th>操作</th></tr>
      </thead>
      <tbody>
        <tr v-for="a in visible()" :key="a.id">
          <td>{{ a.asset_code }}</td>
          <td>{{ a.name }}</td>
          <td>{{ a.category || '-' }}</td>
          <td>{{ a.device_id != null ? `设备 #${a.device_id}` : '-' }}</td>
          <td><span class="tag" :class="statusTag(a.status)">{{ a.status }}</span></td>
          <td>{{ fmtDate(a.purchase_date) }}</td>
          <td>{{ fmtNum(a.purchase_value, 2) }}</td>
          <td class="row-actions">
            <button class="btn btn-small" @click="openDetail(a)">详情</button>
            <button v-permission="'asset.write'" class="btn btn-small" @click="openEdit(a)">编辑</button>
            <button v-permission="'asset.write'" class="btn btn-small btn-danger" @click="remove(a)">删除</button>
          </td>
        </tr>
        <tr v-if="visible().length === 0"><td colspan="8" class="muted">暂无资产</td></tr>
      </tbody>
    </table>

    <div v-if="formVisible" class="panel">
      <h3>{{ editingId === null ? '新建资产' : `编辑资产 #${editingId}` }}</h3>
      <div class="form-grid">
        <label>资产编号<input v-model="form.asset_code" class="input" :disabled="editingId !== null" placeholder="如 AST-001" /></label>
        <label>名称<input v-model="form.name" class="input" placeholder="资产名称" /></label>
        <label>类别<input v-model="form.category" class="input" placeholder="如 Gas Chromatograph" /></label>
        <label>状态
          <select v-model="form.status" class="input">
            <option value="in_use">in_use（在用）</option>
            <option value="idle">idle（闲置）</option>
            <option value="scrapped">scrapped（报废）</option>
          </select>
        </label>
        <label v-if="editingId === null">采购日期<input v-model="form.purchase_date" class="input" type="date" /></label>
        <label v-if="editingId === null">采购金额<input v-model="form.purchase_value" class="input" type="number" step="any" /></label>
        <label v-if="editingId === null">折旧年限<input v-model="form.depreciation_years" class="input" type="number" min="1" /></label>
        <label v-if="editingId === null">关联设备（可选）
          <DeviceSelect v-model="formDeviceId" :show-component="false" device-allow-all />
        </label>
        <label v-if="editingId !== null">当前价值<input v-model="form.current_value" class="input" type="number" step="any" /></label>
      </div>
      <p v-if="editingId !== null" class="muted">后端编辑接口只允许改名称/类别/状态/当前价值，编号与采购信息不可改。</p>
      <p v-if="formError" class="form-error">{{ formError }}</p>
      <div class="panel-actions">
        <button class="btn btn-primary" :disabled="saving" @click="save">保存</button>
        <button class="btn" @click="formVisible = false">取消</button>
      </div>
    </div>

    <div v-if="detail" class="panel">
      <h3>资产详情：{{ detail.asset_code }} · {{ detail.name }}</h3>
      <div class="detail-grid">
        <div>类别：{{ detail.category || '-' }}</div>
        <div>状态：{{ detail.status }}</div>
        <div>采购日期：{{ fmtDate(detail.purchase_date) }}</div>
        <div>采购金额：{{ fmtNum(detail.purchase_value, 2) }}</div>
        <div>折旧年限：{{ detail.depreciation_years }} 年</div>
        <div>创建时间：{{ fmtTime(detail.created_at) }}</div>
      </div>
      <div class="toolbar">
        <label class="check-label">ROI 周期（月）<input v-model.number="roiMonths" class="input" type="number" min="1" style="width: 80px" /></label>
        <button class="btn" @click="loadRoi">计算 ROI</button>
      </div>
      <div v-if="roi" class="kpi-grid">
        <div class="kpi"><span>购置价值</span><strong style="font-size: 18px">{{ fmtNum(roi.purchase_value, 2) }}</strong></div>
        <div class="kpi"><span>当前价值</span><strong style="font-size: 18px">{{ fmtNum(roi.current_value, 2) }}</strong></div>
        <div class="kpi"><span>月折旧（直线法）</span><strong style="font-size: 18px">{{ fmtNum(roi.straight_line_monthly_depreciation, 2) }}</strong></div>
        <div class="kpi"><span>累计折旧</span><strong style="font-size: 18px">{{ fmtNum(roi.accumulated_depreciation, 2) }}</strong></div>
        <div class="kpi"><span>账面净值</span><strong style="font-size: 18px">{{ fmtNum(roi.net_book_value, 2) }}</strong></div>
        <div class="kpi"><span>折旧占比 %</span><strong style="font-size: 18px">{{ fmtNum(roi.depreciation_pct, 1) }}</strong></div>
      </div>
      <h3>资产文档</h3>
      <table class="table">
        <thead><tr><th>文档名</th><th>类型</th><th>文件路径</th><th>时间</th></tr></thead>
        <tbody>
          <tr v-for="d in docs" :key="d.id">
            <td>{{ d.doc_name }}</td><td>{{ d.doc_type || '-' }}</td>
            <td class="cell-msg">{{ d.file_path || '-' }}</td><td>{{ fmtTime(d.created_at) }}</td>
          </tr>
          <tr v-if="docs.length === 0"><td colspan="4" class="muted">暂无文档</td></tr>
        </tbody>
      </table>
      <div class="toolbar" style="margin-top: 12px">
        <input v-model="docForm.doc_name" class="input" placeholder="文档名" />
        <input v-model="docForm.doc_type" class="input" placeholder="类型（manual/invoice/certificate）" style="width: 210px" />
        <input v-model="docForm.file_path" class="input" placeholder="文件路径" />
        <button v-permission="'asset.write'" class="btn" @click="addDoc">添加文档</button>
      </div>
      <p v-if="detailError" class="form-error">{{ detailError }}</p>
      <div class="panel-actions">
        <button class="btn" @click="detail = null">关闭详情</button>
      </div>
    </div>
  </section>
</template>
