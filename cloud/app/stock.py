"""Handling of messages from the shelf devices (IF-01).

These functions take a database session and plain dicts, so they are easy to
unit-test without MQTT or Shopify."""
from __future__ import annotations

import logging

from sqlalchemy import select
from sqlalchemy.exc import IntegrityError
from sqlalchemy.orm import Session

from .models import Device, Position, StockChange, utcnow
from .validation import CalibMsg, EventMsg, HeartbeatMsg, InvalidMessage

log = logging.getLogger(__name__)


def get_or_create_position(db: Session, device_id: str, channel: int) -> Position:
    device = db.get(Device, device_id)
    if device is None:
        device = Device(id=device_id)
        db.add(device)
        db.flush()
    pos = db.scalar(select(Position).where(Position.device_id == device_id, Position.channel == channel))
    if pos is None:
        pos = Position(device_id=device_id, channel=channel)
        db.add(pos)
        db.flush()
    return pos


def _validated(model, msg):
    """Accept a dict (tests, older callers) or an already validated model."""
    if isinstance(msg, model):
        return msg
    try:
        return model.model_validate(msg)
    except ValueError as e:
        raise InvalidMessage(str(e)) from e


def handle_event(db: Session, device_id: str, msg: dict | EventMsg) -> Position | None:
    """A count change from the shelf. Returns the position if the online stock
    must be updated, or None for a duplicate / invalid message."""
    try:
        ev = _validated(EventMsg, msg)
    except InvalidMessage:
        log.warning("rejected invalid event from %s: %s", device_id, msg)
        return None
    channel, new, seq, old = ev.pos, ev.new, ev.seq, ev.old

    pos = get_or_create_position(db, device_id, channel)
    try:
        with db.begin_nested():
            db.add(
                StockChange(
                    position_id=pos.id,
                    device_id=device_id,
                    seq=seq,
                    old_count=old,
                    new_count=new,
                    reason="restock" if old is not None and new > old else "taken",
                )
            )
    except IntegrityError:
        log.info("duplicate event %s #%s ignored", device_id, seq)
        db.commit()
        return None

    pos.count = new
    pos.status = "ok" if ev.ok else "unverified"
    pos.device.last_seen = utcnow()
    db.commit()
    return pos


def handle_heartbeat(db: Session, device_id: str, msg: dict | HeartbeatMsg) -> None:
    """Every 30 s: marks the device as seen and fills in counts of positions
    the cloud has not heard about yet (e.g. right after first start)."""
    try:
        hb = _validated(HeartbeatMsg, msg)
    except InvalidMessage:
        log.warning("rejected invalid heartbeat from %s", device_id)
        return
    for p in hb.positions:
        pos = get_or_create_position(db, device_id, p.pos)
        if pos.count is None:
            pos.count = p.count
        pos.calibrated = p.calibrated
        pos.status = "ok" if p.ok else "unverified"
    device = db.get(Device, device_id) or Device(id=device_id)
    device.last_seen = utcnow()
    device.rssi = hb.rssi
    db.add(device)
    db.commit()


def handle_calib(db: Session, device_id: str, msg: dict | CalibMsg) -> None:
    try:
        c = _validated(CalibMsg, msg)
    except InvalidMessage:
        log.warning("rejected invalid calibration reply from %s", device_id)
        return
    pos = get_or_create_position(db, device_id, c.pos)
    pos.last_message = f"{c.action}: {c.msg}"[:200]
    if c.ok:
        pos.raw_per_item = c.raw_per_item
        pos.calibrated = bool(pos.raw_per_item)
    db.commit()
