<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http, TOKEN_KEY } from '@/services/http';

/**
 * 模板中心模块（阶段 D 第四期）。
 * 旧页面（frontend_src/html/pages/tpl.html + js/19-templates/*.js）三个页签：
 *   - 模板列表：分类栏（GET /templates/categories）+ 搜索/来源过滤（GET /templates），
 *     卡片点开详情（GET /templates/{id}）：应用（POST /{id}/apply）、编辑（PUT）、
 *     复制（POST /{id}/duplicate）、导出 .aimstpl（GET /{id}/export，fetch+blob）、
 *     收藏（POST /{id}/favorite）、删除（DELETE），版本历史（GET /{id}/versions +
 *     回退 POST /{id}/versions/{v}/restore），正文 JSON 展示；
 *   - 导入模板：多选 .aimstpl/.zip → POST /templates/import?confirm=false 预览
 *     （安全检查结果）→ confirm=true 正式导入；
 *   - 导入记录：GET /templates/import/logs。
 * 写操作均须 template.write；收藏与导出（含批量导出）后端无权限码（个人偏好/
 * 只读导出，阶段 A 审计口径），不挂 v-permission。本期另补「设为默认」
 * （POST /{id}/default，旧详情无此按钮，卡片有默认徽标，属增量 UI）。
 * 旧页面的版本 diff 接口（GET /{id}/diff）旧 UI 未使用，本期同样未迁移。
 */

interface TemplateOut {
  id: number;
  template_uid: string;
  name: string;
  category: string;
  source: string;
  description?: string | null;
  author?: string | null;
  tags?: string[] | null;
  is_public: boolean;
  is_default: boolean;
  is_favorite: boolean;
  current_version: number;
  created_at?: string | null;
  updated_at?: string | null;
  last_used_at?: string | null;
}

interface TemplateDetailOut extends TemplateOut {
  content: Record<string, unknown>;
  versions: number[];
  readme?: string | null;
}

interface TemplateVersionOut {
  version: number;
  changelog?: string | null;
  created_at?: string | null;
  created_by?: number | null;
  summary?: Record<string, unknown> | null;
}

interface ImportResultItem {
  ok: boolean;
  filename: string;
  manifest?: Record<string, unknown> | null;
  summary?: Record<string, unknown> | null;
  conflicts?: Array<Record<string, unknown>> | null;
  missing_dependencies?: string[] | null;
  scripts?: Record<string, unknown> | null;
  sha256?: string | null;
  error?: string | null;
}

interface ImportLogOut {
  id: number;
  filename: string;
  template_name?: string | null;
  template_id?: number | null;
  status: string;
  reason?: string | null;
  created_at?: string | null;
}

const tab = ref<'list' | 'import' | 'logs'>('list');

// ---------- 列表 ----------
const categories = ref<string[]>([]);
const currentCategory = ref('');
const search = ref('');
const sourceFilter = ref('');
const templates = ref<TemplateOut[]>([]);
const listError = ref('');
const detail = ref<TemplateDetailOut | null>(null);
const versions = ref<TemplateVersionOut[]>([]);
const detailError = ref('');
const applyMsg = ref('');

function sourceBadge(source: string): { text: string; cls: string } {
  if (source === 'system') return { text: '系统', cls: 'tag-o' };
  if (source === 'imported') return { text: '导入', cls: 'tag-w' };
  return { text: '我的', cls: 'tag-g' };
}

async function loadCategories(): Promise<void> {
  try {
    const d = (await http.get('/templates/categories')) as { categories: string[] };
    categories.value = d.categories ?? [];
  } catch (e) {
    listError.value = `加载分类失败：${e instanceof Error ? e.message : e}`;
  }
}

async function loadTemplates(): Promise<void> {
  listError.value = '';
  try {
    const params: Record<string, string> = {};
    if (currentCategory.value) params.category = currentCategory.value;
    if (search.value.trim()) params.q = search.value.trim();
    if (sourceFilter.value) params.source = sourceFilter.value;
    const rows = (await http.get('/templates', { params })) as TemplateOut[];
    templates.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    listError.value = `加载失败：${e instanceof Error ? e.message : e}`;
  }
}

function pickCategory(cat: string): void {
  currentCategory.value = cat;
  void loadTemplates();
}

