# 本地 UI 冒烟测试

`ui_mock_test.py` 用 Python 标准库启动一个**模拟路由器 API**，再用 Playwright 驱动无头浏览器加载真实的 `firmware/main/index.html`，覆盖：

1. 首次配置模式：开放热点提示、扫描、选择开放/加密网络、前端校验；
2. 提交配置后显示重启遮罩，重新加载并自动用已保存的管理员密码进入已配置模式；
3. 退出、错误/正确管理员密码登录；
4. 已配置模式扫描、点击网络选择与“留空保持密码”提示；
5. 恢复出厂设置并回到首次配置模式；
6. 移动端 390 px 宽度截图与横向溢出检查；
7. 页面错误、控制台错误零容忍。

它**不测试固件 C 代码或真实硬件**；例如 DHCP/NAPT/射频仍需要在板子上验证（见 [docs/testing.md](../docs/testing.md)）。

## 运行

```bash
python -m pip install playwright
python tests/ui_mock_test.py
```

脚本优先使用系统已安装的 Microsoft Edge（`channel="msedge"`）；若不可用，则尝试 Playwright 自带的 Chromium。若两者都没有：

```bash
python -m playwright install chromium
```

截图和页面测试输出写到 `tests/artifacts/`（已被 `.gitignore` 忽略）。
