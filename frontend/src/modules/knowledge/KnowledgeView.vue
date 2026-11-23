<script setup lang="ts">
import { onMounted, ref } from 'vue';
import { http } from '@/services/http';

/**
 * 知识库模块（阶段 D 第四期）。
 * 旧页面（frontend_src/html/pages/know.html + js/12-ai-studio/03-rag-and-lab.js
 * searchKB/askRAG + js/14-knowledge-ops.js）三个页签：
 *   - Search：输入即调 GET /knowledge/search?q=，展示标题+正文；
 *   - Upload：下载导入模板、批量导入（POST /knowledge/documents/import，
 *     knowledge.write）、已导入文档列表（GET /knowledge/documents?limit=50）；
 *   - RAG Chat：POST /ai/knowledge/ask（ai.run），展示回答+引用来源+未接地警告，
 *     可勾选带上 AI 中心所选设备的实时数据。
 * 阶段 B 增量：搜索结果带 trace_id 与来源/版本/型号/部件/报警码元数据，
 * 本期在结果卡片上展示，并可展开查看条目详情（GET /knowledge/documents/{id}/chunks
 * 的 KnowledgeChunkOut 含处置步骤 solution/根因/现象等结构化字段——搜索接口本身
 * 不返回 solution，故展开时按 chunk_id 匹配取详情，不新增后端接口）。
 * 另补：搜索过滤（device_model/component/alarm_code 后端已支持）、删除文档、
 * 手动新增文档+条目（走既有 POST /documents 与 POST /chunks，均 knowledge.write）。
 * RAG 页签的设备范围：旧页面用 AI 中心选择器状态，Vue 版改为本页设备下拉。
 */

interface KnowledgeSearchResult {
  chunk_id: number;
  document_id: number;
  document_title?: string | null;
  content: string;
  score: number;
  trace_id?: string | null;
  document_source?: string | null;
  document_version?: string | null;
  device_model?: string | null;
  component?: string | null;
  alarm_code?: string | null;
}

interface KnowledgeChunkOut {
  id: number;
  document_id: number;
  chunk_index: number;
  content: string;
  device_family?: string | null;
  device_model?: string | null;
  component?: string | null;
  alarm_code?: string | null;
  fault_type?: string | null;
  symptom?: string | null;
  cause?: string | null;
  solution?: string | null;
  document_source?: string | null;
  document_version?: string | null;
  applicable_condition?: string | null;
  authority_weight?: number | null;
  is_active?: number | null;
  created_at?: string | null;
}

interface KnowledgeDocumentOut {
  id: number;
  title: string;
  doc_type?: string | null;
  status?: string | null;
  created_at?: string | null;
}

interface TableImportResult {
  file_name: string;
  row_count: number;
  inserted: number;
  updated: number;
  skipped: number;
  status: string;
  warnings: string[];
}

interface KnowledgeAskResult {
  answer: string;
  generated_by: string;
  grounded: boolean;
  sources: Array<{ title?: string; document_title?: string; score?: number }>;
  live_context_used: boolean;
  notes: string[];
}

const tab = ref<'search' | 'upload' | 'rag'>('search');

// ---------- Search ----------
const searchQ = ref('');
const filterModel = ref('');
const filterComponent = ref('');
const filterAlarmCode = ref('');
const searchResults = ref<KnowledgeSearchResult[]>([]);
const searchLoading = ref(false);
const searchError = ref('');
const searched = ref(false);
const expandedChunk = ref<KnowledgeChunkOut | null>(null);
const expandedFor = ref<number | null>(null);
const chunkCache = ref<Map<number, KnowledgeChunkOut[]>>(new Map());

let searchTimer: ReturnType<typeof setTimeout> | null = null;

function onSearchInput(): void {
  if (searchTimer) clearTimeout(searchTimer);
  searchTimer = setTimeout(() => void runSearch(), 300);
}

async function runSearch(): Promise<void> {
  const q = searchQ.value.trim();
  searched.value = true;
  expandedChunk.value = null;
  expandedFor.value = null;
  if (!q) {
    searchResults.value = [];
    return;
  }
  searchLoading.value = true;
  searchError.value = '';
  try {
    const params: Record<string, string | number> = { q, limit: 10 };
    if (filterModel.value.trim()) params.device_model = filterModel.value.trim();
    if (filterComponent.value.trim()) params.component = filterComponent.value.trim();
    if (filterAlarmCode.value.trim()) params.alarm_code = filterAlarmCode.value.trim();
    const rows = (await http.get('/knowledge/search', { params })) as KnowledgeSearchResult[];
    searchResults.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    searchResults.value = [];
    searchError.value = e instanceof Error ? e.message : '搜索失败';
  } finally {
    searchLoading.value = false;
  }
}

