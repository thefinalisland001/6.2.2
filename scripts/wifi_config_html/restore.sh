#!/bin/bash
# 恢复山越科技自定义配网页面
# 当 managed_components 被刷新后运行此脚本

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TARGET_DIR="$SCRIPT_DIR/../../managed_components/78__esp-wifi-connect/assets"

if [ -d "$TARGET_DIR" ]; then
    cp "$SCRIPT_DIR/wifi_configuration.html" "$TARGET_DIR/"
    cp "$SCRIPT_DIR/wifi_configuration_done.html" "$TARGET_DIR/"
    echo "✅ 配网页面已恢复！"
    echo "   - wifi_configuration.html"
    echo "   - wifi_configuration_done.html"
else
    echo "❌ 目标目录不存在，请先运行 idf.py reconfigure"
    echo "   目标: $TARGET_DIR"
fi
