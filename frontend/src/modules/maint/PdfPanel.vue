<script setup lang="ts">
import { ref } from 'vue';
import { http } from '@/services/http';
import { errMsg } from '@/modules/shared/format';

/**
 * 故障 PDF 导入面板（阶段 D 第五期）。
 * 旧页面：选 .pdf → POST /maintenance/fault-pdf/analyze（ai.run，multipart file，
 * 可带 component_name 查询参数）→ 文件名/页数/提取字符数/位号 + 命中行表
 * （命中行/关键词/报警码/测量值）。无命中时旧页面显示提示，本期一致。
 */

interface FaultPattern {
  line: string;
  keywords: string[];
  codes: string[];
  values: string[];
}

interface FaultPdfResult {
  filename: string;
  pages: number;
  chars: number;
  tags: string[];
  patterns: FaultPattern[];
  text_preview?: string;
}

const component = ref('');
const analyzing = ref(false);
const result = ref<FaultPdfResult | null>(null);
const error = ref('');
const fileInput = ref<HTMLInputElement | null>(null);

async function onFile(event: Event): Promise<void> {
  const input = event.target as HTMLInputElement;
  const file = input.files?.[0];
  input.value = '';
  if (!file) return;
  analyzing.value = true;
  error.value = '';
  result.value = null;
  try {
    const fd = new FormData();
    fd.append('file', file);
    const params = component.value.trim() ? { component_name: component.value.trim() } : undefined;
    result.value = (await http.post('/maintenance/fault-pdf/analyze', fd, { params })) as FaultPdfResult;
  } catch (e) {
    error.value = `解析失败：${errMsg(e)}`;
  } finally {
    analyzing.value = false;
  }
}
</script>

<template>
  <div>
    <div class="toolbar">
      <input v-model="component" class="input" placeholder="组分名（可选，如 CH4）" />
      <button v-permission="'ai.run'" class="btn btn-primary" :disabled="analyzing" @click="fileInput?.click()">
        {{ analyzing ? '解析中…' : '导入故障 PDF' }}
      </button>
      <input ref="fileInput" type="file" accept=".pdf" style="display: none" @change="onFile" />
    </div>
    <p class="muted">上传故障分析 PDF 报告，提取位号与报警命中行。</p>
    <p v-if="error" class="form-error">{{ error }}</p>
    <div v-if="result">
      <div class="alert-item alert-normal">
        <strong>{{ result.filename }}</strong> — 共 {{ result.pages }} 页，提取文本 {{ result.chars }} 字符
        <span v-if="result.tags?.length"> · 位号：{{ result.tags.join(', ') }}</span>
      </div>
      <table v-if="result.patterns?.length" class="table">
        <thead><tr><th>命中行</th><th>关键词</th><th>报警码</th><th>测量值</th></tr></thead>
        <tbody>
          <tr v-for="(p, i) in result.patterns" :key="i">
            <td class="cell-msg">{{ p.line }}</td>
            <td><span v-for="k in p.keywords" :key="k" class="tag tag-w" style="margin-right: 4px">{{ k }}</span></td>
            <td>{{ p.codes?.join(', ') || '-' }}</td>
            <td>{{ p.values?.join(', ') || '-' }}</td>
          </tr>
        </tbody>
      </table>
      <p v-else class="muted">未命中报警关键词。</p>
    </div>
  </div>
</template>
