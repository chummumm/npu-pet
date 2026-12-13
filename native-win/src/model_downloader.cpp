#include "model_downloader.h"

#include <winhttp.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace guibao {

namespace {

struct RemoteModelFile {
    std::string rfilename;
    uint64_t size = 0;
};

bool crack_url_md(const std::string& url, std::wstring& host, INTERNET_PORT& port, std::wstring& path, bool& is_https) {
    std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[512]{};
    wchar_t path_buf[4096]{};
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

bool fetch_json_text(const std::string& url, std::string& out_body, std::string& err_out) {
    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    if (!crack_url_md(url, host, port, path, is_https)) {
        err_out = "无效的镜像地址";
        return false;
    }

    HINTERNET h_sess = WinHttpOpen(
        L"GuiBao-NPUPet/1.2.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!h_sess) {
        err_out = "WinHTTP 初始化失败";
        return false;
    }
    WinHttpSetTimeouts(h_sess, 12000, 12000, 15000, 20000);
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(h_sess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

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
            out_body.clear();
            char buf[16384];
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(h_req, &avail) && avail > 0) {
                DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
                DWORD read = 0;
                if (!WinHttpReadData(h_req, buf, to_read, &read) || read == 0) break;
                out_body.append(buf, read);
                if (out_body.size() > 2 * 1024 * 1024) break;
            }
            ok = !out_body.empty();
        } else {
            err_out = "获取模型清单失败 (HTTP " + std::to_string(status) + ")";
        }
    } else {
        err_out = "连接模型服务器失败 (错误码 " + std::to_string(GetLastError()) + ")";
    }

    if (h_req) WinHttpCloseHandle(h_req);
    if (h_conn) WinHttpCloseHandle(h_conn);
    WinHttpCloseHandle(h_sess);
    return ok;
}

// Parse "siblings": [ { "rfilename": "...", "size": 12345 }, ... ] cleanly without regex backtracking
std::vector<RemoteModelFile> parse_siblings_json(const std::string& json) {
    std::vector<RemoteModelFile> files;
    size_t pos = json.find("\"siblings\"");
    if (pos == std::string::npos) return files;
    pos = json.find('[', pos);
    if (pos == std::string::npos) return files;

    // Walk objects inside siblings array
    int depth = 0;
    size_t obj_start = std::string::npos;
    bool in_str = false;
    bool esc = false;

    for (size_t i = pos + 1; i < json.size(); ++i) {
        char c = json[i];
        if (in_str) {
            if (esc) { esc = false; continue; }
            if (c == '\\') { esc = true; continue; }
            if (c == '"') { in_str = false; }
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == ']' && depth == 0) break;
        if (c == '{') {
            if (depth == 0) obj_start = i;
            ++depth;
        } else if (c == '}') {
            --depth;
            if (depth == 0 && obj_start != std::string::npos) {
                std::string obj = json.substr(obj_start, i - obj_start + 1);
                obj_start = std::string::npos;

                auto extract_str = [&](const char* key) -> std::string {
                    size_t k = obj.find(std::string("\"") + key + "\"");
                    if (k == std::string::npos) return {};
                    k = obj.find(':', k);
                    if (k == std::string::npos) return {};
                    k = obj.find('"', k);
                    if (k == std::string::npos) return {};
                    std::string out;
                    for (size_t j = k + 1; j < obj.size(); ++j) {
                        if (obj[j] == '\\' && j + 1 < obj.size()) {
                            out.push_back(obj[++j]);
                        } else if (obj[j] == '"') {
                            break;
                        } else {
                            out.push_back(obj[j]);
                        }
                    }
                    return out;
                };

                auto extract_u64 = [&](const char* key) -> uint64_t {
                    size_t k = obj.find(std::string("\"") + key + "\"");
                    if (k == std::string::npos) return 0;
                    k = obj.find(':', k);
                    if (k == std::string::npos) return 0;
                    ++k;
                    while (k < obj.size() && (obj[k] == ' ' || obj[k] == '\t')) ++k;
                    uint64_t val = 0;
                    while (k < obj.size() && obj[k] >= '0' && obj[k] <= '9') {
                        val = val * 10 + static_cast<uint64_t>(obj[k] - '0');
                        ++k;
                    }
                    return val;
                };

                std::string name = extract_str("rfilename");
                if (name.empty() || name[0] == '.') continue;  // skip .gitattributes etc.
                uint64_t sz = extract_u64("size");
                files.push_back({std::move(name), sz});
            }
        }
    }
    return files;
}

