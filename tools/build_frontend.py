# -*- coding: utf-8 -*-
"""把 frontend_src\\ 里的片段按 manifest.json 的顺序拼成 frontend.html。

  python tools\\build_frontend.py          # 生成 frontend.html
  python tools\\build_frontend.py --check  # 只检查 frontend.html 是否与源码一致（不一致退出码 1）
"""
import json, os, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "frontend_src")


def assemble() -> bytes:
    man = json.load(open(os.path.join(SRC, "manifest.json"), encoding="utf-8"))
    out = b""
    for f in man["parts"]:
        p = os.path.join(SRC, *f.split("/"))
        if not os.path.exists(p):
            sys.exit(f"缺少片段文件 {f}（manifest.json 里有，目录里没有）")
        out += open(p, "rb").read()
    return out


def main():
    if not os.path.isdir(SRC):
        sys.exit("没有 frontend_src\\。先运行 tools\\split_frontend.py")
    data = assemble()
    target = os.path.join(ROOT, "frontend.html")
    if "--check" in sys.argv:
        cur = open(target, "rb").read() if os.path.exists(target) else b""
        if cur != data:
            print("frontend.html 与 frontend_src\\ 不一致。")
            print("  - 改的是 frontend_src\\ 里的文件：运行 python tools\\build_frontend.py 重新生成。")
            print("  - 直接改了 frontend.html：运行 python tools\\split_frontend.py --force 把改动拆回源码。")
            sys.exit(1)
        print("frontend.html 与 frontend_src\\ 一致。")
        return
    open(target, "wb").write(data)
    print(f"已生成 frontend.html（{len(data)} 字节，{len(json.load(open(os.path.join(SRC,'manifest.json'),encoding='utf-8'))['parts'])} 个片段）")


if __name__ == "__main__":
    main()
