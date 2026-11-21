#!/usr/bin/env bash
# AIMS Linux 卸载（补丁 1.0.14-p1）
# 用法： sudo ./uninstall.sh [--prefix /opt/aims] [--data /var/lib/aims] [--purge] [--yes] [--dry-run]
# 默认保留数据；--purge 删除数据前先把数据目录打包到 /root/aims-uninstall-backup-<时间>.tar.gz，打包失败则不删。
set -euo pipefail
PREFIX=/opt/aims; DATA=/var/lib/aims; PURGE=false; YES=false; DRY=false
while [ $# -gt 0 ]; do
  case "$1" in
    --prefix) PREFIX="$2"; shift 2;; --data) DATA="$2"; shift 2;;
    --purge) PURGE=true; shift;; --yes) YES=true; shift;; --dry-run) DRY=true; shift;;
    *) echo "未知参数：$1" >&2; exit 2;;
  esac
done
if $DRY; then
  echo "将停止并删除：systemd 服务 aims、程序目录 $PREFIX"
  if $PURGE; then echo "将删除数据：$DATA（$(du -sh "$DATA" 2>/dev/null | cut -f1)），删除前打包备份到 /root"
  else echo "将保留数据：$DATA"; fi
  exit 0
fi
[ "$(id -u)" -eq 0 ] || { echo "请用 root 运行（sudo）" >&2; exit 1; }
if $PURGE && ! $YES; then
  read -r -p "将删除 $DATA 下全部数据（删除前自动打包备份）。输入 YES 确认：" ans
  [ "$ans" = "YES" ] || { echo "已取消"; exit 2; }
fi
systemctl disable --now aims 2>/dev/null || true
rm -f /etc/systemd/system/aims.service
systemctl daemon-reload
rm -rf "${PREFIX:?}"
if $PURGE; then
  BK="/root/aims-uninstall-backup-$(date +%Y%m%d-%H%M%S).tar.gz"
  if tar -czf "$BK" -C "$(dirname "$DATA")" "$(basename "$DATA")"; then
    rm -rf "${DATA:?}"; echo "数据已删除；最终备份：$BK"
  else
    echo "最终备份失败，数据未删除：$DATA" >&2; exit 4
  fi
else
  echo "程序已卸载，数据保留在 $DATA（彻底清理加 --purge）"
fi
id aims >/dev/null 2>&1 && $PURGE && userdel aims 2>/dev/null || true
