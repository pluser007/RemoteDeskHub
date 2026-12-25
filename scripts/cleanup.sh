#!/bin/bash
# RemoteDeskHub 分级清理脚本（UOS / 银河麒麟 V10，Linux）
# 运行时由用户选择清理层级，执行前会列出所有待删路径并要求二次确认。
# 注意：x11vnc / VNC 服务属于系统服务，不在本脚本清理范围内。

set -u
export LC_ALL=C.UTF-8 2>/dev/null || true

APP="RemoteDeskHub"
PKG="remotedeskhub"
DATA_NEW="$HOME/.local/share/RemoteDeskHub/RemoteDeskHub"
DATA_OLD="$HOME/.local/share/RemoteHub/RemoteHub"

# ---------- 路径清单（均为本程序专属路径，不使用宽泛通配符） ----------
USER_PROGRAM_PATHS=(
    "$HOME/.local/bin/$APP"
    "$HOME/bin/$APP"
    "$HOME/Desktop/$APP.desktop"
    "$HOME/桌面/$APP.desktop"
    "$HOME/.local/share/applications/remotedeskhub.desktop"
)

SYSTEM_PROGRAM_PATHS=(
    "/usr/bin/$APP"
    "/usr/share/applications/remotedeskhub.desktop"
    "/usr/share/icons/hicolor/256x256/apps/remotedeskhub.png"
    "/usr/share/doc/remotedeskhub"
)

DB_FILES=(
    "$DATA_NEW/sessions.db"
    "$DATA_NEW/sessions.db-wal"
    "$DATA_NEW/sessions.db-shm"
    "$DATA_OLD/sessions.db"
    "$DATA_OLD/sessions.db-wal"
    "$DATA_OLD/sessions.db-shm"
)

BACKUP_DIRS=(
    "$DATA_NEW/auto-backups"
    "$DATA_OLD/auto-backups"
)

# 收集散落在主目录（含桌面）的备份文件/目录，明确列出后再删
collect_backups() {
    BACKUP_EXTRA=()
    local base p tmp
    tmp="$(mktemp)"
    for base in "$HOME" "$HOME/桌面"; do
        [ -d "$base" ] || continue
        find "$base" -maxdepth 1 \( \
            -name 'RemoteDeskHub-backup-*.json' -o \
            -name 'RemoteHub-backup-*.json' -o \
            -name 'remotedeskhub_db_backup_*' -o \
            -name 'remotedeskhub_db_backup' \) -print0 2>/dev/null >> "$tmp"
    done
    while IFS= read -r -d '' p; do
        [ -n "$p" ] && BACKUP_EXTRA+=("$p")
    done < "$tmp"
    rm -f "$tmp"
}
collect_backups

# ---------- 工具函数 ----------
hr() { printf '%s\n' "------------------------------------------------------------"; }

confirm_yes() {
    local ans
    printf '%s' "$1"
    read -r ans
    case "$ans" in
        y|Y|yes|YES|Yes) return 0 ;;
        *) return 1 ;;
    esac
}

# 安全删除单个路径（仅接受本脚本清单内的确切路径）
remove_path() {
    local p="$1"
    [ -e "$p" ] || [ -L "$p" ] || return 0
    if rm -rf -- "$p" 2>/dev/null; then
        printf '  [已删除] %s\n' "$p"
    elif sudo -n rm -rf -- "$p" 2>/dev/null; then
        printf '  [已删除] %s\n' "$p"
    else
        printf '  [失败，需权限] %s\n' "$p"
        FAILED=$((FAILED + 1))
    fi
}

stop_app() {
    if pgrep -x "$APP" >/dev/null 2>&1; then
        printf '正在停止运行中的 %s ...\n' "$APP"
        pkill -x "$APP" 2>/dev/null || true
        sleep 1
        if pgrep -x "$APP" >/dev/null 2>&1; then
            pkill -9 -x "$APP" 2>/dev/null || true
            sleep 0.5
        fi
    fi
}