async function toggleChunkDetail(r: KnowledgeSearchResult): Promise<void> {
  if (expandedFor.value === r.chunk_id) {
    expandedFor.value = null;
    expandedChunk.value = null;
    return;
  }
  expandedFor.value = r.chunk_id;
  expandedChunk.value = null;
  try {
    let chunks = chunkCache.value.get(r.document_id);
    if (!chunks) {
      chunks = (await http.get(`/knowledge/documents/${r.document_id}/chunks`)) as KnowledgeChunkOut[];
      chunkCache.value.set(r.document_id, Array.isArray(chunks) ? chunks : []);
    }
    expandedChunk.value = chunks.find((c) => c.id === r.chunk_id) ?? null;
  } catch {
    expandedChunk.value = null;
  }
}

// ---------- Upload ----------
const docs = ref<KnowledgeDocumentOut[]>([]);
const docsError = ref('');
const uploadStatus = ref('');
const docFileInput = ref<HTMLInputElement | null>(null);

function downloadTemplate(): void {
  window.open('/api/v1/knowledge/documents/import/template', '_blank');
}

async function loadDocs(): Promise<void> {
  docsError.value = '';
  try {
    const rows = (await http.get('/knowledge/documents', { params: { limit: 50 } })) as KnowledgeDocumentOut[];
    docs.value = Array.isArray(rows) ? rows : [];
  } catch (e) {
    docsError.value = e instanceof Error ? e.message : '文档列表加载失败';
  }
}

async function uploadDocs(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  uploadStatus.value = '导入中…';
  try {
    const fd = new FormData();
    fd.append('file', file);
    const r = (await http.post('/knowledge/documents/import', fd)) as TableImportResult;
    uploadStatus.value = `导入完成：共 ${r.row_count} 行，新增 ${r.inserted}，跳过 ${r.skipped}${r.warnings?.length ? `；警告：${r.warnings.join('；')}` : ''}`;
    await loadDocs();
  } catch (e) {
    uploadStatus.value = `导入失败：${e instanceof Error ? e.message : e}`;
  }
}

async function deleteDoc(d: KnowledgeDocumentOut): Promise<void> {
  if (!window.confirm(`确认删除文档「${d.title}」？其知识条目将一并删除。`)) return;
  try {
    await http.delete(`/knowledge/documents/${d.id}`);
    await loadDocs();
  } catch (e) {
    docsError.value = `删除失败：${e instanceof Error ? e.message : e}`;
  }
}

// 手动新增（文档 + 一条带结构化元数据的条目）
const manualVisible = ref(false);
const manual = ref({
  title: '', doc_type: '', content: '',
  device_family: '', device_model: '', component: '', alarm_code: '',
  fault_type: '', symptom: '', cause: '', solution: '',
  document_source: '', document_version: '', applicable_condition: '',
});
const manualMsg = ref('');

async function saveManual(): Promise<void> {
  manualMsg.value = '';
  if (!manual.value.title.trim() || !manual.value.content.trim()) {
    manualMsg.value = '标题与正文必填。';
    return;
  }
  try {
    const doc = (await http.post('/knowledge/documents', {
      title: manual.value.title.trim(),
      doc_type: manual.value.doc_type.trim() || null,
    })) as KnowledgeDocumentOut;
    const chunkBody: Record<string, unknown> = {
      document_id: doc.id,
      chunk_index: 0,
      content: manual.value.content.trim(),
    };
    for (const k of [
      'device_family', 'device_model', 'component', 'alarm_code', 'fault_type',
      'symptom', 'cause', 'solution', 'document_source', 'document_version', 'applicable_condition',
    ] as const) {
      const v = manual.value[k].trim();
      if (v) chunkBody[k] = v;
    }
    await http.post('/knowledge/chunks', chunkBody);
    manualMsg.value = '已新增文档与条目。';
    manualVisible.value = false;
    manual.value = {
      title: '', doc_type: '', content: '',
      device_family: '', device_model: '', component: '', alarm_code: '',
      fault_type: '', symptom: '', cause: '', solution: '',
      document_source: '', document_version: '', applicable_condition: '',
    };
    await loadDocs();
  } catch (e) {
    manualMsg.value = `保存失败：${e instanceof Error ? e.message : e}`;
  }
}

// ---------- RAG Chat ----------
interface DeviceLite {
  id: number;
  device_code: string;
  name: string;
}

const ragQuestion = ref('');
const ragDevices = ref<DeviceLite[]>([]);
const ragDeviceId = ref('');
const ragRunning = ref(false);
const ragResult = ref<KnowledgeAskResult | null>(null);
const ragError = ref('');

async function loadRagDevices(): Promise<void> {
  try {
    const rows = (await http.get('/devices', { params: { limit: 200 } })) as DeviceLite[];
    ragDevices.value = Array.isArray(rows) ? rows : [];
  } catch {
    ragDevices.value = [];
  }
}

