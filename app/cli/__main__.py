"""Operator CLI — the only supported way to create/recover accounts.

    python -m app.cli gen-secret                      # print a fresh SECRET_KEY value
    python -m app.cli create-admin --username ops     # prompts for the password
    python -m app.cli reset-password --username ops   # also signs the user out everywhere
    python -m app.cli unlock --username ops           # clear login-failure lockout
    python -m app.cli retrain-anomaly [--dry-run]     # re-sign/retrain anomaly models (1.0.14-p1)

Non-interactive use (CI/provisioning): `--password-env VAR` reads the password from an
environment variable instead of prompting (never pass passwords on the command line).
All account changes are written to the audit log (user_id NULL, action CLI_*).
"""
from __future__ import annotations

import argparse
import getpass
import os
import secrets
import sys
from datetime import datetime, timezone


def _read_password(args) -> str:
    if args.password_env:
        pw = os.environ.get(args.password_env, "")
        if not pw:
            sys.exit(f"Environment variable {args.password_env} is empty or not set")
        return pw
    first = getpass.getpass("New password: ")
    if first != getpass.getpass("Repeat password: "):
        sys.exit("Passwords do not match")
    return first


def _session():
    from app.db.init_db import create_tables
    from app.db.session import get_session_factory

    create_tables()
    return get_session_factory()()


def cmd_gen_secret(_args) -> int:
    print(secrets.token_urlsafe(64))
    return 0


def cmd_create_admin(args) -> int:
    from sqlalchemy import select

    from app.core.security import hash_password, validate_password_strength
    from app.db.init_db import _seed_permissions, _seed_roles
    from app.models.system import Role, User, UserRole
    from app.services.audit import record_audit

    password = _read_password(args)
    try:
        validate_password_strength(password, args.username)
    except ValueError as e:
        sys.exit(f"Password rejected: {e}")

    db = _session()
    try:
        _seed_roles(db)
        _seed_permissions(db)
        if db.scalar(select(User).where(User.username == args.username)):
            sys.exit(f"User {args.username!r} already exists (use reset-password)")
        user = User(username=args.username, hashed_password=hash_password(password),
                    full_name=args.full_name, email=args.email, is_superuser=True)
        db.add(user)
        db.flush()
        role = db.scalar(select(Role).where(Role.code == "admin"))
        if role is not None:
            db.add(UserRole(user_id=user.id, role_id=role.id))
        record_audit(db, user_id=None, action="CLI_CREATE_ADMIN", entity="users", entity_id=user.id,
                     detail={"username": user.username})
        db.commit()
        print(f"Administrator {args.username!r} created.")
        return 0
    finally:
        db.close()


def cmd_reset_password(args) -> int:
    from sqlalchemy import delete, select

    from app.core.security import hash_password, validate_password_strength
    from app.models.system import LoginFailure, User
    from app.services.audit import record_audit
    from app.services.auth_sessions import revoke_all_for_user

    password = _read_password(args)
    try:
        validate_password_strength(password, args.username)
    except ValueError as e:
        sys.exit(f"Password rejected: {e}")

    db = _session()
    try:
        user = db.scalar(select(User).where(User.username == args.username))
        if user is None:
            sys.exit(f"User {args.username!r} not found")
        user.hashed_password = hash_password(password)
        user.is_active = True
        revoked = revoke_all_for_user(db, user.id, datetime.now(timezone.utc))
        db.execute(delete(LoginFailure).where(LoginFailure.username == args.username.strip().lower()))
        record_audit(db, user_id=None, action="CLI_RESET_PASSWORD", entity="users", entity_id=user.id,
                     detail={"username": user.username, "sessions_revoked": revoked})
        db.commit()
        print(f"Password for {args.username!r} reset; {revoked} session(s) revoked.")
        return 0
    finally:
        db.close()


def cmd_unlock(args) -> int:
    from sqlalchemy import delete

    from app.models.system import LoginFailure
    from app.services.audit import record_audit

    db = _session()
    try:
        n = db.execute(delete(LoginFailure).where(LoginFailure.username == args.username.strip().lower())).rowcount
        record_audit(db, user_id=None, action="CLI_UNLOCK", entity="users", detail={"username": args.username})
        db.commit()
        print(f"Cleared {n or 0} recorded failure(s) for {args.username!r}.")
        return 0
    finally:
        db.close()


