"""Optional file:// checks. Set REVIEW_BROWSER_EXECUTABLE to use a local Chrome or Edge binary."""
import os
from pathlib import Path, PureWindowsPath
from tempfile import TemporaryDirectory
import unittest

from stitched_daily import dashboard, review_queue

try:
    from playwright.sync_api import expect, sync_playwright
except ImportError:
    sync_playwright = None


@unittest.skipUnless(sync_playwright, "requires Playwright")
class BrowserTest(unittest.TestCase):
    def test_copy_and_manual_selection(self):
        launcher = PureWindowsPath(r"C:\Field data & sound\BatDailyTool\Run Acoustic Match Review.bat")
        nights = [dict(day=day, pending=pending, total=2, groups=[], issues=[], unsure=0)
                  for day, pending in [("20261203", 1), ("20261202", 2)]]
        with TemporaryDirectory() as temp, sync_playwright() as playwright:
            executable = os.environ.get("REVIEW_BROWSER_EXECUTABLE") or playwright.chromium.executable_path
            if not Path(executable).is_file():
                self.skipTest("requires Chromium or REVIEW_BROWSER_EXECUTABLE")
            reports = Path(temp)
            output = reports / "Stitched_Acoustic"
            output.mkdir()
            summary = reports / "index.html"
            verified = reports / "Verified_Bat_Activity" / "index.html"
            verified.parent.mkdir()
            for path in (summary, verified):
                path.write_text("<html><body><h1>Report</h1></body></html>", encoding="utf-8")
                dashboard(path, output, nights, launcher)
            timeline = output / "index.html"
            template = Path(__file__).with_name("stitched_view.html").read_text(encoding="utf-8")
            timeline.write_text(template.replace("__REVIEW_QUEUE__", review_queue(nights, launcher))
                                .replace("__GROUP_DATA__", "[]").replace("__CLIP_COUNT__", "0"), encoding="utf-8")
            browser = playwright.chromium.launch(executable_path=executable)
            allowed = browser.new_context(permissions=["clipboard-read", "clipboard-write"])
            denied = browser.new_context()
            denied.add_init_script("""Object.defineProperty(navigator, 'clipboard', {value: {
                writeText: () => Promise.reject(new DOMException('Denied', 'NotAllowedError'))
            }});""")
            no_js = browser.new_context(java_script_enabled=False)
            for path in (summary, verified, timeline):
                uri = path.as_uri()
                for context in (allowed, denied, no_js):
                    page = context.new_page()
                    page.goto(uri)
                    for night in nights:
                        day = night["day"]
                        command = f'"{launcher}" --day {day}'
                        row = page.locator('[data-review-action]').filter(has_text=f"{day[-2:]} Dec 2026")
                        field = row.get_by_role("textbox", include_hidden=True)
                        if context is no_js:
                            row.get_by_text("Show command").click()
                            expect(field).to_be_visible()
                            expect(field).to_have_value(command)
                        else:
                            row.get_by_role("button").click()
                            if context is allowed:
                                expect(row.get_by_role("status")).to_have_text("Command copied.")
                                self.assertEqual(page.evaluate("navigator.clipboard.readText()"), command)
                            else:
                                expect(field).to_be_focused()
                                self.assertEqual(field.evaluate("e => e.value.slice(e.selectionStart, e.selectionEnd)"), command)
                    self.assertEqual(page.url, uri)
                    page.close()
            browser.close()


if __name__ == "__main__":
    unittest.main()
