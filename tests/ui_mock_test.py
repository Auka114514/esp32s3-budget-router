import json
import pathlib
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from playwright.sync_api import sync_playwright

ROOT = pathlib.Path(__file__).resolve().parent.parent
HTML_PATH = ROOT / "firmware" / "main" / "index.html"
OUT = pathlib.Path(__file__).resolve().parent / "artifacts"

state = {
    "configured": False,
    "admin": "AdminPass123",
    "wan_ssid": "",
    "lan_ssid": "S3-Router",
    "wan_password": "",
    "lan_password": "",
    "wan_open": False,
    "posts": [],
    "resets": 0,
}

NETWORKS = [
    {"ssid": "客厅 Wi-Fi", "rssi": -42, "auth": 3, "channel": 6},
    {"ssid": 'Coffee "Guest"', "rssi": -55, "auth": 0, "channel": 11},
    {"ssid": "邻居的<4G>", "rssi": -68, "auth": 4, "channel": 1},
    {"ssid": "弱信号网络_超长名称测试", "rssi": -84, "auth": 3, "channel": 9},
]


def full_status():
    setup = not state["configured"]
    if setup:
        return {
            "ok": True,
            "version": "1.0.0",
            "setup_mode": True,
            "auth_required": False,
            "uptime_s": 17,
            "heap_free": 189432,
            "wan": {
                "state": "disabled", "ssid": "", "ip": "0.0.0.0",
                "netmask": "0.0.0.0", "gateway": "0.0.0.0", "dns": "0.0.0.0",
                "rssi": 0, "channel": 0,
            },
            "lan": {
                "ssid": "S3-Router-Setup", "ip": "192.168.77.1",
                "channel": 1, "clients": 1, "max_clients": 8, "napt": False,
            },
            "config": {"wan_ssid": "", "lan_ssid": "S3-Router", "wan_open": False},
            "setup_ap_ssid": "S3-Router-Setup",
        }
    return {
        "ok": True,
        "version": "1.0.0",
        "setup_mode": False,
        "auth_required": False,
        "uptime_s": 321,
        "heap_free": 152128,
        "wan": {
            "state": "connected", "ssid": state["wan_ssid"], "ip": "192.168.31.87",
            "netmask": "255.255.255.0", "gateway": "192.168.31.1",
            "dns": "192.168.31.1", "rssi": -46, "channel": 6,
        },
        "lan": {
            "ssid": state["lan_ssid"], "ip": "192.168.77.1",
            "channel": 6, "clients": 2, "max_clients": 8, "napt": True,
        },
        "config": {
            "wan_ssid": state["wan_ssid"], "lan_ssid": state["lan_ssid"],
            "wan_open": state["wan_open"],
        },
        "setup_ap_ssid": "S3-Router-Setup",
    }


def auth_ok(handler):
    if not state["configured"]:
        return True
    raw = handler.headers.get("X-Admin-Password")
    if not raw:
        return False
    try:
        return urllib.parse.unquote(raw) == state["admin"]
    except Exception:
        return False