async function showDetail(id: number): Promise<void> {
  detailError.value = '';
  applyMsg.value = '';
  try {
    detail.value = (await http.get(`/templates/${id}`)) as TemplateDetailOut;
    await loadVersions(id);
  } catch (e) {
    detailError.value = `加载模板详情失败：${e instanceof Error ? e.message : e}`;
  }
}

async function loadVersions(id: number): Promise<void> {
  try {
    const rows = (await http.get(`/templates/${id}/versions`)) as TemplateVersionOut[];
    versions.value = Array.isArray(rows) ? rows : [];
  } catch {
    versions.value = [];
  }
}

async function restoreVersion(id: number, version: number): Promise<void> {
  if (!window.confirm(`回退到 v${version}？将生成一个新版本（历史保留，可再次回退）。`)) return;
  try {
    await http.post(`/templates/${id}/versions/${version}/restore`);
    await showDetail(id);
    await loadTemplates();
  } catch (e) {
    detailError.value = `回退失败：${e instanceof Error ? e.message : e}`;
  }
}

async function applyTemplate(t: TemplateOut): Promise<void> {
  const deviceHint =
    t.category.startsWith('报警') || t.category === 'TAG 点位'
      ? '\n（该模板将应用到目标设备；留空则使用系统中第一台设备）'
      : '';
  if (!window.confirm(`应用模板「${t.name}」？\n将在业务数据中创建对应记录（幂等：已存在的编码会跳过，不会覆盖现有数据）。${deviceHint}`)) return;
  applyMsg.value = '';
  try {
    const res = (await http.post(`/templates/${t.id}/apply`, {})) as {
      result?: { created?: Record<string, unknown> };
    };
    const created = res.result?.created ?? {};
    const lines = Object.keys(created).map((k) => {
      const v = created[k];
      return `${k}: ${Array.isArray(v) ? v.join(', ') || '（无新增，均已存在）' : v}`;
    });
    applyMsg.value = `应用成功：${lines.join('；') || '（无新增数据）'}`;
    await showDetail(t.id);
  } catch (e) {
    applyMsg.value = `应用失败：${e instanceof Error ? e.message : e}`;
  }
}

async function duplicateTemplate(id: number): Promise<void> {
  try {
    await http.post(`/templates/${id}/duplicate`);
    await loadTemplates();
    applyMsg.value = '已复制为「我的模板」。';
  } catch (e) {
    applyMsg.value = `复制失败：${e instanceof Error ? e.message : e}`;
  }
}

async function toggleFavorite(id: number): Promise<void> {
  try {
    await http.post(`/templates/${id}/favorite`);
    await showDetail(id);
    await loadTemplates();
  } catch (e) {
    applyMsg.value = `操作失败：${e instanceof Error ? e.message : e}`;
  }
}

async function setDefault(id: number): Promise<void> {
  try {
    await http.post(`/templates/${id}/default`);
    await showDetail(id);
    await loadTemplates();
  } catch (e) {
    applyMsg.value = `操作失败：${e instanceof Error ? e.message : e}`;
  }
}

async function deleteTemplate(id: number): Promise<void> {
  if (!window.confirm('删除该模板？\n只删除模板与其版本历史；已应用生成的设备/报警等业务数据不受影响。')) return;
  try {
    await http.delete(`/templates/${id}`);
    detail.value = null;
    await loadTemplates();
  } catch (e) {
    applyMsg.value = `删除失败：${e instanceof Error ? e.message : e}`;
  }
}

// 模板导出是二进制且需 Bearer 认证：与旧 tplBlobDownload 一致，用 fetch+blob 触发下载
async function blobDownload(method: string, path: string, body: unknown, fallbackName: string): Promise<void> {
  const token = sessionStorage.getItem(TOKEN_KEY);
  const opts: RequestInit = { method };
  if (body != null) {
    opts.body = JSON.stringify(body);
    opts.headers = { 'Content-Type': 'application/json' };
  }
  if (token) opts.headers = { ...(opts.headers as Record<string, string>), Authorization: `Bearer ${token}` };
  const r = await fetch(`/api/v1${path}`, opts);
  if (!r.ok) throw new Error(`HTTP ${r.status}`);
  const cd = r.headers.get('Content-Disposition') || '';
  const m = cd.match(/filename="?([^";]+)"?/);
  const name = m ? m[1] : fallbackName;
  const blob = await r.blob();
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}

