import json, sys, math
sys.path.insert(0, "/home/hatch/workspace/aims-merge-final")
from datetime import datetime, timedelta, timezone
from app.services.forecasting import forecast, VerifiedForecastingEngine
from app.services.ts_profiler import TimeSeriesProfiler
from app.services.anomaly import MultiLayerAnomalyDetector, OperatingContext

base = datetime(2026, 11, 20, 0, 0, tzinfo=timezone.utc)
def ts(n, step=60):
    return [base + timedelta(seconds=i*step) for i in range(n)]

out = {}
# --- legacy forecast: linear-ish, noisy, trend series
series_lin = [20.0 + 0.5*i + (0.3 if i % 3 == 0 else -0.2) for i in range(30)]
series_flat = [10.0]*30
series_noisy = [5.0 + math.sin(i*0.7)*1.5 + (i%5)*0.1 for i in range(40)]
for name, vals in [("lin", series_lin), ("flat", series_flat), ("noisy", series_noisy)]:
    preds, model, meta = forecast(vals, 6)
    out[f"forecast_{name}"] = {"preds": preds, "model": model, "meta": meta}
    out[f"forecast_{name}_short"] = {"preds": forecast(vals[:5], 3)[0], "model": forecast(vals[:5], 3)[1]}
out["forecast_empty"] = {"preds": forecast([], 4)[0], "model": forecast([], 4)[1]}
out["forecast_one"] = {"preds": forecast([7.5], 3)[0], "model": forecast([7.5], 3)[1]}
out["forecast_two"] = {"preds": forecast([1.0, 2.0], 3)[0], "model": forecast([1.0, 2.0], 3)[1]}

# --- verified engine
eng = VerifiedForecastingEngine()
for name, vals in [("lin", series_lin), ("flat", series_flat), ("noisy", series_noisy)]:
    r = eng.forecast(f"1:O2", ts(len(vals)), vals, horizon_steps=12, expected_interval_sec=60.0)
    out[f"engine_{name}"] = r
# frozen -> REJECTED
frozen = [42.0]*30
out["engine_frozen"] = eng.forecast("1:O2", ts(30), frozen, horizon_steps=12, expected_interval_sec=60.0)
# too few -> REJECTED
out["engine_few"] = eng.forecast("1:O2", ts(4), [1.0, 2.0, 1.5, 1.8], horizon_steps=6, expected_interval_sec=60.0)
# irregular sampling -> DEGRADED (missing ratio high? build gaps)
irr_ts = ts(30); irr_ts = irr_ts[:10] + irr_ts[15:]
irr_vals = series_lin[:10] + series_lin[15:]
out["engine_irregular"] = eng.forecast("1:O2", irr_ts, irr_vals, horizon_steps=12, expected_interval_sec=60.0)

# --- profiler
prof = TimeSeriesProfiler(expected_interval_sec=60.0)
for name, t, v in [("lin", ts(30), series_lin), ("frozen", ts(30), frozen),
                   ("few", ts(4), [1.0,2.0,1.5,1.8]),
                   ("irregular", irr_ts, irr_vals)]:
    s, rep = prof.profile_and_align("1:O2", t, v, expected_interval_sec=60.0)
    out[f"profiler_{name}"] = {
        "sample_count": rep.sample_count, "is_regular_sampling": rep.is_regular_sampling,
        "irregular_ratio": rep.irregular_ratio, "missing_ratio": rep.missing_ratio,
        "is_frozen": rep.is_frozen, "frozen_duration_sec": rep.frozen_duration_sec,
        "has_step_change": rep.has_step_change, "step_change_indices": rep.step_change_indices,
        "drift_slope_per_hour": rep.drift_slope_per_hour, "dominant_period_sec": rep.dominant_period_sec,
        "is_usable_for_ai": rep.is_usable_for_ai, "rejection_reasons": rep.rejection_reasons,
        "aligned_values": [float(x) for x in s.values],
        "aligned_times": [x.isoformat() for x in s.index],
    }

# --- anomaly detector (no trained model, no db)
det = MultiLayerAnomalyDetector()
shift = [10.0]*15 + [10.0 + 0.8*i for i in range(15)]  # level shift
spike = [10.0]*29 + [25.0]
normal = [10.0 + 0.1*math.sin(i) for i in range(30)]
for name, vals, limits in [("shift", shift, {}), ("spike", spike, {"high_limit": 20.0}),
                            ("normal", normal, {}), ("limits_low", normal, {"low_limit": 11.0})]:
    r = det.detect("1:O2", ts(len(vals)), vals, limits=limits)
    out[f"anomaly_{name}"] = r
# decouple heuristic
corr_vals = [10.0 + 0.05*i for i in range(30)]
co = {"CO": [5.0]*30}
r = det.detect("1:O2", ts(30), corr_vals, correlated_series=co,
               context=OperatingContext(sample_flow=0.1))
out["anomaly_decouple"] = r
# suppressed by calibrating context
r = det.detect("1:O2", ts(30), spike, limits={"high_limit": 20.0},
               context=OperatingContext(quality="calibrating"))
out["anomaly_suppressed"] = r
with open("/home/hatch/workspace/aims-merge-final/cpp/tests/data/stage2_golden.json", "w") as f:
    json.dump(out, f, ensure_ascii=False, indent=1, default=str)
print("golden written, keys:", len(out))
print(json.dumps({k: (v.get("model_name") if isinstance(v, dict) else v) for k, v in out.items() if k.startswith("engine")}, indent=1, default=str))