purge_deb() {
    if command -v dpkg-query >/dev/null 2>&1 && \
       dpkg-query -W -f='${Status}' "$PKG" 2>/dev/null | grep -q 'install ok installed'; then
        printf '检测到已安装的 deb 包：%s\n' "$PKG"
        if sudo -n dpkg --purge "$PKG" >/dev/null 2>&1; then
            printf '  [已卸载] deb 包 %s\n' "$PKG"
        else
            printf '  尝试通过 sudo dpkg --purge %s 卸载（可能需要输入密码）...\n' "$PKG"
            if sudo dpkg --purge "$PKG"; then
                printf '  [已卸载] deb 包 %s\n' "$PKG"
            else
                printf '  [提示] deb 包卸载未成功，将按清单尝试删除系统路径。\n'
            fi
        fi
    fi
}

remove_empty_dirs() {
    local d
    for d in "$DATA_NEW" "$HOME/.local/share/RemoteDeskHub" \
             "$DATA_OLD" "$HOME/.local/share/RemoteHub"; do
        if [ -d "$d" ] && [ -z "$(ls -A "$d" 2>/dev/null)" ]; then
            rmdir -- "$d" 2>/dev/null && printf '  [已移除空目录] %s\n' "$d"
        fi
    done
}

# ---------- 菜单 ----------
hr
printf '  RemoteDeskHub 清理脚本\n'
hr
cat <<'EOF'
请选择清理层级：
  1) 仅清理程序本身
     卸载 deb 包、删除主程序与桌面入口/图标/文档（保留数据库与备份）

  2) 清理程序 + 数据库
     在 1 的基础上删除会话数据库 sessions.db（含 -wal/-shm，新旧目录均清理；
     保留 auto-backups 自动快照与主目录下的手动备份文件）

  3) 清理程序 + 数据库 + 备份的数据库
     在 2 的基础上删除 auto-backups 自动快照、RemoteDeskHub-backup-*.json
     及 remotedeskhub_db_backup* 等备份数据库文件/目录

  0) 取消，不做任何改动
EOF
hr

LEVEL=""
while :; do
    printf '请输入选项 [0/1/2/3]：'
    read -r LEVEL
    case "$LEVEL" in
        0|1|2|3) break ;;
        *) printf '无效输入，请重新输入 0、1、2 或 3。\n' ;;
    esac
done

[ "$LEVEL" = "0" ] && { printf '已取消，未做任何改动。\n'; exit 0; }

# ---------- 列出待删清单 ----------
printf '\n以下为本层级将清理的内容：\n'
hr
printf '[程序相关]\n'
if command -v dpkg-query >/dev/null 2>&1 && \
   dpkg-query -W -f='${Status}' "$PKG" 2>/dev/null | grep -q 'install ok installed'; then
    printf '  deb 包: %s\n' "$PKG"
fi
for p in "${USER_PROGRAM_PATHS[@]}" "${SYSTEM_PROGRAM_PATHS[@]}"; do
    [ -e "$p" ] && printf '  %s\n' "$p"
done
if [ "$LEVEL" -ge 2 ]; then
    printf '[数据库]\n'
    for p in "${DB_FILES[@]}"; do
        [ -e "$p" ] && printf '  %s\n' "$p"
    done
fi
if [ "$LEVEL" -ge 3 ]; then
    printf '[备份的数据库]\n'
    for p in "${BACKUP_DIRS[@]}" "${BACKUP_EXTRA[@]}"; do
        [ -e "$p" ] && printf '  %s\n' "$p"
    done
fi
hr

if ! confirm_yes "确认按层级 $LEVEL 执行清理吗？此操作不可恢复。请输入 yes 继续："; then
    printf '已取消，未做任何改动。\n'
    exit 0
fi

# ---------- 执行 ----------
FAILED=0
printf '\n开始清理...\n'
stop_app
purge_deb

# 无论 deb 是否卸载成功，都按清单核对并清理残留
for p in "${USER_PROGRAM_PATHS[@]}" "${SYSTEM_PROGRAM_PATHS[@]}"; do
    remove_path "$p"
done

if [ "$LEVEL" -ge 2 ]; then
    for p in "${DB_FILES[@]}"; do
        remove_path "$p"
    done
fi

if [ "$LEVEL" -ge 3 ]; then
    for p in "${BACKUP_DIRS[@]}" "${BACKUP_EXTRA[@]}"; do
        remove_path "$p"
    done
fi

remove_empty_dirs

hr
if [ "$FAILED" -eq 0 ]; then
    printf '清理完成（层级 %s）。\n' "$LEVEL"
else
    printf '清理结束，但有 %s 项因权限等原因未删除，请以 sudo 重新运行本脚本。\n' "$FAILED"
fi
hr
