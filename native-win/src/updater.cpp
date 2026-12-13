#include "updater.h"

#include <winhttp.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace guibao {

namespace {

std::wstring get_self_exe_path() {
    wchar_t buf[MAX_PATH * 4]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::wstring(buf, len);
}

std::vector<int> parse_semver(const std::string& v) {
    std::string s = v;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    std::vector<int> parts;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, '.')) {
        int val = 0;
        for (char c : item) {
            if (c >= '0' && c <= '9') val = val * 10 + (c - '0');
            else break;
        }
        parts.push_back(val);
    }
    while (parts.size() < 3) parts.push_back(0);
    return parts;
}

bool crack_url(const std::string& url, std::wstring& host, INTERNET_PORT& port, std::wstring& path, bool& is_https) {
    std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[2048]{};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        return false;
    }
    host.assign(uc.lpszHostName, uc.dwHostNameLength);
    path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0 && uc.lpszExtraInfo) {
        path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }
    port = uc.nPort;
    is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    return !host.empty();
}

bool http_get_to_string(const std::string& url, std::string& out_body, std::string& err_out, int timeout_ms = 10000) {
    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    if (!crack_url(url, host, port, path, is_https)) {
        err_out = "无效的更新地址";
        return false;
    }

    HINTERNET h_sess = WinHttpOpen(
        L"GuiBao-NPUPet/1.1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!h_sess) {
        err_out = "WinHTTP 初始化失败";
        return false;
    }

    WinHttpSetTimeouts(h_sess, timeout_ms, timeout_ms, timeout_ms, timeout_ms);
    DWORD redirect_opt = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(h_sess, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_opt, sizeof(redirect_opt));

    HINTERNET h_conn = WinHttpConnect(h_sess, host.c_str(), port, 0);
    HINTERNET h_req = h_conn ? WinHttpOpenRequest(
        h_conn, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        is_https ? WINHTTP_FLAG_SECURE : 0) : nullptr;

    bool ok = false;
    if (h_req) {
        const wchar_t* hdr = L"Accept: application/vnd.github+json\r\n";
        if (WinHttpSendRequest(h_req, hdr, static_cast<DWORD>(wcslen(hdr)), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(h_req, nullptr)) {
            DWORD status = 0;
            DWORD sz = sizeof(status);
            WinHttpQueryHeaders(h_req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
            if (status >= 200 && status < 300) {
                out_body.clear();
                char buf[8192];
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(h_req, &avail) && avail > 0) {
                    DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
                    DWORD read = 0;
                    if (!WinHttpReadData(h_req, buf, to_read, &read) || read == 0) break;
                    out_body.append(buf, read);
                    if (out_body.size() > 512 * 1024) break;
                }
                ok = !out_body.empty();
            } else {
                err_out = "GitHub API 返回状态码 " + std::to_string(status);
            }
        } else {
            err_out = "网络请求失败 (错误码 " + std::to_string(GetLastError()) + ")";
        }
    } else {
        err_out = "无法连接到 GitHub 服务器";
    }

    if (h_req) WinHttpCloseHandle(h_req);
    if (h_conn) WinHttpCloseHandle(h_conn);
    WinHttpCloseHandle(h_sess);
    return ok;
}

bool http_download_file(
    const std::string& url,
    const std::wstring& dst_path,
    uint64_t expected_size,
    HWND notify_hwnd,
    std::atomic<bool>& cancel_flag,
    std::string& err_out) {
    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    if (!crack_url(url, host, port, path, is_https)) {
        err_out = "无效的下载地址";
        return false;
    }

    HINTERNET h_sess = WinHttpOpen(
        L"GuiBao-NPUPet/1.1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!h_sess) {
        err_out = "WinHTTP 初始化失败";
        return false;
    }

    WinHttpSetTimeouts(h_sess, 12000, 12000, 15000, 20000);
    DWORD redirect_opt = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(h_sess, WINHTTP_OPTION_REDIRECT_POLICY, &redirect_opt, sizeof(redirect_opt));

    HINTERNET h_conn = WinHttpConnect(h_sess, host.c_str(), port, 0);
    HINTERNET h_req = h_conn ? WinHttpOpenRequest(
        h_conn, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        is_https ? WINHTTP_FLAG_SECURE : 0) : nullptr;

    bool ok = false;
    if (h_req &&
        WinHttpSendRequest(h_req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(h_req, nullptr)) {
        DWORD status = 0;
        DWORD sz = sizeof(status);
        WinHttpQueryHeaders(h_req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 300) {
            uint64_t total = expected_size;
            wchar_t cl_buf[64]{};
            DWORD cl_sz = sizeof(cl_buf);
            if (WinHttpQueryHeaders(h_req, WINHTTP_QUERY_CONTENT_LENGTH,
                                    WINHTTP_HEADER_NAME_BY_INDEX, cl_buf, &cl_sz, WINHTTP_NO_HEADER_INDEX)) {
                try { total = std::stoull(wide_to_utf8(cl_buf)); } catch (...) {}
            }

            std::ofstream ofs(dst_path.c_str(), std::ios::binary | std::ios::trunc);
            if (ofs.is_open()) {
                uint64_t downloaded = 0;
                ULONGLONG last_notify = 0;
                char buf[16384];
                DWORD avail = 0;
                ok = true;
                while (WinHttpQueryDataAvailable(h_req, &avail) && avail > 0) {
                    if (cancel_flag.load()) {
                        ok = false;
                        err_out = "已取消更新";
                        break;
                    }
                    DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
                    DWORD read = 0;
                    if (!WinHttpReadData(h_req, buf, to_read, &read) || read == 0) break;
                    ofs.write(buf, static_cast<std::streamsize>(read));
                    downloaded += read;

                    ULONGLONG now = GetTickCount64();
                    if (notify_hwnd && IsWindow(notify_hwnd) && (now - last_notify >= 120)) {
                        last_notify = now;
                        char pbuf[96];
                        if (total > 0) {
                            int pct = static_cast<int>(std::min<uint64_t>(100, downloaded * 100 / total));
                            std::snprintf(pbuf, sizeof(pbuf), "正在下载增量更新 %d%% (%.1f/%.1f MB)",
                                          pct, downloaded / (1024.0 * 1024.0), total / (1024.0 * 1024.0));
                        } else {
                            std::snprintf(pbuf, sizeof(pbuf), "正在下载增量更新 %.1f MB", downloaded / (1024.0 * 1024.0));
                        }
                        auto* msg = new UpdateProgressMsg{downloaded, total, pbuf};
                        PostMessageW(notify_hwnd, WM_APP_UPDATE_PROGRESS, 0, reinterpret_cast<LPARAM>(msg));
                    }
                }
                ofs.close();
                if (ok && downloaded < 200 * 1024) {
                    ok = false;
                    err_out = "下载文件不完整";
                }
            } else {
                err_out = "无法写入临时更新文件";
            }
        } else {
            err_out = "下载返回状态码 " + std::to_string(status);
        }
    } else {
        err_out = "连接下载服务器失败";
    }

    if (h_req) WinHttpCloseHandle(h_req);
    if (h_conn) WinHttpCloseHandle(h_conn);
    WinHttpCloseHandle(h_sess);
    return ok;
}

}  // namespace

AppUpdater::AppUpdater(HWND notify_hwnd, std::wstring app_dir)
    : notify_hwnd_(notify_hwnd), app_dir_(std::move(app_dir)) {}

AppUpdater::~AppUpdater() {
    cancel();
}

void AppUpdater::cancel() {
    cancel_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool AppUpdater::is_version_newer(const std::string& latest, const std::string& current) {
    auto a = parse_semver(latest);
    auto b = parse_semver(current);
    for (size_t i = 0; i < 3; ++i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

bool AppUpdater::validate_pe64_file(const std::wstring& path) {
    std::ifstream ifs(path.c_str(), std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    auto fsize = ifs.tellg();
    if (fsize < 200 * 1024) return false;
    ifs.seekg(0, std::ios::beg);

    unsigned char dos[64]{};
    ifs.read(reinterpret_cast<char*>(dos), sizeof(dos));
    if (!ifs || dos[0] != 'M' || dos[1] != 'Z') return false;

    uint32_t pe_off = static_cast<uint32_t>(dos[60]) |
                      (static_cast<uint32_t>(dos[61]) << 8) |
                      (static_cast<uint32_t>(dos[62]) << 16) |
                      (static_cast<uint32_t>(dos[63]) << 24);
    if (pe_off + 6 >= static_cast<uint64_t>(fsize)) return false;

    ifs.seekg(pe_off, std::ios::beg);
    unsigned char pe[6]{};
    ifs.read(reinterpret_cast<char*>(pe), sizeof(pe));
    if (!ifs || pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;

    uint16_t machine = static_cast<uint16_t>(pe[4]) | (static_cast<uint16_t>(pe[5]) << 8);
    return machine == 0x8664;  // IMAGE_FILE_MACHINE_AMD64
}

void AppUpdater::cleanup_old_exe() {
    std::wstring old_exe = get_self_exe_path() + L".old";
    std::error_code ec;
    if (!fs::exists(old_exe, ec)) return;
    for (int i = 0; i < 15; ++i) {
        if (DeleteFileW(old_exe.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) {
            break;
        }
        Sleep(100);
    }
}

bool AppUpdater::swap_and_restart(const std::wstring& new_exe_path, std::string& err_out) {
    if (!validate_pe64_file(new_exe_path)) {
        err_out = "更新文件校验失败（非有效 64 位程序）";
        DeleteFileW(new_exe_path.c_str());
        return false;
    }

    std::wstring cur_exe = get_self_exe_path();
    std::wstring old_exe = cur_exe + L".old";
    DeleteFileW(old_exe.c_str());

    // Windows allows renaming a currently running executable!
    if (!MoveFileExW(cur_exe.c_str(), old_exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        err_out = "无法替换当前程序（权限不足或被杀毒软件锁定）";
        return false;
    }

    if (!MoveFileExW(new_exe_path.c_str(), cur_exe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        // Rollback immediately so user never loses their exe
        MoveFileExW(old_exe.c_str(), cur_exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        err_out = "写入新版程序失败，已自动回滚";
        return false;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + cur_exe + L"\"";
    if (!CreateProcessW(cur_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        err_out = "新版本已替换完成，请手动重新打开 硅宝.exe";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

void AppUpdater::check_for_updates_async(bool silent) {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    cancel_.store(false);

    worker_ = std::thread([this, silent]() {
        auto* res = new UpdateCheckMsg();
        res->silent = silent;

        std::string api_url = std::string("https://api.github.com/repos/") + kGithubRepo + "/releases/latest";
        std::string body, err;
        if (http_get_to_string(api_url, body, err, silent ? 6000 : 12000)) {
            std::smatch m;
            if (std::regex_search(body, m, std::regex("\"tag_name\"\\s*:\\s*\"([^\"]+)\""))) {
                res->latest_version = m[1].str();
                res->ok = true;
                res->has_update = is_version_newer(res->latest_version, kAppVersion);

                // Find lightweight incremental asset: guibao-x64.exe
                std::string asset_pat =
                    std::string("\"name\"\\s*:\\s*\"") + kUpdateAssetName +
                    "\"[\\s\\S]{0,1200}?\"size\"\\s*:\\s*([0-9]+)[\\s\\S]{0,1200}?\"browser_download_url\"\\s*:\\s*\"([^\"]+)\"";
                std::smatch am;
                if (std::regex_search(body, am, std::regex(asset_pat))) {
                    try { res->asset_size = std::stoull(am[1].str()); } catch (...) {}
                    res->download_url = am[2].str();
                } else {
                    // Fallback: construct direct GitHub release download URL for guibao-x64.exe
                    res->download_url = std::string("https://github.com/") + kGithubRepo +
                                        "/releases/download/" + res->latest_version + "/" + kUpdateAssetName;
                }
            } else {
                res->error = "解析版本信息失败";
            }
        } else {
            res->error = err;
        }

        busy_.store(false);
        if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
            PostMessageW(notify_hwnd_, WM_APP_UPDATE_CHECKED, 0, reinterpret_cast<LPARAM>(res));
        } else {
            delete res;
        }
    });
}

void AppUpdater::download_update_async(const std::string& download_url, const std::string& version, uint64_t expected_size) {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    cancel_.store(false);

    worker_ = std::thread([this, download_url, version, expected_size]() {
        std::wstring dst = get_self_exe_path() + L".new";
        DeleteFileW(dst.c_str());

        // Try China GitHub mirrors first / fallback to direct GitHub for fast reliable downloads in China
        std::vector<std::string> urls = {
            "https://gh-proxy.com/" + download_url,
            "https://ghfast.top/" + download_url,
            download_url,
        };

        bool downloaded_ok = false;
        std::string last_err;
        for (const auto& u : urls) {
            if (cancel_.load()) break;
            if (http_download_file(u, dst, expected_size, notify_hwnd_, cancel_, last_err)) {
                if (validate_pe64_file(dst)) {
                    downloaded_ok = true;
                    break;
                } else {
                    last_err = "镜像返回内容校验失败，尝试下一个源";
                    DeleteFileW(dst.c_str());
                }
            }
        }

        auto* res = new UpdateReadyMsg();
        res->ok = downloaded_ok;
        res->new_exe_path = dst;
        res->new_version = version;
        res->error = downloaded_ok ? "" : (last_err.empty() ? "下载更新失败" : last_err);

        busy_.store(false);
        if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
            PostMessageW(notify_hwnd_, WM_APP_UPDATE_READY, 0, reinterpret_cast<LPARAM>(res));
        } else {
            delete res;
        }
    });
}

}  // namespace guibao
