import { http } from './http'
import { qs } from './devices'
import type { TableImportResult } from './types'
import type { KnowledgeAsk, KnowledgeChunk, KnowledgeDoc, KnowledgeHit } from './types3'

export const knowledgeApi = {
  docs: () => http.get<KnowledgeDoc[]>('/knowledge/documents' + qs({ limit: 500 })),
  createDoc: (d: { title: string; doc_type?: string | null; device_model_id?: number | null }) => http.post<KnowledgeDoc>('/knowledge/documents', d),
  removeDoc: (id: number) => http.del(`/knowledge/documents/${id}`),
  chunks: (id: number) => http.get<KnowledgeChunk[]>(`/knowledge/documents/${id}/chunks`),
  addChunk: (document_id: number, chunk_index: number, content: string) => http.post<KnowledgeChunk>('/knowledge/chunks', { document_id, chunk_index, content }, { timeout: 60000 }),
  search: (q: string, limit = 10) => http.get<KnowledgeHit[]>('/knowledge/search' + qs({ q, limit }), { timeout: 30000 }),
  ask: (question: string, device_id: number | null, lang: string, limit = 5) =>
    http.post<KnowledgeAsk>('/ai/knowledge/ask', { question, device_id, lang, limit }, { timeout: 180000 }),
  importFile: (f: File) => http.upload<TableImportResult>('/knowledge/documents/import', f),
  templateUrl: '/knowledge/documents/import/template',
}
