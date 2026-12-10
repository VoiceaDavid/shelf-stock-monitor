"""Owner login and secrets management."""
import pytest
from fastapi.testclient import TestClient

from app.config import Settings
from app.main import app
from app.security import MissingSecret, check_secrets
from conftest import owner_headers

PROTECTED = [
    ("get", "/"),
    ("get", "/api/positions"),
    ("get", "/positions/1/link"),
    ("post", "/positions/1/link"),
    ("post", "/positions/1/unlink"),
    ("post", "/positions/1/tare"),
    ("post", "/positions/1/calibrate"),
    ("post", "/positions/1/sync"),
]


@pytest.mark.parametrize("method,path", PROTECTED)
def test_every_owner_route_needs_login(db, method, path):
    with TestClient(app) as c:
        r = getattr(c, method)(path)
    assert r.status_code == 401
    assert r.headers["www-authenticate"].startswith("Basic")


def test_wrong_password_is_refused(db):
    with TestClient(app, headers=owner_headers(password="wrong-password-000")) as c:
        assert c.get("/api/positions").status_code == 401


def test_wrong_username_is_refused(db):
    with TestClient(app, headers=owner_headers(user="admin")) as c:
        assert c.get("/api/positions").status_code == 401


def test_right_login_is_accepted(db):
    with TestClient(app, headers=owner_headers()) as c:
        assert c.get("/api/positions").status_code == 200


def test_health_is_public(db):
    with TestClient(app) as c:
        assert c.get("/health").status_code == 200


def settings(**kw):
    base = dict(owner_password="a-long-owner-password", mqtt_enabled=True, mqtt_password="mqtt-secret",
                shopify_dry_run=True, database_url="sqlite:///./test.db")
    base.update(kw)
    return Settings(_env_file=None, **base)


def test_good_secrets_pass():
    check_secrets(settings())


@pytest.mark.parametrize("pw", ["", "short", "password", "changeme"])
def test_missing_or_weak_owner_password_stops_start(pw):
    with pytest.raises(MissingSecret, match="OWNER_PASSWORD"):
        check_secrets(settings(owner_password=pw))


def test_missing_mqtt_password_stops_start():
    with pytest.raises(MissingSecret, match="MQTT_PASSWORD"):
        check_secrets(settings(mqtt_password=""))


def test_real_shopify_mode_needs_its_keys():
    with pytest.raises(MissingSecret, match="SHOPIFY"):
        check_secrets(settings(shopify_dry_run=False, shopify_shop="", shopify_client_id="", shopify_client_secret=""))
    check_secrets(settings(shopify_dry_run=False, shopify_shop="demo.myshopify.com",
                           shopify_client_id="id", shopify_client_secret="secret"))