async function exportTemplate(id: number): Promise<void> {
  try {
    await blobDownload('GET', `/templates/${id}/export`, null, 'template.aimstpl');
  } catch (e) {
    applyMsg.value = `导出失败（请先登录）：${e instanceof Error ? e.message : e}`;
  }
}

async function exportAllCustom(): Promise<void> {
  if (!window.confirm('导出全部「我的模板 + 已导入模板」为一个 ZIP？')) return;
  try {
    await blobDownload('POST', '/templates/export/batch', { all_custom: true }, 'aims-templates.zip');
  } catch (e) {
    applyMsg.value = `导出失败（请先登录）：${e instanceof Error ? e.message : e}`;
  }
}

// ---------- 新建/编辑 ----------
const DEFAULT_CONTENT = `{
  "devices": [
    {"device_code": "DEV-{n}", "name": "设备 {n}", "protocol": "Modbus TCP",
     "components": [{"component_name": "主测量值", "unit": "%"}]}
  ],
  "count": 1
}`;

const editorVisible = ref(false);
const editingId = ref<number | null>(null);
const editingIsSystem = ref(false);
const editor = ref({ name: '', category: '', author: '', tags: '', description: '', content: '{}', changelog: '' });
const editorError = ref('');

function showCreate(): void {
  editingId.value = null;
  editingIsSystem.value = false;
  editor.value = {
    name: '', category: categories.value[0] ?? '设备台账', author: '', tags: '',
    description: '', content: DEFAULT_CONTENT, changelog: '',
  };
  editorError.value = '';
  editorVisible.value = true;
}

async function showEdit(t: TemplateOut): Promise<void> {
  if (
    t.source === 'system' &&
    !window.confirm('这是系统内置模板：不允许改名/改分类，但可以基于它保存新版本。继续？')
  ) {
    return;
  }
  try {
    const d = (await http.get(`/templates/${t.id}`)) as TemplateDetailOut;
    editingId.value = t.id;
    editingIsSystem.value = t.source === 'system';
    editor.value = {
      name: d.name,
      category: d.category,
      author: d.author ?? '',
      tags: (d.tags ?? []).join(', '),
      description: d.description ?? '',
      content: JSON.stringify(d.content, null, 2),
      changelog: '',
    };
    editorError.value = '';
    editorVisible.value = true;
  } catch (e) {
    applyMsg.value = `加载失败：${e instanceof Error ? e.message : e}`;
  }
}

async function saveEditor(): Promise<void> {
  editorError.value = '';
  const name = editor.value.name.trim();
  if (!name) {
    editorError.value = '请填写模板名称。';
    return;
  }
  let content: unknown;
  try {
    content = JSON.parse(editor.value.content);
  } catch (e) {
    editorError.value = `模板正文不是合法 JSON：${e instanceof Error ? e.message : e}`;
    return;
  }
  const payload = {
    name,
    category: editor.value.category,
    description: editor.value.description.trim() || null,
    author: editor.value.author.trim() || null,
    tags: editor.value.tags.split(/[,，]/).map((x) => x.trim()).filter(Boolean),
    content,
    changelog: editor.value.changelog.trim() || null,
  };
  try {
    if (editingId.value != null) {
      await http.put(`/templates/${editingId.value}`, payload);
    } else {
      await http.post('/templates', payload);
    }
    editorVisible.value = false;
    await loadTemplates();
    if (editingId.value != null) await showDetail(editingId.value);
  } catch (e) {
    editorError.value = `保存失败：${e instanceof Error ? e.message : e}`;
  }
}

// ---------- 导入 ----------
const tplFileInput = ref<HTMLInputElement | null>(null);
const preview = ref<{ results: ImportResultItem[]; total: number; ok_count: number } | null>(null);
const previewFiles = ref<File[]>([]);
const previewStatus = ref('');
const importing = ref(false);

async function importCall(files: File[], confirm: boolean): Promise<{ results: ImportResultItem[]; total: number; ok_count: number }> {
  const fd = new FormData();
  files.forEach((f) => fd.append('files', f));
  return (await http.post(`/templates/import?confirm=${confirm}`, fd)) as {
    results: ImportResultItem[];
    total: number;
    ok_count: number;
  };
}

