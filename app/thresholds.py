"""Per-metric units, plausibility limits, and betta-friendly status ranges.

Edit this file to tune what counts as ok / warning / alert. Nothing else
in the app hard-codes water-quality numbers.
"""
from dataclasses import dataclass
from enum import Enum


class Metric(str, Enum):
    temperature_f = "temperature_f"
    ph = "ph"
    ammonia_ppm = "ammonia_ppm"
    nitrite_ppm = "nitrite_ppm"
    nitrate_ppm = "nitrate_ppm"
    tds_ppm = "tds_ppm"


class Status(str, Enum):
    ok = "ok"
    warning = "warning"
    alert = "alert"


@dataclass(frozen=True)
class Spec:
    unit: str
    plausible_min: float  # reject anything outside (sensor glitch / typo)
    plausible_max: float
    ok_min: float
    ok_max: float
    warn_min: float
    warn_max: float


SPECS: dict[Metric, Spec] = {
    Metric.temperature_f: Spec("°F", 32, 120, 76, 82, 72, 86),
    Metric.ph: Spec("pH", 0, 14, 6.5, 7.5, 6.0, 8.0),
    Metric.ammonia_ppm: Spec("ppm", 0, 8, 0, 0, 0, 0.25),
    Metric.nitrite_ppm: Spec("ppm", 0, 10, 0, 0, 0, 0.25),
    Metric.nitrate_ppm: Spec("ppm", 0, 500, 0, 20, 0, 40),
    Metric.tds_ppm: Spec("ppm", 0, 2000, 0, 400, 0, 600),
}


def evaluate(metric: Metric, value: float) -> Status:
    s = SPECS[metric]
    if s.ok_min <= value <= s.ok_max:
        return Status.ok
    if s.warn_min <= value <= s.warn_max:
        return Status.warning
    return Status.alert
