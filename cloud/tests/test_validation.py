"""Checking of incoming data: MQTT messages from devices and owner form input."""
import json

import pytest
from fastapi.testclient import TestClient
from sqlalchemy import func, select

from app.main import app
from app.models import StockChange
from app.stock import handle_event, handle_heartbeat
from app.validation import InvalidMessage, parse_message, parse_variant_choice
from conftest import owner_headers

GOOD_EVENT = {"pos": 1, "old": 7, "new": 6, "seq": 42, "ok": True}


def msg(d):
    return json.dumps(d).encode()


def test_good_event_is_accepted():
    device, kind, ev = parse_message("shelf/shelf-01/event", msg(GOOD_EVENT))
    assert (device, kind, ev.new, ev.seq) == ("shelf-01", "event", 6, 42)


@pytest.mark.parametrize("change", [
    {"pos": 0}, {"pos": 5},            # positions are 1..4
    {"new": -1}, {"new": 21},          # 0..20 items
    {"old": 99},
    {"seq": -3},
    {"new": "6"},                      # wrong type (strict)
    {"pos": 1.5},
    {"ok": "yes"},
    {"extra": "field"},                # unknown field
])
def test_bad_event_values_are_rejected(change):
    with pytest.raises(InvalidMessage):
        parse_message("shelf/shelf-01/event", msg({**GOOD_EVENT, **change}))


@pytest.mark.parametrize("missing", ["pos", "new", "seq"])
def test_event_with_missing_field_is_rejected(missing):
    d = dict(GOOD_EVENT)
    d.pop(missing)
    with pytest.raises(InvalidMessage):
        parse_message("shelf/shelf-01/event", msg(d))


@pytest.mark.parametrize("topic", [
    "shelf/shelf-01/unknown", "other/shelf-01/event", "shelf/event",
    "shelf/bad id!/event", "shelf/" + "x" * 65 + "/event",
])
def test_bad_topics_are_rejected(topic):
    with pytest.raises(InvalidMessage):
        parse_message(topic, msg(GOOD_EVENT))


def test_not_json_and_oversized_payloads_are_rejected():
    with pytest.raises(InvalidMessage, match="JSON"):
        parse_message("shelf/shelf-01/event", b"{not json")
    with pytest.raises(InvalidMessage, match="too large"):
        parse_message("shelf/shelf-01/event", b" " * 3000)


def test_heartbeat_and_calib_are_checked():
    parse_message("shelf/shelf-01/heartbeat", msg({"uptime_s": 30, "rssi": -60,
                  "positions": [{"pos": 1, "count": 6, "ok": True, "calibrated": True}]}))
    with pytest.raises(InvalidMessage):
        parse_message("shelf/shelf-01/heartbeat", msg({"positions": [{"pos": 1, "count": 500}]}))
    parse_message("shelf/shelf-01/calib", msg({"pos": 1, "action": "tare", "ok": True, "msg": "ok",
                  "empty_raw": 81234, "raw_per_item": 1042, "count": 0}))
    with pytest.raises(InvalidMessage):
        parse_message("shelf/shelf-01/calib", msg({"pos": 1, "action": "format-disk", "ok": True}))


def test_invalid_event_changes_nothing_in_the_database(db):
    assert handle_event(db, "shelf-01", {**GOOD_EVENT, "new": 999}) is None
    assert db.scalar(select(func.count()).select_from(StockChange)) == 0


def test_invalid_heartbeat_creates_nothing(db):
    handle_heartbeat(db, "shelf-01", {"positions": [{"pos": 9, "count": 1}]})
    assert db.scalar(select(func.count()).select_from(StockChange)) == 0


def test_variant_choice_must_be_real_shopify_ids():
    assert parse_variant_choice("gid://shopify/ProductVariant/1|gid://shopify/InventoryItem/2|Tea box") == (
        "gid://shopify/ProductVariant/1", "gid://shopify/InventoryItem/2", "Tea box")
    for bad in ["", "1|2|Tea", "gid://shopify/ProductVariant/x|gid://shopify/InventoryItem/2|Tea",
                "gid://shopify/ProductVariant/1|gid://shopify/InventoryItem/2|",
                "gid://shopify/ProductVariant/1|gid://shopify/InventoryItem/2|Tea\x00"]:
        with pytest.raises(InvalidMessage):
            parse_variant_choice(bad)


def test_link_form_rejects_bad_input(db):
    pos = handle_event(db, "shelf-01", GOOD_EVENT)
    good = "gid://shopify/ProductVariant/1|gid://shopify/InventoryItem/1|Chocolate bar 100 g"
    with TestClient(app, headers=owner_headers()) as c:
        assert c.post(f"/positions/{pos.id}/link", data={"variant": "hack|me", "threshold": 3}).status_code == 400
        assert c.post(f"/positions/{pos.id}/link", data={"variant": good, "threshold": 21}).status_code == 400
        assert c.post(f"/positions/{pos.id}/link", data={"variant": good, "threshold": -1}).status_code == 400
        assert c.post(f"/positions/{pos.id}/link", data={"variant": good, "threshold": "abc"}).status_code == 422
        assert c.post(f"/positions/{pos.id}/calibrate", data={"items": 0}).status_code == 400
        assert c.post(f"/positions/{pos.id}/calibrate", data={"items": 50}).status_code == 400
        assert c.post("/positions/999/tare").status_code == 404
