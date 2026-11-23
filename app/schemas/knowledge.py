from datetime import datetime
from typing import Optional

from pydantic import BaseModel, ConfigDict


class KnowledgeDocumentCreate(BaseModel):
    title: str
    doc_type: Optional[str] = None
    file_path: Optional[str] = None
    device_model_id: Optional[int] = None
    uploaded_by: Optional[int] = None


class KnowledgeDocumentOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    title: str
    doc_type: Optional[str] = None
    file_path: Optional[str] = None
    device_model_id: Optional[int] = None
    uploaded_by: Optional[int] = None
    status: Optional[str] = None
    created_at: Optional[datetime] = None


class KnowledgeChunkCreate(BaseModel):
    document_id: int
    chunk_index: int = 0
    content: str
    # --- RAG 2.0 structured industrial metadata (all optional, backward compatible) ---
    device_family: Optional[str] = None
    device_model: Optional[str] = None
    component: Optional[str] = None
    alarm_code: Optional[str] = None
    fault_type: Optional[str] = None
    symptom: Optional[str] = None
    cause: Optional[str] = None
    solution: Optional[str] = None
    document_source: Optional[str] = None
    document_version: Optional[str] = None
    applicable_condition: Optional[str] = None
    authority_weight: Optional[float] = None
    is_active: Optional[int] = None


class KnowledgeChunkOut(BaseModel):
    model_config = ConfigDict(from_attributes=True)
    id: int
    document_id: int
    chunk_index: int
    content: str
    device_family: Optional[str] = None
    device_model: Optional[str] = None
    component: Optional[str] = None
    alarm_code: Optional[str] = None
    fault_type: Optional[str] = None
    symptom: Optional[str] = None
    cause: Optional[str] = None
    solution: Optional[str] = None
    document_source: Optional[str] = None
    document_version: Optional[str] = None
    applicable_condition: Optional[str] = None
    authority_weight: Optional[float] = None
    is_active: Optional[int] = None
    created_at: Optional[datetime] = None


class KnowledgeSearchResult(BaseModel):
    chunk_id: int
    document_id: int
    document_title: Optional[str] = None
    content: str
    score: float = 0.0
    # --- RAG 2.0 additions (old fields above unchanged) ---
    trace_id: Optional[str] = None
    document_source: Optional[str] = None
    document_version: Optional[str] = None
    device_model: Optional[str] = None
    component: Optional[str] = None
    alarm_code: Optional[str] = None