class Handler(BaseHTTPRequestHandler):
    server_version = "MockRouter/1.0"

    def log_message(self, fmt, *args):
        return

    def send_json(self, obj, code=200):
        body = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path = urllib.parse.urlsplit(self.path).path
        if path == "/":
            body = HTML_PATH.read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif path == "/api/status":
            if state["configured"] and not auth_ok(self):
                self.send_json({"ok": True, "setup_mode": False, "auth_required": True, "version": "1.0.0"})
            else:
                self.send_json(full_status())
        elif path == "/api/scan":
            if not auth_ok(self):
                self.send_json({"ok": False, "error": "auth_required", "message": "管理员密码不正确"}, 401)
            else:
                self.send_json({"ok": True, "networks": NETWORKS})
        elif path == "/favicon.ico":
            self.send_response(204)
            self.end_headers()
        else:
            self.send_json({"ok": False, "error": "not_found"}, 404)

    def do_POST(self):
        path = urllib.parse.urlsplit(self.path).path
        length = int(self.headers.get("Content-Length", "0"))
        raw = self.rfile.read(length).decode("utf-8") if length else ""
        if path == "/api/config":
            if not auth_ok(self):
                self.send_json({"ok": False, "error": "auth_required", "message": "管理员密码不正确"}, 401)
                return
            form = {k: v[0] for k, v in urllib.parse.parse_qs(raw, keep_blank_values=True).items()}
            state["posts"].append(form)
            if not form.get("wan_ssid") or not form.get("lan_ssid"):
                self.send_json({"ok": False, "error": "invalid_config", "message": "缺少名称"}, 400)
                return
            state["configured"] = True
            state["wan_ssid"] = form.get("wan_ssid", "")
            state["lan_ssid"] = form.get("lan_ssid", "")
            state["wan_open"] = form.get("wan_open") == "1"
            state["wan_password"] = form.get("wan_password", "")
            if form.get("lan_password"):
                state["lan_password"] = form["lan_password"]
            if form.get("admin_password"):
                state["admin"] = form["admin_password"]
            self.send_json({"ok": True, "message": "设置已保存，设备正在重启", "rebooting": True})
        elif path == "/api/reset":
            if not auth_ok(self):
                self.send_json({"ok": False, "error": "auth_required", "message": "管理员密码不正确"}, 401)
                return
            state.update(configured=False, wan_ssid="", wan_password="", wan_open=False, lan_password="")
            state["resets"] += 1
            self.send_json({"ok": True, "message": "已恢复出厂设置，设备正在重启", "rebooting": True})
        else:
            self.send_json({"ok": False, "error": "not_found"}, 404)


