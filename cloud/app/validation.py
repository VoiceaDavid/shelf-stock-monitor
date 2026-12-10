"""Checks for everything that comes in from outside: MQTT messages from the
shelf devices and values typed into the owner page.

Pydantic models in strict mode: a field with the wrong type ("5" instead of 5),
a value out of range, a missing field or an unknown field makes the whole
message invalid, and the caller drops it."""
from __future__ import annotations

import json
import re
from typing import Literal

from pydantic import BaseModel, ConfigDict, Field, ValidationError

MAX_ITEMS = 20          # FR-01: up to 20 items per position
MAX_POSITIONS = 4       # one ESP32 reads up to 4 scales
MAX_PAYLOAD_BYTES = 2048
DEVICE_ID = re.compile(r"^[A-Za-z0-9_-]{1,64}$")
KINDS = {"event", "heartbeat", "calib"}


class _Strict(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid")


class EventMsg(_Strict):
    """shelf/<id>/event: a stable count change."""
    pos: int = Field(ge=1, le=MAX_POSITIONS)
    old: int | None = Field(default=None, ge=0, le=MAX_ITEMS)
    new: int = Field(ge=0, le=MAX_ITEMS)
    seq: int = Field(ge=0)
    ok: bool = True


class PositionState(_Strict):
    pos: int = Field(ge=1, le=MAX_POSITIONS)
    count: int = Field(ge=0, le=MAX_ITEMS)
    ok: bool = True
    calibrated: bool = False


class HeartbeatMsg(_Strict):
    """shelf/<id>/heartbeat: sent every 30 s."""
    uptime_s: int = Field(default=0, ge=0)
    rssi: int | None = Field(default=None, ge=-120, le=0)
    positions: list[PositionState] = Field(default_factory=list, max_length=MAX_POSITIONS)


class CalibMsg(_Strict):
    """shelf/<id>/calib: answer to a tare / calibrate command."""
    pos: int = Field(ge=1, le=MAX_POSITIONS)
    action: Literal["tare", "calibrate"]
    ok: bool
    msg: str = Field(default="", max_length=200)
    empty_raw: int | None = None
    raw_per_item: float | None = None
    count: int | None = Field(default=None, ge=0, le=MAX_ITEMS)


MODELS = {"event": EventMsg, "heartbeat": HeartbeatMsg, "calib": CalibMsg}


class InvalidMessage(ValueError):
    pass


def parse_message(topic: str, payload: bytes) -> tuple[str, str, BaseModel]:
    """Checks topic, size, JSON and fields. Returns (device_id, kind, model)
    or raises InvalidMessage with the reason."""
    parts = topic.split("/")
    if len(parts) != 3 or parts[0] != "shelf" or parts[2] not in KINDS:
        raise InvalidMessage(f"unknown topic {topic!r}")
    device_id, kind = parts[1], parts[2]
    if not DEVICE_ID.match(device_id):
        raise InvalidMessage("bad device id")
    if len(payload) > MAX_PAYLOAD_BYTES:
        raise InvalidMessage(f"payload too large ({len(payload)} bytes)")
    try:
        data = json.loads(payload)
    except ValueError as e:
        raise InvalidMessage("payload is not JSON") from e
    try:
        return device_id, kind, MODELS[kind].model_validate(data)
    except ValidationError as e:
        raise InvalidMessage(f"invalid {kind}: {e.error_count()} problem(s): "
                             + "; ".join(f"{'.'.join(map(str, x['loc']))} {x['msg']}" for x in e.errors())) from e


# ---------- owner page form ----------
VARIANT_VALUE = re.compile(
    r"^(gid://shopify/ProductVariant/\d+)\|(gid://shopify/InventoryItem/\d+)\|(.{1,255})$", re.S)


def parse_variant_choice(value: str) -> tuple[str, str, str]:
    """The link form sends 'variantId|inventoryItemId|title'. Only real
    Shopify ids are accepted."""
    m = VARIANT_VALUE.match(value or "")
    if not m:
        raise InvalidMessage("invalid product choice")
    variant_id, item_id, title = m.groups()
    title = title.strip()
    if not title or any(ord(c) < 32 for c in title):
        raise InvalidMessage("invalid product title")
    return variant_id, item_id, title
