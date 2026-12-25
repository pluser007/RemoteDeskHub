#!/bin/bash
# =====================================================================
# 银河麒麟 V10 SP1 x11vnc 0.9.16 光标崩溃 / 空白桌面光标消失 修复脚本
# ---------------------------------------------------------------------
# 本目录附带文件：
#   fix_x11vnc_cursor.sh  本脚本
#   xfixes_guard.so       预编译兜底库（纯 C，无架构依赖的外部库）
#   xfixes_guard.c        兜底库源码（可自行重新编译）
#   使用说明.md            原理、适用范围与操作步骤
#
# 原理：
#   x11vnc 0.9.16 的 cursor.c 在 XFixesGetCursorImage() 可能返回 NULL 时，
#   先解引用 xfc->width/height 再判空 -> SIGSEGV 崩溃，VNC 反复断链重连。
#   麒麟 UKUI 桌面在空白桌面区域正是返回 NULL。LD_PRELOAD 拦截该函数，
#   NULL 时替换成桌面同款 32x32 标准箭头（hot=(4,0)），其余情况完全透传
#   真实光标形状，既杜绝崩溃，也保证空白桌面与软件窗口光标都可见、可变。
#
# 用法（需 root）：
#   sudo bash fix_x11vnc_cursor.sh apply    安装兜底库并重启 x11vnc
#   sudo bash fix_x11vnc_cursor.sh revert   回退到 -noxfixes（稳定但光标固定）
#   sudo bash fix_x11vnc_cursor.sh status   查看当前状态
# =====================================================================
set -e
DIR="$(cd "$(dirname "$0")" && pwd)"
SO_SRC="$DIR/xfixes_guard.so"
SO_DST=/usr/local/lib/xfixes_guard.so
UNIT=/etc/systemd/system/x11vnc.service

md5_of() { md5sum "$1" 2>/dev/null | awk '{print $1}'; }

case "${1:-status}" in
apply)
    if [ ! -f "$SO_SRC" ]; then
        echo "找不到附带库 $SO_SRC" >&2; exit 1
    fi
    if [ ! -f "$UNIT" ]; then
        echo "找不到 systemd 单元 $UNIT（本脚本仅适用于 x11vnc.service 方式启动的麒麟机）" >&2; exit 1
    fi
    echo "== 安装兜底库: $SO_SRC -> $SO_DST (md5=$(md5_of "$SO_SRC"))"
    install -m 755 "$SO_SRC" "$SO_DST"
    # 幂等：先移除旧的 LD_PRELOAD 行
    sed -i '/^Environment=LD_PRELOAD=/d' "$UNIT"
    # 去掉 -noxfixes，重新启用 XFIXES 精确光标
    sed -i 's/[[:space:]]*-noxfixes//g' "$UNIT"
    # 在 DISPLAY 行后插入 LD_PRELOAD；若没有 DISPLAY 行则插在 [Service] 后
    if grep -q '^Environment=DISPLAY=' "$UNIT"; then
        sed -i '/^Environment=DISPLAY=/a Environment=LD_PRELOAD=/usr/local/lib/xfixes_guard.so' "$UNIT"
    else
        sed -i '/^\[Service\]/a Environment=LD_PRELOAD=/usr/local/lib/xfixes_guard.so' "$UNIT"
    fi
    systemctl daemon-reload
    systemctl restart x11vnc
    sleep 2
    echo "== applied =="
    grep -nE 'ExecStart|Environment=' "$UNIT"
    echo "== service =="
    systemctl status x11vnc --no-pager | grep -E 'Active:|Main PID:'
    echo "== installed md5 =="; md5_of "$SO_DST"
    ;;
revert)
    sed -i '/^Environment=LD_PRELOAD=/d' "$UNIT"
    grep -q -- '-noxfixes' "$UNIT" || sed -i 's|-noshm|-noshm -noxfixes|' "$UNIT"
    systemctl daemon-reload
    systemctl restart x11vnc
    echo "== reverted to -noxfixes（稳定、光标固定为标准箭头）=="
    grep -nE 'ExecStart|Environment=' "$UNIT"
    ;;
status)
    echo "== unit =="; grep -nE 'ExecStart|Environment=' "$UNIT"
    echo "== x11vnc =="; x11vnc -version 2>&1 | head -1
    echo "== service =="; systemctl status x11vnc --no-pager | grep -E 'Active:|Main PID:'
    echo "== installed md5 =="; md5_of "$SO_DST"
    echo "== bundled md5 =="; md5_of "$SO_SRC"
    echo "== recent crashes (5min) =="; journalctl --no-pager -u x11vnc --since '-5 min' | grep -c 'status=2' || true
    ;;
*)
    echo "usage: sudo bash $0 apply|revert|status"; exit 1
    ;;
esac
