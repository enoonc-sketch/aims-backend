from datetime import datetime
from typing import Optional

from pydantic import BaseModel, ConfigDict


class GatewayBase(BaseModel):
    gateway_code: str
    name: str
    ip_address: Optional[str] = None
    port: Optional[int] = None
    protocol: str = "MQTT"
    status: str = "offline"


class GatewayCreate(GatewayBase):
    pass


class GatewayUpdate(BaseModel):
    name: Optional[str] = None
    ip_address: Optional[str] = None
    port: Optional[int] = None
    protocol: Optional[str] = None
    status: Optional[str] = None


class GatewayOut(GatewayBase):
    model_config = ConfigDict(from_attributes=True)
    id: int
    last_heartbeat: Optional[datetime] = None
    created_at: datetime


class GatewayCreateOut(GatewayOut):
    """Create response: the per-gateway ingest key, shown exactly once.

    Security report H-03: only the hash is stored, so this is the only time
    the plaintext key exists — the operator must hand it to the edge
    forwarder now (or rotate it later). GatewayOut deliberately has no key.
    """

    ingest_key: str


class GatewayRotateKeyOut(BaseModel):
    """Rotate response: the fresh per-gateway ingest key, shown exactly once."""

    gateway_code: str
    ingest_key: str
