#include "opengesher/framework.h"
#include <windows.h>
#include <winhttp.h>

namespace og {

HttpResponse WinHttpBridge::request(const std::string& method,
                                    const std::string& url,
                                    const std::string& body,
                                    const std::unordered_map<std::string, std::string>& headers) {
    HttpResponse resp;
    std::wstring wurl = utf8_to_wide(url);

    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        resp.error = "Invalid URL: " + url;
        return resp;
    }

    // WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY automatically uses Windows proxy & TLS root certificates!
    HINTERNET hSession = WinHttpOpen(L"OpenGesher/0.1 (Android 13; Windows)",
                                     WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        resp.error = "WinHttpOpen failed";
        return resp;
    }

    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        resp.error = "WinHttpConnect failed";
        return resp;
    }

    std::wstring wmethod = utf8_to_wide(method.empty() ? "GET" : method);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, wmethod.c_str(),
                                            path[0] ? path : L"/",
                                            nullptr, WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        resp.error = "WinHttpOpenRequest failed";
        return resp;
    }

    for (const auto& [k, v] : headers) {
        std::wstring hdr = utf8_to_wide(k + ": " + v + "\r\n");
        WinHttpAddRequestHeaders(hRequest, hdr.c_str(), static_cast<DWORD>(hdr.size()), WINHTTP_ADDREQ_FLAG_ADD);
    }

    BOOL ok = WinHttpSendRequest(
        hRequest,
        WINHTTP_NO_ADDITIONAL_HEADERS, 0,
        body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()),
        0);

    if (ok && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD status = 0, status_sz = sizeof(status);
        WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz, WINHTTP_NO_HEADER_INDEX);
        resp.status_code = static_cast<int>(status);

        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0) {
            size_t old_sz = resp.body.size();
            resp.body.resize(old_sz + avail);
            DWORD read = 0;
            if (WinHttpReadData(hRequest, resp.body.data() + old_sz, avail, &read)) {
                resp.body.resize(old_sz + read);
            } else {
                resp.body.resize(old_sz);
                break;
            }
        }
    } else {
        resp.error = "WinHttpSendRequest/ReceiveResponse failed (" + std::to_string(GetLastError()) + ")";
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return resp;
}

} // namespace og