async function onImportFiles(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const files = Array.from(input.files ?? []);
  input.value = '';
  if (!files.length) return;
  preview.value = null;
  previewStatus.value = `解析中（共 ${files.length} 个文件，自动安全检查：ZIP 路径穿越 / 体积 / JSON 结构 / 版本兼容）…`;
  try {
    const data = await importCall(files, false);
    preview.value = data;
    previewFiles.value = files;
    previewStatus.value = '';
  } catch (e) {
    previewStatus.value = `预览失败：${e instanceof Error ? e.message : e}`;
  }
}

async function confirmImport(): Promise<void> {
  if (!previewFiles.value.length || importing.value) return;
  importing.value = true;
  try {
    const data = await importCall(previewFiles.value, true);
    const ok = (data.results ?? []).filter((r) => r.ok).length;
    const fail = (data.results ?? []).length - ok;
    previewStatus.value = `导入完成：成功 ${ok} 个${fail ? `，失败 ${fail} 个（失败原因见导入记录）` : ''}。模板已进入「已导入模板」分类，可立即使用。`;
    preview.value = null;
    previewFiles.value = [];
    await loadTemplates();
  } catch (e) {
    previewStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  } finally {
    importing.value = false;
  }
}

// ---------- 导入记录 ----------
const logs = ref<ImportLogOut[]>([]);
const logsError = ref('');

async function loadLogs(): Promise<void> {
  logsError.value = '';
  try {
    const rows = (await http.get('/templates/import/logs')) as ImportLogOut[];
    logs.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    logsError.value = `加载失败：${e instanceof Error ? e.message : e}`;
  }
}

function switchTab(next: 'list' | 'import' | 'logs'): void {
  tab.value = next;
  if (next === 'logs') void loadLogs();
  if (next === 'list') void loadTemplates();
}

function fmtTime(s?: string | null): string {
  return s ? new Date(s).toLocaleString() : '-';
}