def start_server():
    srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv, f"http://127.0.0.1:{srv.server_port}"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    srv, url = start_server()
    errors = []
    with sync_playwright() as pw:
        try:
            browser = pw.chromium.launch(channel="msedge", headless=True)
        except Exception:
            browser = pw.chromium.launch(headless=True)
        context = browser.new_context(viewport={"width": 1280, "height": 1100}, locale="zh-CN")
        page = context.new_page()
        page.on("pageerror", lambda err: errors.append(f"pageerror: {err}"))
        page.on("console", lambda msg: errors.append(f"console {msg.type}: {msg.text}") if msg.type == "error" else None)

        page.goto(url, wait_until="networkidle")
        page.locator("#appView").wait_for(state="visible")
        assert page.locator("#heroTitle").inner_text() == "先给路由器接上互联网"
        assert page.locator("#modeBadge").inner_text() == "首次配置"
        assert "192.168.77.1" in page.locator("#setupNotice").inner_text()
        print("setup view ok")
        page.screenshot(path=str(OUT / "ui_setup_desktop.png"), full_page=True)

        page.locator("#scanBtn").click()
        page.locator("#scanList .scan-item").first.wait_for(state="visible")
        assert page.locator("#scanList .scan-item").count() == 4
        names = page.locator("#scanList .scan-name").all_inner_texts()
        print("scan names", names)
        page.locator("#scanList .scan-item").filter(has_text='Coffee "Guest"').click()
        assert page.locator("#wanSsid").input_value() == 'Coffee "Guest"'
        assert page.locator("#wanOpen").is_checked()
        assert not page.locator("#wanPassword").is_enabled()
        page.locator("#scanList .scan-item").filter(has_text="客厅 Wi-Fi").click()
        assert page.locator("#wanSsid").input_value() == "客厅 Wi-Fi"
        assert not page.locator("#wanOpen").is_checked()
        assert page.locator("#wanPassword").is_enabled()
        print("scan selection ok")

        # Validation should catch missing passwords without calling the API.
        page.locator("#saveBtn").click()
        assert "密码" in page.locator("#configMessage").inner_text()
        assert len(state["posts"]) == 0

        page.locator("#wanPassword").fill("HomePass123")
        page.locator("#lanSsid").fill("S3-Studio")
        page.locator("#lanPassword").fill("RoutePass123")
        page.locator("#adminPassword").fill("AdminPass123")
        page.locator("#saveBtn").click()
        page.locator("#rebootOverlay").wait_for(state="visible")
        assert "192.168.77.1" in page.locator("#rebootDetails").inner_text()
        assert len(state["posts"]) == 1
        print("posted", state["posts"][0])
        assert state["posts"][0]["wan_ssid"] == "客厅 Wi-Fi"
        assert state["posts"][0]["lan_ssid"] == "S3-Studio"
        page.screenshot(path=str(OUT / "ui_reboot_desktop.png"), full_page=True)
        page.locator("#rebootReloadBtn").wait_for(state="visible", timeout=8000)
        page.locator("#rebootReloadBtn").click()
        page.locator("#appView").wait_for(state="visible")
        page.locator("#heroTitle").wait_for(state="visible")
        assert page.locator("#heroTitle").inner_text() == "上游已连接，正在转发"
        assert page.locator("#modeBadge").inner_text() == "已联网"
        assert page.locator("#wanIp").inner_text() == "192.168.31.87"
        assert page.locator("#naptState").inner_text() == "已启用"
        print("configured view ok")
        page.screenshot(path=str(OUT / "ui_dashboard_desktop.png"), full_page=True)

        # Logout and wrong/right login.
        page.locator("#logoutBtn").click()
        page.locator("#loginView").wait_for(state="visible")
        page.locator("#loginPassword").fill("bad-password")
        page.locator("#loginBtn").click()
        page.wait_for_timeout(250)
        assert "不正确" in page.locator("#loginError").inner_text()
        page.screenshot(path=str(OUT / "ui_login_desktop.png"), full_page=True)
        page.locator("#loginPassword").fill("AdminPass123")
        page.locator("#loginBtn").click()
        page.locator("#appView").wait_for(state="visible")
        print("login ok")

        # Scan in configured mode requires the admin header.
        page.locator("#scanBtn").click()
        page.locator("#scanList .scan-item").first.wait_for(state="visible")
        assert page.locator("#scanList .scan-item").count() == 4
        page.locator("#scanList .scan-item").filter(has_text="客厅 Wi-Fi").click()
        assert page.locator("#wanSsid").input_value() == "客厅 Wi-Fi"
        assert "留空密码" in page.locator("#scanStatus").inner_text()
        assert not page.locator("#wanOpen").is_checked()
        print("authenticated scan ok")

        # Reset, accept confirmation, check overlay and return to setup mode after reload.
        page.once("dialog", lambda dialog: dialog.accept())
        page.locator("#resetBtn").click()
        page.locator("#rebootOverlay").wait_for(state="visible")
        assert state["resets"] == 1
        page.locator("#rebootReloadBtn").wait_for(state="visible", timeout=8000)
        page.locator("#rebootReloadBtn").click()
        page.locator("#appView").wait_for(state="visible")
        assert page.locator("#modeBadge").inner_text() == "首次配置"
        assert page.locator("#heroTitle").inner_text() == "先给路由器接上互联网"
        print("reset -> setup ok")

        # Mobile layout screenshot in setup mode.
        mobile = browser.new_context(viewport={"width": 390, "height": 844}, locale="zh-CN", device_scale_factor=1)
        mp = mobile.new_page()
        mp.on("pageerror", lambda err: errors.append(f"mobile pageerror: {err}"))
        mp.goto(url, wait_until="networkidle")
        mp.locator("#appView").wait_for(state="visible")
        mp.screenshot(path=str(OUT / "ui_setup_mobile.png"), full_page=True)
        # Mobile horizontal overflow check.
        overflow = mp.evaluate("document.documentElement.scrollWidth - window.innerWidth")
        print("mobile horizontal overflow px:", overflow)
        assert overflow <= 1
        mobile.close()
        context.close()
        browser.close()
    srv.shutdown()
    print("ERRORS:", errors)
    assert not errors, errors
    print("UI SMOKE TEST PASSED")


if __name__ == "__main__":
    main()
