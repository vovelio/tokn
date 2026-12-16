"""Polza.ai v2 balance. Only available goes on the wire.

https://polza.ai/docs/api-reference/other/balance-v2.md
https://polza.ai/docs/api-reference/other/key
"""
import json
import re
import time
from datetime import datetime
from decimal import Decimal, DecimalException, ROUND_HALF_UP
from email.utils import parsedate_to_datetime
from http.client import HTTPException, HTTPSConnection


def _kopecks(value):
    # The API returns decimal RUB strings with up to eight fractional digits.
    if not isinstance(value, (str, int, Decimal)) or not re.fullmatch(
        r"-?[0-9]{1,16}(?:\.[0-9]{1,8})?", str(value)
    ):
        raise ValueError("Invalid money")
    return int((Decimal(value) * 100).to_integral_value(rounding=ROUND_HALF_UP))


def _retry_delay(header):
    if header:
        try:
            if re.fullmatch(r"[0-9]{1,18}", header.strip()):
                return max(60, int(header))
            return max(60, parsedate_to_datetime(header).timestamp() - time.time())
        except (ValueError, TypeError, OverflowError, OSError):
            pass
    return 120


def _get(key, path):
    # HTTPSConnection verifies certificates and never follows redirects.
    conn = HTTPSConnection("polza.ai", timeout=5)
    try:
        conn.request("GET", path, headers={"Authorization": "Bearer " + key})
        with conn.getresponse() as response:
            if response.status != 200:
                return response.status, response.getheader("Retry-After"), None
            raw = response.read(16385)
            if len(raw) > 16384:
                raise ValueError("Oversized response")
            return 200, None, json.loads(raw, parse_float=Decimal)
    finally:
        conn.close()


class Polza:
    """Single-worker collector. Recreate with a new key after HTTP 401."""

    def __init__(self, key: str, account: str = "main"):
        if not re.fullmatch(r"[!-~]+", key) or not re.fullmatch(r"[\w.-]{1,48}", account):
            raise ValueError("Invalid Polza configuration")
        if len(account.encode()) > 48:
            raise ValueError("Invalid account length")
        self._key = key
        self._account = account
        self._due = self._usage_due = 0.0
        self.usage_kopecks = {}
        self._balance = None
        self.status = "Нет данных"
        self.observed_at = None
        self.spent_kopecks = None  # Lifetime organization spending, when disclosed.

    def _update(self, data):
        if not isinstance(data, dict):
            raise ValueError("Invalid balance")
        available = _kopecks(data.get("available"))
        if "updatedAt" in data:
            stamp = data["updatedAt"]
            if not isinstance(stamp, str):
                raise ValueError("Invalid timestamp")
            if stamp.endswith("Z"):
                stamp = stamp[:-1] + "+00:00"
            dt = datetime.fromisoformat(stamp)
            if dt.tzinfo is None or dt.timestamp() < 0:
                raise ValueError("Invalid timestamp")
            observed = int(dt.timestamp())
        else:
            observed = int(time.time())
        try:
            self.spent_kopecks = _kopecks(data.get("spentAmount"))
        except ValueError:
            self.spent_kopecks = None
        self.observed_at = observed
        self._balance = {
            "provider": "polza", "account": self._account,
            "available_kopecks": available, "observed_at": observed,
        }
        self.status = "ok"

    def poll(self) -> list[dict]:
        """Retain the original observation on transient failures."""
        if time.monotonic() >= self._due:
            delay = 60
            self.status = "Нет данных"
            try:
                code, retry, data = _get(self._key, "/api/v2/balance")
                if code == 200:
                    self._update(data)
                    if time.monotonic() >= self._usage_due:
                        self._usage_due = time.monotonic() + 300
                        self.usage_kopecks = {}
                        code, retry, stats = _get(self._key, "/api/v1/key")
                        if code == 200 and isinstance(stats, dict):
                            # Drop masked key, creator ID and all other metadata.
                            self.usage_kopecks = {
                                period: _kopecks(stats.get(field))
                                for period, field in (
                                    ("daily", "usage_daily"), ("weekly", "usage_weekly"),
                                    ("monthly", "usage_monthly"), ("total", "usage"),
                                )
                            }
                if code == 401:
                    self.usage_kopecks = {}
                    self.status = "Нужен вход"
                    self._balance = self.spent_kopecks = self.observed_at = None
                    delay = float("inf")
                elif code == 429:
                    self.status = "Слишком много запросов"
                    delay = _retry_delay(retry)
            except (OSError, HTTPException, ValueError, RecursionError, OverflowError, DecimalException):
                # Never relay messages containing headers, URLs or response text.
                pass
            self._due = time.monotonic() + delay
        return [self._balance.copy()] if self._balance is not None else []
