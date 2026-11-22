# 现有两个打包工作流需要加 Node

在 `.github/workflows/build-exe.yml` 和 `build-installer.yml` 的 `actions/setup-python` 之后加：

```yaml
      - uses: actions/setup-node@v4
        with:
          node-version: 20
          cache: npm
          cache-dependency-path: aims-web/package-lock.json
```

`build-exe.yml` 不走 build_x64.ps1，还要在 PyInstaller 之前加一步：

```yaml
      - name: Build web UI
        shell: bash
        run: cd aims-web && npm ci && npm run build && test -f ../web_dist/index.html
```
