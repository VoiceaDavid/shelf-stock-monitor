"""Owner login and the start-up check of secrets.

The owner page uses HTTP Basic authentication (FastAPI's built-in HTTPBasic).
The browser asks for the username and password once; they are compared in
constant time. The password comes only from .env (OWNER_PASSWORD)."""
from __future__ import annotations

import secrets

from fastapi import Depends, HTTPException, status
from fastapi.security import HTTPBasic, HTTPBasicCredentials

from .config import Settings, get_settings

basic = HTTPBasic(realm="Shelf-Stock Monitor")

MIN_PASSWORD_LEN = 12
WEAK_VALUES = {"", "shelf", "password", "changeme", "admin", "secret"}


def require_owner(credentials: HTTPBasicCredentials = Depends(basic)) -> str:
    s = get_settings()
    ok_user = secrets.compare_digest(credentials.username.encode(), s.owner_username.encode())
    ok_pass = secrets.compare_digest(credentials.password.encode(), s.owner_password.encode())
    if not (ok_user and ok_pass and s.owner_password):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Wrong username or password",
            headers={"WWW-Authenticate": 'Basic realm="Shelf-Stock Monitor"'},
        )
    return credentials.username


class MissingSecret(RuntimeError):
    pass


def check_secrets(s: Settings) -> None:
    """Refuse to start with missing or weak secrets, instead of running open."""
    problems = []
    if len(s.owner_password) < MIN_PASSWORD_LEN or s.owner_password.lower() in WEAK_VALUES:
        problems.append(f"OWNER_PASSWORD must be set in .env (at least {MIN_PASSWORD_LEN} characters)")
    if s.mqtt_enabled and not s.mqtt_password:
        problems.append("MQTT_PASSWORD must be set in .env")
    if not s.shopify_dry_run and not (s.shopify_shop and s.shopify_client_id and s.shopify_client_secret):
        problems.append("SHOPIFY_SHOP, SHOPIFY_CLIENT_ID and SHOPIFY_CLIENT_SECRET must be set "
                        "(or set SHOPIFY_DRY_RUN=true)")
    if problems:
        raise MissingSecret("Not starting: " + " | ".join(problems) + ". Run ./scripts/install.sh")