def cmd_retrain_anomaly(args) -> int:
    """补丁 1.0.14-p1：模型加签名校验后，旧的无签名 .joblib 会被拒绝加载。
    本命令为需要的 (设备, 组分) 重新训练并签名。

    默认只处理"有旧模型文件但签名缺失/无效"的组合；--all 则对所有有足够历史数据的
    组合训练。旧文件先改名为 .unsigned.bak（不删除，可回滚），训练成功才算完成。
    训练数据与 /ai/diagnosis/train 接口完全一致（同一个 _recent_values 过滤规则）。
    """
    import re as _re
    import time as _time

    from sqlalchemy import select

    from app.api.v1.ai import _recent_values
    from app.models.device import Device
    from app.models.measurement import Measurement
    from app.services import anomaly
    from app.services.audit import record_audit

    db = _session()
    try:
        devices = {d.id: d for d in db.scalars(select(Device)).all()}
        if args.device:
            devices = {k: v for k, v in devices.items() if k in set(args.device)}
        pairs = db.execute(
            select(Measurement.device_id, Measurement.component_name)
            .where(Measurement.device_id.in_(list(devices) or [-1]))
            .distinct()
        ).all()

        # 磁盘上存在、但数据库里已无对应组分的旧模型也要报告出来
        model_dir = anomaly._model_path(0, "x").parent
        on_disk = {p for p in model_dir.glob("device*_*.joblib")}

        todo, skipped = [], 0
        for dev_id, comp in sorted(pairs):
            path = anomaly._model_path(dev_id, comp)
            on_disk.discard(path)
            has_model = path.is_file()
            valid = has_model and anomaly._read_verified(path) is not None
            if valid and not args.force:
                skipped += 1
                continue
            if has_model or args.all:
                todo.append((dev_id, comp, path, has_model))

        print(f"设备 {len(devices)} 台，组分组合 {len(pairs)} 个；已签名有效 {skipped} 个；待处理 {len(todo)} 个")
        for p in sorted(on_disk):
            print(f"  [孤立] {p.name}：数据库中已无对应设备/组分，未处理")

        ok = fail = 0
        failed = []
        for i, (dev_id, comp, path, has_model) in enumerate(todo, 1):
            values = _recent_values(db, dev_id, comp, hours=24 * args.days)
            tag = f"[{i}/{len(todo)}] {devices[dev_id].device_code} {comp}"
            if len(values) < anomaly.MIN_TRAINING_POINTS:
                print(f"  {tag}：数据不足（{len(values)} < {anomaly.MIN_TRAINING_POINTS}），跳过")
                failed.append({"device_id": dev_id, "component": comp, "reason": "insufficient_data", "points": len(values)})
                fail += 1
                continue
            if args.dry_run:
                print(f"  {tag}：将用 {len(values)} 个点重新训练（dry-run）")
                continue
            backup = path.with_name(path.name + ".unsigned.bak")
            if has_model:
                path.replace(backup)
                sig = anomaly._sig_path(path)
                if sig.exists():
                    sig.replace(sig.with_name(sig.name + ".bak"))
            t0 = _time.perf_counter()
            res = anomaly.train(dev_id, comp, values)
            if res and anomaly._read_verified(path) is not None:
                ok += 1
                print(f"  {tag}：完成，{len(values)} 点，{(_time.perf_counter() - t0) * 1000:.0f}ms")
            else:
                fail += 1
                failed.append({"device_id": dev_id, "component": comp, "reason": "train_failed"})
                print(f"  {tag}：训练失败，已保留备份 {backup.name}")
                if has_model and backup.exists() and not path.exists():
                    backup.replace(path)  # 回滚，保持原状（仍是未签名，会继续被拒绝加载）

        if not args.dry_run:
            record_audit(db, user_id=None, action="CLI_RETRAIN_ANOMALY", entity="ai_models",
                         detail={"retrained": ok, "failed": failed[:200], "days": args.days,
                                 "mode": "all" if args.all else "unsigned_only", "force": args.force})
            db.commit()
        print(f"结果：成功 {ok}，失败/跳过 {fail}" + ("（dry-run，未改动任何文件）" if args.dry_run else ""))
        if not args.dry_run and args.purge_backups and fail == 0:
            for b in model_dir.glob("*.bak"):
                b.unlink()
            print("已删除 .bak 备份")
        return 1 if fail and args.strict else 0
    finally:
        db.close()


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="python -m app.cli", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("gen-secret", help="print a random SECRET_KEY").set_defaults(fn=cmd_gen_secret)

    p = sub.add_parser("create-admin", help="create a superuser")
    p.add_argument("--username", required=True)
    p.add_argument("--full-name", default="System Administrator")
    p.add_argument("--email", default=None)
    p.add_argument("--password-env", default=None, metavar="VAR")
    p.set_defaults(fn=cmd_create_admin)

    p = sub.add_parser("reset-password", help="set a new password and revoke all sessions")
    p.add_argument("--username", required=True)
    p.add_argument("--password-env", default=None, metavar="VAR")
    p.set_defaults(fn=cmd_reset_password)

    p = sub.add_parser("unlock", help="clear login-failure lockout for a username")
    p.add_argument("--username", required=True)
    p.set_defaults(fn=cmd_unlock)

    p = sub.add_parser("retrain-anomaly", help="retrain + sign anomaly models (after 1.0.14-p1 upgrade)")
    p.add_argument("--days", type=int, default=30, help="训练数据回看天数（与接口默认一致）")
    p.add_argument("--device", type=int, action="append", help="只处理指定设备 id，可重复")
    p.add_argument("--all", action="store_true", help="对所有有足够数据的组合训练，而不只是旧模型")
    p.add_argument("--force", action="store_true", help="签名有效的模型也重训")
    p.add_argument("--dry-run", action="store_true", help="只列出将要做的事")
    p.add_argument("--purge-backups", action="store_true", help="全部成功后删除 .bak 备份")
    p.add_argument("--strict", action="store_true", help="有失败时以退出码 1 结束（CI 用）")
    p.set_defaults(fn=cmd_retrain_anomaly)

    args = parser.parse_args(argv)
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
