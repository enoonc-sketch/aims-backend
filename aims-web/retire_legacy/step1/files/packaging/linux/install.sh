#!/usr/bin/env bash
# AIMS Linux 安装脚本（补丁 1.0.14-p1）
# 用法： sudo ./install.sh [--prefix /opt/aims] [--data /var/lib/aims] [--port 8000] [--test-admin]
#   --test-admin  测试环境：开发模式 + 默认账号 admin / admin（不强制改密，仅本机 127.0.0.1），切勿用于生产
# 做的事：建系统用户 aims → 复制程序 → 建 venv 装依赖 → 写配置 → 注册 systemd 服务 → 启动 → 健康检查。
# 幂等：可重复执行（覆盖程序文件，保留数据与配置）。
set -euo pipefail

PREFIX=/opt/aims
DATA=/var/lib/aims
PORT=8000
TEST_ADMIN=false
SRC="$(cd "$(dirname "$0")/../.." && pwd)"

while [ $# -gt 0 ]; do
  case "$1" in
    --prefix) PREFIX="$2"; shift 2;;
    --data) DATA="$2"; shift 2;;
    --port) PORT="$2"; shift 2;;
    --test-admin) TEST_ADMIN=true; shift;;
    -h|--help) sed -n '2,6p' "$0"; exit 0;;
    *) echo "未知参数：$1" >&2; exit 2;;
  esac
done

[ "$(id -u)" -eq 0 ] || { echo "请用 root 运行（sudo）" >&2; exit 1; }
command -v python3 >/dev/null || { echo "缺少 python3（需要 3.10–3.12）" >&2; exit 1; }
PYV=$(python3 -c 'import sys;print("%d%02d"%sys.version_info[:2])')
[ "$PYV" -ge 310 ] && [ "$PYV" -le 312 ] || { echo "Python 版本需 3.10–3.12，当前 $(python3 -V)" >&2; exit 1; }
FREE_GB=$(df -Pk "$(dirname "$DATA")" | awk 'NR==2{print int($4/1048576)}')
[ "$FREE_GB" -ge 3 ] || { echo "数据盘剩余 ${FREE_GB}GB，至少需要 3GB" >&2; exit 1; }
if ss -ltn 2>/dev/null | awk '{print $4}' | grep -qE "[:.]${PORT}\$"; then
  if ! curl -fsS "http://127.0.0.1:${PORT}/health" >/dev/null 2>&1; then
    echo "端口 ${PORT} 被其他程序占用，请用 --port 换一个" >&2; exit 1
  fi
fi

echo "==> 系统用户"
id aims >/dev/null 2>&1 || useradd --system --home-dir "$DATA" --shell /usr/sbin/nologin aims

echo "==> 程序文件 → $PREFIX"
systemctl stop aims 2>/dev/null || true
mkdir -p "$PREFIX"
for d in app cores migrations tools; do rm -rf "${PREFIX:?}/$d"; cp -a "$SRC/$d" "$PREFIX/"; done
cp -a "$SRC/requirements.txt" "$SRC/alembic.ini" "$SRC/run_standalone.py" "$PREFIX/"
# 界面：1.1 起为 aims-web 构建产物 web_dist/（AIMS_ROOT=$PREFIX，后端在 $PREFIX/web_dist 查找）。
# 有 Node 就现场构建；没有就用源码包里已经构建好的 web_dist/（发行包应自带）。
if [ ! -f "$SRC/web_dist/index.html" ] || [ "${AIMS_REBUILD_WEB:-0}" = 1 ]; then
  command -v npm >/dev/null || { echo "缺少 web_dist/ 且没有 Node.js：请安装 Node 20+，或使用自带 web_dist/ 的发行包" >&2; exit 1; }
  echo "==> 构建界面（aims-web）"
  ( cd "$SRC/aims-web" && { [ -f package-lock.json ] && npm ci --no-audit --no-fund || npm install --no-audit --no-fund; } && npm run build )
fi
[ -f "$SRC/web_dist/index.html" ] || { echo "界面构建失败：web_dist/index.html 不存在" >&2; exit 1; }
rm -rf "${PREFIX:?}/web_dist"; cp -a "$SRC/web_dist" "$PREFIX/"
# 过渡期：旧版单文件界面可选（仅 AIMS_LEGACY_UI=1 时由 /legacy 提供）
if [ -f "$SRC/frontend.html" ]; then cp -a "$SRC/frontend.html" "$PREFIX/"; else rm -f "$PREFIX/frontend.html"; fi
[ -d "$SRC/engines/bundled" ] && { rm -rf "$PREFIX/engines"; mkdir -p "$PREFIX/engines"; cp -a "$SRC/engines/bundled" "$PREFIX/engines/"; }

echo "==> Python 虚拟环境（首次较慢）"
[ -x "$PREFIX/venv/bin/python" ] || python3 -m venv "$PREFIX/venv"
"$PREFIX/venv/bin/pip" install -q --upgrade pip
grep -viE '^(pyinstaller|playwright|llama-cpp-python)' "$PREFIX/requirements.txt" > "$PREFIX/.req-linux.txt"
"$PREFIX/venv/bin/pip" install -q -r "$PREFIX/.req-linux.txt"

echo "==> 数据目录与配置 → $DATA"
mkdir -p "$DATA"/{Config,Logs,Backup,Uploads,Models}
ENV="$DATA/Config/aims.env"
if [ ! -f "$ENV" ]; then
  KEY=$("$PREFIX/venv/bin/python" -c 'import secrets;print(secrets.token_urlsafe(48))')
  cat > "$ENV" <<EOF
APP_ENV=$([ "$TEST_ADMIN" = true ] && echo development || echo production)
HOST=127.0.0.1
PORT=$PORT
DATABASE_URL=sqlite:///$DATA/aims.db
SECRET_KEY=$KEY
MODELS_DIR=$DATA/Models
AIMS_DATA_ROOT=$DATA
REQUIRE_HTTPS=false
TRUSTED_PROXY_IPS=127.0.0.1
TEST_ADMIN_DEFAULT=$TEST_ADMIN
EOF
  chmod 600 "$ENV"
else
  sed -i '/^TEST_ADMIN_DEFAULT=/d' "$ENV"
  echo "TEST_ADMIN_DEFAULT=$TEST_ADMIN" >> "$ENV"
  if [ "$TEST_ADMIN" = true ]; then sed -i 's/^APP_ENV=.*/APP_ENV=development/' "$ENV"; fi
fi
chown -R aims:aims "$DATA"

echo "==> systemd 服务"
sed -e "s#@PREFIX@#$PREFIX#g" -e "s#@DATA@#$DATA#g" -e "s#@PORT@#$PORT#g" \
    "$SRC/packaging/linux/aims.service" > /etc/systemd/system/aims.service
systemctl daemon-reload
systemctl enable --now aims

echo "==> 健康检查"
for i in $(seq 1 60); do
  curl -fsS "http://127.0.0.1:${PORT}/health" >/dev/null 2>&1 && { echo "安装完成：http://127.0.0.1:${PORT}/ui"; \
    [ "$TEST_ADMIN" = true ] && echo "测试账号：admin / admin（仅本机，测试完请用不带 --test-admin 的方式重装）"; exit 0; }
  sleep 2
done
echo "服务未在 120 秒内就绪，请看：journalctl -u aims -n 100" >&2
exit 3
