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


class GatewayCreatedOut(GatewayOut):
    """建网关的响应（H-03）：多带一次性明文采集密钥，只在本次响应出现，
    服务端只存哈希，之后任何接口都不会再返回它。"""

    ingest_key: str


class GatewayKeyOut(BaseModel):
    """轮换密钥的响应（H-03）：新明文密钥只出现这一次，旧密钥立即失效。"""

    gateway_id: int
    gateway_code: str
    ingest_key: str
