#!/usr/bin/env python3
"""Offline IsolationForest trainer/exporter for the C++ stage-2 L3 scorer.

Training stays in Python (sklearn), exactly as app/services/anomaly.py
trains it: IsolationForest(n_estimators=150, contamination="auto",
random_state=42) on one device+component's own history. The trained model
is exported to ONNX (skl2onnx) so the C++ backend can score it with
ONNX Runtime (cpp/backend/src/onnx_if.cpp). The C++ side never trains and
never hand-writes an IsolationForest.

Usage:
    python3 export_if_onnx.py --values values.json --out device1_O2.onnx
    python3 export_if_onnx.py --synthetic --out device1_O2.onnx
    python3 export_if_onnx.py --synthetic --estimators 20 --out if_test.onnx

--values: JSON list of floats (training history).
--synthetic: train on N(10, 0.5), 200 points, seed 42 (demo / test fixture).
The export is verified in-process: ONNX Runtime labels must equal the
sklearn labels on a probe set (normal points + clear outliers).
"""
import argparse
import json
import sys

import numpy as np


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--values", help="JSON file with a list of training floats")
    ap.add_argument("--synthetic", action="store_true",
                    help="train on synthetic N(10, 0.5) data (test fixture)")
    ap.add_argument("--estimators", type=int, default=150)
    ap.add_argument("--out", required=True, help="output .onnx path")
    args = ap.parse_args()

    if args.values:
        with open(args.values) as f:
            train = np.asarray(json.load(f), dtype=float)
    elif args.synthetic:
        rng = np.random.default_rng(42)
        train = rng.normal(10.0, 0.5, size=200)
    else:
        ap.error("need --values or --synthetic")
    if len(train) < 20:
        print("need at least 20 training points", file=sys.stderr)
        return 1

    from sklearn.ensemble import IsolationForest
    model = IsolationForest(n_estimators=args.estimators,
                            contamination="auto", random_state=42)
    model.fit(train.reshape(-1, 1))

    from skl2onnx import to_onnx
    onx = to_onnx(model, train[:1].reshape(-1, 1).astype(np.float32),
                  target_opset={"": 14, "ai.onnx.ml": 3})
    with open(args.out, "wb") as f:
        f.write(onx.SerializeToString())

    # Verify: ONNX Runtime labels must match sklearn on a probe set.
    import onnxruntime as ort
    sess = ort.InferenceSession(args.out, providers=["CPUExecutionProvider"])
    probe = np.array([10.0, 10.2, 9.8, 25.0, -5.0, 10.1, 10.05, 30.0],
                     dtype=np.float32).reshape(-1, 1)
    sk = model.predict(probe)
    ort_labels = sess.run(None, {sess.get_inputs()[0].name: probe})[0].ravel()
    match = list(sk) == list(ort_labels)
    ratio = float((ort_labels == -1).mean())
    print(f"wrote {args.out} ({len(train)} points, {args.estimators} trees)")
    print(f"probe sklearn : {list(sk)}")
    print(f"probe onnx    : {list(ort_labels)}")
    print(f"labels match  : {match}; probe anomaly_ratio={ratio:.3f}")
    if not match:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