async function askRag(): Promise<void> {
  const q = ragQuestion.value.trim();
  if (!q || ragRunning.value) return;
  ragError.value = '';
  ragResult.value = null;
  ragRunning.value = true;
  try {
    ragResult.value = (await http.post(
      '/ai/knowledge/ask',
      { question: q, lang: 'zh', device_id: ragDeviceId.value ? Number(ragDeviceId.value) : null },
      { timeout: 180000 },
    )) as KnowledgeAskResult;
  } catch (e) {
    ragError.value = `请求失败：${e instanceof Error ? e.message : e}`;
  } finally {
    ragRunning.value = false;
  }
}

function switchTab(next: 'search' | 'upload' | 'rag'): void {
  tab.value = next;
  if (next === 'upload') void loadDocs();
  if (next === 'rag' && ragDevices.value.length === 0) void loadRagDevices();
}

onMounted(loadDocs);
</script>

<template>
  <section class="page">
    <div class="page-head">
      <h2>知识库</h2>
    </div>

    <div class="tabs">
      <button class="tab-btn" :class="{ active: tab === 'search' }" @click="switchTab('search')">Search</button>
      <button class="tab-btn" :class="{ active: tab === 'upload' }" @click="switchTab('upload')">Upload</button>
      <button class="tab-btn" :class="{ active: tab === 'rag' }" @click="switchTab('rag')">RAG Chat</button>
    </div>

    <!-- Search -->
    <div v-if="tab === 'search'">
      <input
        v-model="searchQ"
        type="text"
        placeholder="Search knowledge base..."
        class="input"
        style="width: 100%; padding: 12px; margin-bottom: 10px"
        @input="onSearchInput"
      />
      <div class="toolbar">
        <input v-model="filterModel" class="input" placeholder="型号过滤（如 GC-2000）" @change="runSearch" />
        <input v-model="filterComponent" class="input" placeholder="部件过滤" @change="runSearch" />
        <input v-model="filterAlarmCode" class="input" placeholder="报警码过滤" @change="runSearch" />
        <button class="btn btn-primary" @click="runSearch">搜索</button>
      </div>
      <p v-if="searchLoading" class="muted">搜索中…</p>
      <p v-else-if="searchError" class="form-error">{{ searchError }}</p>
      <template v-else>
        <div v-for="r in searchResults" :key="r.chunk_id" class="knowledge-item">
          <h4>{{ r.document_title || '(untitled)' }}</h4>
          <p>{{ r.content }}</p>
          <div class="kb-meta">
            <span class="ai-pill">相关度 {{ r.score }}</span>
            <span v-if="r.device_model" class="ai-pill">型号：{{ r.device_model }}</span>
            <span v-if="r.component" class="ai-pill">部件：{{ r.component }}</span>
            <span v-if="r.alarm_code" class="ai-pill">报警码：{{ r.alarm_code }}</span>
            <span v-if="r.document_source" class="ai-pill">来源：{{ r.document_source }}</span>
            <span v-if="r.document_version" class="ai-pill">版本：{{ r.document_version }}</span>
            <span v-if="r.trace_id" class="muted">trace: {{ r.trace_id }}</span>
            <button class="btn btn-link" @click="toggleChunkDetail(r)">
              {{ expandedFor === r.chunk_id ? '收起详情' : '查看详情' }}
            </button>
          </div>
          <div v-if="expandedFor === r.chunk_id" class="kb-detail">
            <p v-if="!expandedChunk" class="muted">条目详情加载中或不可用。</p>
            <template v-else>
              <div class="detail-grid">
                <span v-if="expandedChunk.device_family">设备系列：{{ expandedChunk.device_family }}</span>
                <span v-if="expandedChunk.fault_type">故障类别：{{ expandedChunk.fault_type }}</span>
                <span v-if="expandedChunk.symptom">现象：{{ expandedChunk.symptom }}</span>
                <span v-if="expandedChunk.cause">根因：{{ expandedChunk.cause }}</span>
                <span v-if="expandedChunk.applicable_condition">适用工况：{{ expandedChunk.applicable_condition }}</span>
                <span v-if="expandedChunk.authority_weight != null">权威权重：{{ expandedChunk.authority_weight }}</span>
              </div>
              <p v-if="expandedChunk.solution"><b>处置步骤：</b>{{ expandedChunk.solution }}</p>
            </template>
          </div>
        </div>
        <p v-if="searched && searchResults.length === 0" class="muted" style="text-align: center; padding: 40px">No results found</p>
      </template>
    </div>

    <!-- Upload -->
    <div v-else-if="tab === 'upload'">
      <div class="toolbar">
        <button class="btn btn-link" @click="downloadTemplate">下载导入模板</button>
        <button v-permission="'knowledge.write'" class="btn btn-primary" @click="docFileInput?.click()">批量导入</button>
        <button v-permission="'knowledge.write'" class="btn" @click="manualVisible = !manualVisible">手动新增</button>
        <input ref="docFileInput" type="file" accept=".csv,.xlsx,.xls" style="display: none" @change="uploadDocs" />
      </div>
      <p class="muted">批量导入：每行一篇文档，支持 .csv / .xlsx / .xls（标题+内容两列，自动识别中英文表头；可选列：设备型号/部件/报警码/故障类别/现象/根因/处置/来源/版本/工况）。</p>
      <p v-if="uploadStatus" class="muted">{{ uploadStatus }}</p>

      <div v-if="manualVisible" class="panel">
        <h3>手动新增文档与条目</h3>
        <div class="form-grid">
          <label>标题 *<input v-model="manual.title" class="input" /></label>
          <label>类型<input v-model="manual.doc_type" class="input" placeholder="如 SOP" /></label>
          <label>设备系列<input v-model="manual.device_family" class="input" /></label>
          <label>设备型号<input v-model="manual.device_model" class="input" /></label>
          <label>部件<input v-model="manual.component" class="input" /></label>
          <label>报警码<input v-model="manual.alarm_code" class="input" /></label>
          <label>故障类别<input v-model="manual.fault_type" class="input" /></label>
          <label>现象<input v-model="manual.symptom" class="input" /></label>
          <label>根因<input v-model="manual.cause" class="input" /></label>
          <label>处置步骤<input v-model="manual.solution" class="input" /></label>
          <label>文档来源<input v-model="manual.document_source" class="input" /></label>
          <label>文档版本<input v-model="manual.document_version" class="input" /></label>
          <label>适用工况<input v-model="manual.applicable_condition" class="input" /></label>
        </div>
        <label style="display: block; margin-top: 10px">正文 *
          <textarea v-model="manual.content" class="input" rows="5" style="width: 100%"></textarea>
        </label>
        <p v-if="manualMsg" class="form-error">{{ manualMsg }}</p>
        <div class="panel-actions">
          <button class="btn btn-primary" @click="saveManual">保存</button>
          <button class="btn" @click="manualVisible = false">取消</button>
        </div>
      </div>

      <p v-if="docsError" class="form-error">{{ docsError }}</p>
      <div style="margin-top: 16px">
        <div class="muted" style="font-size: 13px; margin-bottom: 8px">已导入文档（共 {{ docs.length }} 篇）：</div>
        <div v-for="d in docs" :key="d.id" class="knowledge-item">
          <h4>{{ d.title }}</h4>
          <p class="muted" style="font-size: 12px">
            {{ d.doc_type || '-' }} · {{ d.status || '' }}
            <button v-permission="'knowledge.write'" class="btn btn-link" @click="deleteDoc(d)">删除</button>
          </p>
        </div>
        <p v-if="docs.length === 0" class="muted">暂无文档</p>
      </div>
    </div>

    <!-- RAG Chat -->
    <div v-else>
      <label style="display: block; font-size: 13px; margin-bottom: 6px">Your Question</label>
      <input
        v-model="ragQuestion"
        type="text"
        class="input"
        style="width: 100%"
        placeholder="Ask about analyzer maintenance..."
        @keydown.enter="askRag"
      />
      <div class="toolbar" style="margin-top: 10px">
        <label class="check-label">同时使用所选设备的实时数据：
          <select v-model="ragDeviceId" class="input">
            <option value="">（不带设备数据）</option>
            <option v-for="d in ragDevices" :key="d.id" :value="String(d.id)">{{ d.device_code }} · {{ d.name }}</option>
          </select>
        </label>
        <button v-permission="'ai.run'" class="btn btn-primary" :disabled="ragRunning" @click="askRag">
          {{ ragRunning ? '处理中…' : 'Ask' }}
        </button>
      </div>
      <p v-if="ragError" class="form-error">{{ ragError }}</p>
      <div v-if="ragResult" class="panel" style="margin-top: 16px">
        <div v-if="!ragResult.grounded" class="alert-item alert-warning">知识库中没有找到足够相关的内容，以下回答未接地（仅供参考）。</div>
        <div style="white-space: pre-wrap">{{ ragResult.answer }}</div>
        <div v-if="ragResult.sources?.length" class="ai-meta" style="margin-top: 8px">
          <b>引用来源：</b>
          <div v-for="(s, i) in ragResult.sources" :key="i">
            [{{ i + 1 }}] {{ s.title || s.document_title || '' }} <span class="muted">({{ s.score ?? '' }})</span>
          </div>
        </div>
        <div v-for="(n, i) in ragResult.notes ?? []" :key="i" class="muted" style="font-size: 12px">{{ n }}</div>
      </div>
    </div>
  </section>
</template>
