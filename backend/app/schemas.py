from datetime import datetime, timezone
from enum import Enum

from pydantic import BaseModel, Field, model_validator

from .thresholds import SPECS, Metric, Status


def utc_iso(dt: datetime | None = None, timespec: str = "seconds") -> str:
    """Normalize to UTC ISO-8601 (naive datetimes are assumed UTC)."""
    dt = dt or datetime.now(timezone.utc)
    if dt.tzinfo is None:
        dt = dt.replace(tzinfo=timezone.utc)
    return dt.astimezone(timezone.utc).isoformat(timespec=timespec)


class SourceType(str, Enum):
    sensor = "sensor"
    manual = "manual"
    import_ = "import"


class CareEventType(str, Enum):
    water_change = "water_change"
    feeding = "feeding"
    medication = "medication"
    filter_maintenance = "filter_maintenance"
    tank_clean = "tank_clean"
    water_test = "water_test"
    note = "note"


class TankIn(BaseModel):
    name: str = Field(min_length=1, max_length=80)
    volume_gallons: float | None = Field(default=None, gt=0, le=10000)
    notes: str | None = Field(default=None, max_length=1000)


class TankOut(TankIn):
    id: int
    created_at: str


class ReadingIn(BaseModel):
    tank_id: int
    metric: Metric
    value: float
    source_type: SourceType
    source_id: str = Field(min_length=1, max_length=64)
    recorded_at: datetime | None = None  # device may omit; server stamps "now"
    notes: str | None = Field(default=None, max_length=500)
    # Device-chosen id for this save. Re-sending the same client_ref (same tank, and for
    # readings the same source_id) is a no-op, so retries are safe without a clock.
    client_ref: str | None = Field(default=None, min_length=1, max_length=64)

    @model_validator(mode="after")
    def check_plausible(self):
        s = SPECS[self.metric]
        if not (s.plausible_min <= self.value <= s.plausible_max):
            raise ValueError(
                f"{self.metric.value} must be between {s.plausible_min} and "
                f"{s.plausible_max} {s.unit}"
            )
        return self


class BatchIn(BaseModel):
    readings: list[ReadingIn] = Field(min_length=1, max_length=100)


class ReadingOut(BaseModel):
    id: int
    tank_id: int
    metric: Metric
    value: float
    unit: str
    source_type: SourceType
    source_id: str
    status: Status
    recorded_at: str
    received_at: str
    notes: str | None


class BatchOut(BaseModel):
    stored: int
    duplicates: int


class CareEventIn(BaseModel):
    tank_id: int
    event_type: CareEventType
    amount_percent: float | None = Field(default=None, ge=0, le=100)
    notes: str | None = Field(default=None, max_length=1000)
    occurred_at: datetime | None = None
    # Device-chosen id for this save. Re-sending the same client_ref (same tank, and for
    # readings the same source_id) is a no-op, so retries are safe without a clock.
    client_ref: str | None = Field(default=None, min_length=1, max_length=64)


class CareEventOut(BaseModel):
    id: int
    tank_id: int
    event_type: CareEventType
    amount_percent: float | None
    notes: str | None
    occurred_at: str
    created_at: str
