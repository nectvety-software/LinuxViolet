// Firefox phone profile prefs (Gecko ESR 153) — UI Firefox vẽ bằng Rust
// Nguồn: tools/display-bridge/phone/user.js -> /opt/state/novabrowser-gecko/profile/user.js
// Gồm tinh chỉnh Phase 0 (software render, không telemetry/update) + chế độ điện thoại:
// UA Mobile, meta-viewport, mật độ 2.16px/CSS-px, con trỏ thô, touch events,
// chrome ẩn bằng userChrome.css, Marionette cổng 2828 cho UI Rust, khởi động nhẹ.

// --- Rendering (phần cứng chỉ có GPU phần mềm) ---
user_pref("gfx.webrender.software", true);
user_pref("layers.acceleration.disabled", true);
user_pref("webgl.disabled", true);
user_pref("layers.acceleration.force-enabled", false);
user_pref("gfx.canvas.accelerated", false);
user_pref("general.smoothScroll", false);
user_pref("toolkit.cosmeticAnimations.enabled", false);

// --- Tiến trình: 1 tiến trình (tắt e10s) để mở nhanh, ít RAM ---
user_pref("browser.tabs.remote.autostart", false);
user_pref("browser.tabs.remote.autostart.2", false);
user_pref("dom.ipc.processCount", 1);
user_pref("fission.autostart", false);
user_pref("browser.tabs.remote.separatePrivilegedContentProcess", false);
user_pref("browser.tabs.remote.separatePrivilegedAboutContentProcess", false);
user_pref("extensions.webextensions.remote", false);
user_pref("media.rdd-process.enabled", true);
user_pref("network.process.enabled", false);
user_pref("media.ffmpeg.enabled", true);
user_pref("media.hardware-video-decoding.enabled", false);
// Marionette (UI Rust điều khiển nội dung Gecko: tab, điều hướng, tiêu đề).
user_pref("marionette.port", 2828);
user_pref("accessibility.force_disabled", 1);

// --- Chế độ điện thoại / responsive ---
// UA Firefox Android: site trả bản mobile (vi.wikipedia, vnexpress...).
user_pref("general.useragent.override", "Mozilla/5.0 (Android 14; Mobile; rv:153.0) Gecko/153.0 Firefox/153.0");
user_pref("dom.meta-viewport.enabled", true);
// 1080 / 2.16 = 500 CSS px rộng; 2284 / 2.16 = 1057 CSS px cao (Gecko desktop chặn layout viewport tối thiểu 500 CSS px).
user_pref("layout.css.devPixelsPerPx", "2.16");
// Con trỏ thô (coarse) -> site hiện UI cảm ứng; 1 = eCoarse.
user_pref("ui.primaryPointerCapabilities", 1);
user_pref("ui.allPointerCapabilities", 1);
user_pref("dom.w3c_touch_events.enabled", 1);
user_pref("ui.click_hold_context_menus", true);
user_pref("ui.click_hold_context_menus.delay", 500);
user_pref("apz.allow_zooming", true);
user_pref("toolkit.legacyUserProfileCustomizations.stylesheets", true);
user_pref("browser.tabs.inTitlebar", 0);
user_pref("widget.gtk.overlay-scrollbars.enabled", true);
user_pref("browser.ui.touch.top", 0);
user_pref("browser.fullscreen.autohide", false);

// --- Tắt mạng/telemetry/update/cập nhật chậm khởi động ---
user_pref("toolkit.telemetry.enabled", false);
user_pref("toolkit.telemetry.reportingpolicy.firstRun", false);
user_pref("datareporting.healthreport.uploadEnabled", false);
user_pref("datareporting.policy.dataSubmissionEnabled", false);
user_pref("app.update.auto", false);
user_pref("app.update.enabled", false);
user_pref("app.update.service.enabled", false);
user_pref("app.normandy.enabled", false);
user_pref("app.normandy.first_run", false);
user_pref("extensions.pocket.enabled", false);
user_pref("extensions.update.enabled", false);
user_pref("extensions.getAddons.cache.enabled", false);
user_pref("browser.discovery.enabled", false);
user_pref("browser.search.update", false);
user_pref("browser.region.network.url", "");
user_pref("browser.region.update.enabled", false);
user_pref("browser.newtabpage.activity-stream.feeds.section.topstories", false);
user_pref("browser.newtabpage.activity-stream.feeds.discoverystreamfeed", false);
user_pref("browser.newtabpage.activity-stream.showSponsored", false);
user_pref("browser.newtabpage.activity-stream.showSponsoredTopSites", false);
user_pref("browser.newtabpage.enabled", false);
user_pref("browser.newtab.preload", false);
user_pref("browser.safebrowsing.downloads.enabled", false);
user_pref("browser.safebrowsing.downloads.remote.enabled", false);
user_pref("browser.safebrowsing.malware.enabled", false);
user_pref("browser.safebrowsing.phishing.enabled", false);
user_pref("browser.shell.checkDefaultBrowser", false);
user_pref("browser.aboutwelcome.enabled", false);
user_pref("startup.homepage_welcome_url", "");
user_pref("startup.homepage_welcome_url2", "");
user_pref("browser.startup.page", 0);
user_pref("browser.tabs.crashReporting.sendReport", false);
user_pref("browser.crashReports.unsubmittedCheck.autoSubmit2", false);
user_pref("breakpad.reportURL", "");
user_pref("network.captive-portal-service.enabled", false);
user_pref("network.connectivity-service.enabled", false);
user_pref("network.http.max-connections", 6);
user_pref("dom.max_script_run_time", 30);
user_pref("browser.cache.disk.enable", true);
user_pref("browser.cache.memory.enable", true);
user_pref("browser.cache.memory.capacity", 32768);
user_pref("browser.sessionstore.resume_from_crash", false);
user_pref("browser.sessionstore.max_tabs_undo", 0);
user_pref("browser.sessionstore.restore_on_background_open", false);

// --- Tải xuống: lưu vào thư mục dùng chung với ứng dụng Tệp ---
// Files app đọc /opt/state/Downloads (và ghim sẵn trong Yêu thích).
user_pref("browser.download.folderList", 2);
user_pref("browser.download.dir", "/opt/state/Downloads");
user_pref("browser.download.useDownloadDir", true);
user_pref("browser.download.manager.showWhenStarting", false);
user_pref("browser.download.always_ask_before_handling_new_types", false);
user_pref("browser.download.autohideButton", false);