onMounted(async () => {
  await loadCategories();
  await loadTemplates();
});
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>模板中心</h2>
    </div>

    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'list' }" @click="switchTab('list')">模板列表</button>
      <button class="tab-btn" :class="{ active: tab === 'import' }" @click="switchTab('import')">导入模板</button>
      <button class="tab-btn" :class="{ active: tab === 'logs' }" @click="switchTab('logs')">导入记录</button>
    </div>

    <!-- 模板列表 -->
    <div v-if="tab === 'list'">
      <div class="toolbar">
        <input v-model="search" class="input" style="flex: 1; min-width: 180px" placeholder="搜索模板名称/描述…" @input="loadTemplates" />
        <button v-permission="'template.write'" class="btn btn-primary" @click="showCreate">＋ 新建模板</button>
        <button class="btn" @click="switchTab('import')">导入模板</button>
        <button class="btn" @click="exportAllCustom">导出全部自定义模板</button>
        <select v-model="sourceFilter" class="input" @change="loadTemplates">
          <option value="">全部来源</option>
          <option value="system">系统模板</option>
          <option value="custom">我的模板</option>
          <option value="imported">已导入模板</option>
        </select>
      </div>

      <p v-if="listError" class="form-error">{{ listError }}</p>
      <p v-if="applyMsg" class="muted">{{ applyMsg }}</p>

      <div class="tpl-layout">
        <div class="tpl-cats">
          <div class="tpl-cat" :class="{ active: !currentCategory }" @click="pickCategory('')">全部模板</div>
          <div
            v-for="c in categories"
            :key="c"
            class="tpl-cat"
            :class="{ active: c === currentCategory }"
            @click="pickCategory(c)"
          >
            {{ c }}
          </div>
        </div>
        <div style="flex: 1; min-width: 0">
          <p v-if="templates.length === 0" class="muted" style="padding: 24px; text-align: center">
            该筛选条件下暂无模板。点「导入模板」或「新建模板」开始。
          </p>
          <div v-else class="card-grid">
            <div v-for="t in templates" :key="t.id" class="model-card tpl-card" @click="showDetail(t.id)">
              <div class="model-card-h">
                <b>{{ t.name }}</b>
                <span class="tag" :class="sourceBadge(t.source).cls">{{ sourceBadge(t.source).text }}</span>
              </div>
              <div class="muted" style="font-size: 12px">
                {{ t.category }} · v{{ t.current_version }}
                <span v-if="t.is_default" style="color: #fa8c16"> · 默认</span>
                <span v-if="t.is_favorite" style="color: #faad14"> · ★</span>
              </div>
              <div style="font-size: 12px; color: #666; height: 32px; overflow: hidden">{{ t.description || '' }}</div>
              <div class="muted" style="font-size: 11px">作者：{{ t.author || '-' }}</div>
            </div>
          </div>

          <!-- 详情 -->
          <div v-if="detail" class="panel">
            <div class="page-head">
              <b style="font-size: 16px">{{ detail.name }}</b>
              <div>
                <button v-permission="'template.write'" class="btn btn-primary" @click="applyTemplate(detail)">应用模板</button>
                <button v-permission="'template.write'" class="btn" @click="showEdit(detail)">编辑</button>
                <button v-permission="'template.write'" class="btn" @click="duplicateTemplate(detail.id)">复制</button>
                <button class="btn" @click="exportTemplate(detail.id)">导出 .aimstpl</button>
                <button class="btn" @click="toggleFavorite(detail.id)">收藏</button>
                <button class="btn" @click="setDefault(detail.id)">设为默认</button>
                <button v-permission="'template.write'" class="btn btn-danger" @click="deleteTemplate(detail.id)">删除</button>
              </div>
            </div>
            <p v-if="detailError" class="form-error">{{ detailError }}</p>
            <div class="muted" style="font-size: 12px; margin: 8px 0">
              分类：{{ detail.category }} · 版本：v{{ detail.current_version }} · 来源：{{ detail.source }} ·
              作者：{{ detail.author || '-' }} · UID: <code>{{ detail.template_uid }}</code>
            </div>
            <div style="font-size: 13px; margin-bottom: 8px">{{ detail.description || '（无描述）' }}</div>

            <details style="margin: 10px 0">
              <summary style="cursor: pointer; font-weight: bold">版本历史（点击展开/回退）</summary>
              <table v-if="versions.length" class="table" style="margin-top: 8px">
                <thead><tr><th>版本</th><th>说明</th><th>时间</th><th></th></tr></thead>
                <tbody>
                  <tr v-for="v in versions" :key="v.version">
                    <td>v{{ v.version }}</td>
                    <td>{{ v.changelog || '—' }}</td>
                    <td>{{ fmtTime(v.created_at) }}</td>
                    <td>
                      <button v-permission="'template.write'" class="btn btn-link" @click="restoreVersion(detail.id, v.version)">回退到此版</button>
                    </td>
                  </tr>
                </tbody>
              </table>
              <p v-else class="muted" style="font-size: 12px">无版本记录</p>
            </details>

            <details open>
              <summary style="cursor: pointer; font-weight: bold">模板正文（template.json，当前版本）</summary>
              <pre class="tpl-body">{{ JSON.stringify(detail.content, null, 2) }}</pre>
            </details>
          </div>
        </div>
      </div>
    </div>

    <!-- 导入模板 -->
    <div v-else-if="tab === 'import'">
      <div class="toolbar">
        <button v-permission="'template.write'" class="btn btn-primary" @click="tplFileInput?.click()">选择模板文件（可多选）</button>
        <input ref="tplFileInput" type="file" multiple accept=".aimstpl,.zip" style="display: none" @change="onImportFiles" />
      </div>
      <p class="muted">支持 .aimstpl 模板包，以及内含多个 .aimstpl 的批量 ZIP。导入前自动预览与安全检查。</p>
      <p v-if="previewStatus" class="muted">{{ previewStatus }}</p>
      <template v-if="preview">
        <div class="alert-item" :class="preview.results.some((r) => !r.ok) ? 'alert-warning' : 'alert-normal'">
          解析完成：{{ preview.ok_count }} / {{ preview.total }} 个模板可导入。
          <template v-if="preview.ok_count && !preview.results.some((r) => !r.ok)">确认无误后点击下方按钮正式导入。</template>
        </div>
        <div v-for="(r, i) in preview.results" :key="i" class="panel" style="margin-top: 8px">
          <template v-if="!r.ok">
            <b>{{ r.filename }}</b> <span style="color: #f5222d">✘ 导入失败</span>
            <div style="font-size: 12px; color: #cf1322; margin-top: 4px">原因：{{ r.error || '未知' }}</div>
          </template>
          <template v-else>
            <b>{{ r.filename }}</b> ✔ 结构检查通过
            <div style="font-size: 12px; color: #555; margin: 6px 0">
              名称：{{ (r.manifest?.name as string) ?? '' }} · 分类：{{ (r.manifest?.category as string) ?? '' }} ·
              包版本：{{ (r.manifest?.version as string) ?? '' }} · 最低兼容：{{ (r.manifest?.min_aims_version as string) ?? '' }} ·
              作者：{{ (r.manifest?.author as string) ?? '-' }}
            </div>
            <div style="font-size: 12px; color: #555">内容：{{ JSON.stringify(r.summary ?? {}) }}</div>
            <div v-if="r.conflicts?.length" style="font-size: 12px; color: #fa8c16; margin-top: 4px">
              版本冲突：
              <ul style="margin: 4px 0">
                <li v-for="(c, ci) in r.conflicts" :key="ci">{{ (c.detail as string) ?? '' }}</li>
              </ul>
            </div>
            <div v-if="r.missing_dependencies?.length" style="font-size: 12px; color: #fa8c16">
              缺失依赖：{{ r.missing_dependencies.join(', ') }}
            </div>
            <div v-if="r.scripts && (r.scripts.count as number)" style="font-size: 12px; color: #999">
              脚本文件 {{ r.scripts.count as number }} 个：默认禁用，系统内无执行入口。
            </div>
            <div style="font-size: 11px; color: #aaa">SHA-256：{{ r.sha256 || '' }}</div>
          </template>
        </div>
        <button
          v-if="preview.ok_count > 0"
          class="btn btn-primary"
          style="margin-top: 12px"
          :disabled="importing"
          @click="confirmImport"
        >
          确认导入（{{ preview.ok_count }} 个）
        </button>
      </template>
    </div>

    <!-- 导入记录 -->
    <div v-else>
      <div class="toolbar">
        <button class="btn" @click="loadLogs">刷新</button>
      </div>
      <p v-if="logsError" class="form-error">{{ logsError }}</p>
      <table v-else class="table">
        <thead><tr><th>时间</th><th>文件</th><th>模板</th><th>状态</th><th>原因</th></tr></thead>
        <tbody>
          <tr v-for="r in logs" :key="r.id">
            <td>{{ fmtTime(r.created_at) }}</td>
            <td>{{ r.filename }}</td>
            <td>{{ r.template_name || '-' }}</td>
            <td>
              <span v-if="r.status === 'success'" style="color: #52c41a">成功</span>
              <span v-else style="color: #f5222d">失败</span>
            </td>
            <td class="muted cell-msg">{{ r.reason || '' }}</td>
          </tr>
          <tr v-if="logs.length === 0"><td colspan="5" class="muted">还没有导入记录。</td></tr>
        </tbody>
      </table>
    </div>

    <!-- 新建/编辑弹窗 -->
    <div v-if="editorVisible" class="tpl-modal">
      <div class="tpl-modal-card">
        <h3 style="margin-top: 0">{{ editingId == null ? '新建模板' : `编辑模板 #${editingId}（保存将生成新版本）` }}</h3>
        <div class="form-grid">
          <label>模板名称 *<input v-model="editor.name" class="input" /></label>
          <label>分类 *
            <select v-model="editor.category" class="input" :disabled="editingIsSystem">
              <option v-for="c in categories" :key="c" :value="c">{{ c }}</option>
            </select>
          </label>
          <label>作者<input v-model="editor.author" class="input" /></label>
          <label>标签（逗号分隔）<input v-model="editor.tags" class="input" /></label>
        </div>
        <label style="display: block; margin-top: 10px">描述
          <textarea v-model="editor.description" class="input" rows="2" style="width: 100%"></textarea>
        </label>
        <label style="display: block; margin-top: 10px">模板正文（JSON，template.json 内容）*
          <textarea v-model="editor.content" class="input" rows="12" style="width: 100%; font-family: monospace; font-size: 12px"></textarea>
        </label>
        <div class="muted" style="font-size: 12px; margin-top: 4px">
          设备类用 devices:[{device_code,name,components:[…]}]，报警类用 alarm_rules:[…]，保存即生成新版本，旧版本可在版本列表回退。
        </div>
        <label style="display: block; margin-top: 10px">变更说明<input v-model="editor.changelog" class="input" style="width: 100%" /></label>
        <p v-if="editorError" class="form-error">{{ editorError }}</p>
        <div class="panel-actions" style="justify-content: flex-end">
          <button class="btn" @click="editorVisible = false">取消</button>
          <button class="btn btn-primary" @click="saveEditor">保存</button>
        </div>
      </div>
    </div>
  </section>
</template>