bool download_resumable_file(
    const std::string& url,
    const fs::path& final_path,
    uint64_t expected_size,
    uint64_t prior_completed_bytes,
    uint64_t total_model_bytes,
    const std::string& model_name,
    const std::string& display_filename,
    int file_index,
    int total_files,
    HWND notify_hwnd,
    std::atomic<bool>& cancel_flag,
    std::string& err_out) {
    std::error_code ec;
    fs::create_directories(final_path.parent_path(), ec);

    // Already complete?
    if (fs::exists(final_path, ec)) {
        uint64_t cur_sz = fs::file_size(final_path, ec);
        if (!ec && expected_size > 0 && cur_sz == expected_size) {
            return true;
        }
    }

    fs::path part_path = final_path;
    part_path += L".part";

    uint64_t existing = 0;
    if (fs::exists(part_path, ec)) {
        existing = fs::file_size(part_path, ec);
        if (ec) existing = 0;
        if (expected_size > 0 && existing > expected_size) {
            fs::remove(part_path, ec);
            existing = 0;
        }
        if (expected_size > 0 && existing == expected_size) {
            fs::rename(part_path, final_path, ec);
            if (!ec) return true;
        }
    }

    std::wstring host, path;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    bool is_https = true;
    if (!crack_url_md(url, host, port, path, is_https)) {
        err_out = "无效的文件下载地址";
        return false;
    }

    HINTERNET h_sess = WinHttpOpen(
        L"GuiBao-NPUPet/1.2.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0);
    if (!h_sess) {
        err_out = "WinHTTP 初始化失败";
        return false;
    }

    WinHttpSetTimeouts(h_sess, 15000, 15000, 20000, 30000);
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(h_sess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    HINTERNET h_conn = WinHttpConnect(h_sess, host.c_str(), port, 0);
    HINTERNET h_req = h_conn ? WinHttpOpenRequest(
        h_conn, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        is_https ? WINHTTP_FLAG_SECURE : 0) : nullptr;

    bool ok = false;
    if (h_req) {
        std::wstring extra_hdr;
        if (existing > 0) {
            extra_hdr = L"Range: bytes=" + std::to_wstring(existing) + L"-\r\n";
        }
        BOOL sent = WinHttpSendRequest(
            h_req,
            extra_hdr.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extra_hdr.c_str(),
            extra_hdr.empty() ? 0 : static_cast<DWORD>(extra_hdr.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0);

        if (sent && WinHttpReceiveResponse(h_req, nullptr)) {
            DWORD status = 0;
            DWORD ssz = sizeof(status);
            WinHttpQueryHeaders(h_req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &ssz, WINHTTP_NO_HEADER_INDEX);

            if (status == 416 && expected_size > 0 && existing == expected_size) {
                fs::rename(part_path, final_path, ec);
                ok = !ec;
            } else if (status == 200 || status == 206) {
                bool append_mode = (status == 206 && existing > 0);
                if (!append_mode) {
                    existing = 0;
                }

                std::ofstream ofs(
                    part_path.c_str(),
                    std::ios::binary | (append_mode ? std::ios::app : std::ios::trunc));
                if (ofs.is_open()) {
                    std::vector<char> buf(262144);  // 256 KB buffer for fast 4.5GB streaming
                    uint64_t file_written = existing;
                    uint64_t session_bytes = 0;
                    auto t_start = std::chrono::steady_clock::now();
                    auto t_last_post = t_start;

                    ok = true;
                    while (true) {
                        if (cancel_flag.load()) {
                            ok = false;
                            err_out = "已取消模型下载";
                            break;
                        }
                        DWORD read = 0;
                        if (!WinHttpReadData(h_req, buf.data(), static_cast<DWORD>(buf.size()), &read)) {
                            ok = false;
                            err_out = "网络读取中断 (错误码 " + std::to_string(GetLastError()) + ")";
                            break;
                        }
                        if (read == 0) break;  // EOF

                        ofs.write(buf.data(), static_cast<std::streamsize>(read));
                        if (!ofs) {
                            ok = false;
                            err_out = "磁盘写入失败（请检查剩余空间是否大于 5 GB）";
                            break;
                        }
                        file_written += read;
                        session_bytes += read;

                        auto now = std::chrono::steady_clock::now();
                        double since_ms = std::chrono::duration<double, std::milli>(now - t_last_post).count();
                        if (since_ms >= 220.0 && notify_hwnd && IsWindow(notify_hwnd)) {
                            t_last_post = now;
                            double elapsed_s = std::max(0.05, std::chrono::duration<double>(now - t_start).count());
                            double mbps = (static_cast<double>(session_bytes) / (1024.0 * 1024.0)) / elapsed_s;
                            auto* msg = new ModelDownloadProgressMsg{
                                model_name,
                                display_filename,
                                file_index,
                                total_files,
                                prior_completed_bytes + file_written,
                                total_model_bytes,
                                mbps,
                            };
                            PostMessageW(notify_hwnd, WM_APP_MODEL_PROGRESS, 0, reinterpret_cast<LPARAM>(msg));
                        }
                    }
                    ofs.flush();
                    ofs.close();

                    if (ok) {
                        if (expected_size > 0 && file_written < expected_size) {
                            ok = false;
                            err_out = "文件未下载完整，准备断点续传";
                        } else {
                            fs::remove(final_path, ec);
                            fs::rename(part_path, final_path, ec);
                            if (ec) {
                                ok = false;
                                err_out = "重命名模型文件失败";
                            }
                        }
                    }
                } else {
                    err_out = "无法创建模型文件（请检查目录写入权限）";
                }
            } else {
                err_out = "服务器返回状态码 " + std::to_string(status);
            }
        } else {
            err_out = "连接下载服务器失败 (错误码 " + std::to_string(GetLastError()) + ")";
        }
    } else {
        err_out = "创建下载请求失败";
    }

    if (h_req) WinHttpCloseHandle(h_req);
    if (h_conn) WinHttpCloseHandle(h_conn);
    WinHttpCloseHandle(h_sess);
    return ok;
}

}  // namespace

ModelDownloader::ModelDownloader(HWND notify_hwnd, std::wstring app_dir)
    : notify_hwnd_(notify_hwnd), app_dir_(std::move(app_dir)) {}

ModelDownloader::~ModelDownloader() {
    cancel();
}

void ModelDownloader::cancel() {
    cancel_.store(true);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void ModelDownloader::start_download(const std::string& model_name) {
    if (busy_.exchange(true)) return;
    if (worker_.joinable()) worker_.join();
    cancel_.store(false);

    worker_ = std::thread([this, model_name]() {
        const std::vector<std::string> hosts = {
            "https://hf-mirror.com",
            "https://huggingface.co",
        };
        const std::string repo_id = "OpenVINO/" + model_name;

        std::string active_host;
        std::vector<RemoteModelFile> files;
        std::string last_err;

        for (const auto& h : hosts) {
            if (cancel_.load()) break;
            std::string body;
            std::string api_url = h + "/api/models/" + repo_id + "?blobs=true";
            if (fetch_json_text(api_url, body, last_err)) {
                files = parse_siblings_json(body);
                if (!files.empty()) {
                    active_host = h;
                    break;
                }
                last_err = "模型文件列表为空";
            }
        }

        if (files.empty()) {
            busy_.store(false);
            if (!cancel_.load() && notify_hwnd_ && IsWindow(notify_hwnd_)) {
                auto* fin = new ModelDownloadFinishedMsg{false, model_name, last_err.empty() ? "无法获取模型清单" : last_err};
                PostMessageW(notify_hwnd_, WM_APP_MODEL_FINISHED, 0, reinterpret_cast<LPARAM>(fin));
            }
            return;
        }

        // Download small config/tokenizer files first, large openvino_model.bin last
        std::sort(files.begin(), files.end(), [](const RemoteModelFile& a, const RemoteModelFile& b) {
            return a.size < b.size;
        });

        uint64_t total_bytes = 0;
        for (const auto& f : files) total_bytes += f.size;

        fs::path target_root = fs::path(app_dir_) / L"models" / utf8_to_wide(model_name);
        std::error_code ec;
        fs::create_directories(target_root, ec);

        // Compute already-downloaded bytes across completed files
        auto calc_completed_before = [&](size_t idx) -> uint64_t {
            uint64_t sum = 0;
            for (size_t j = 0; j < idx; ++j) {
                sum += files[j].size;
            }
            return sum;
        };

        bool all_ok = true;
        int total_files = static_cast<int>(files.size());
        for (size_t i = 0; i < files.size(); ++i) {
            if (cancel_.load()) {
                all_ok = false;
                break;
            }
            const auto& f = files[i];
            fs::path dst = target_root / utf8_to_wide(f.rfilename);
            uint64_t prior = calc_completed_before(i);

            // Emit immediate file transition progress
            if (notify_hwnd_ && IsWindow(notify_hwnd_)) {
                auto* msg = new ModelDownloadProgressMsg{
                    model_name, f.rfilename, static_cast<int>(i) + 1, total_files,
                    prior, total_bytes, 0.0};
                PostMessageW(notify_hwnd_, WM_APP_MODEL_PROGRESS, 0, reinterpret_cast<LPARAM>(msg));
            }

            // Up to 5 resumable attempts (trying preferred mirror first, then fallback host)
            bool file_ok = false;
            for (int attempt = 0; attempt < 5 && !cancel_.load(); ++attempt) {
                const std::string& use_host = (attempt < 3) ? active_host
                                             : (active_host == hosts[0] ? hosts[1] : hosts[0]);
                std::string file_url = use_host + "/" + repo_id + "/resolve/main/" + f.rfilename;
                if (download_resumable_file(
                        file_url, dst, f.size, prior, total_bytes,
                        model_name, f.rfilename, static_cast<int>(i) + 1, total_files,
                        notify_hwnd_, cancel_, last_err)) {
                    file_ok = true;
                    break;
                }
                if (!cancel_.load()) {
                    Sleep(1200);
                }
            }

            if (!file_ok) {
                all_ok = false;
                break;
            }
        }

        busy_.store(false);
        if (!cancel_.load() && notify_hwnd_ && IsWindow(notify_hwnd_)) {
            auto* fin = new ModelDownloadFinishedMsg{all_ok, model_name, all_ok ? "" : last_err};
            PostMessageW(notify_hwnd_, WM_APP_MODEL_FINISHED, 0, reinterpret_cast<LPARAM>(fin));
        }
    });
}

}  // namespace guibao
