#include "updater.h"
#include "version.h"
#include "version_compare.h"
#include <winhttp.h>
#include <unknwn.h> // before C++/WinRT, so winrt::get_unknown interops with classic COM
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h> // JsonObject's HasKey
#include <memory>
#include <string>
#include <thread>

namespace {

constexpr wchar_t kApiHost[] = L"api.github.com";
constexpr wchar_t kLatestReleasePath[] = L"/repos/SaintMusa/TaskBar-Media-Control/releases/latest";
constexpr wchar_t kProjectUrl[] = L"https://github.com/SaintMusa/TaskBar-Media-Control/";
constexpr wchar_t kReleasesUrl[] = L"https://github.com/SaintMusa/TaskBar-Media-Control/releases";
// GitHub refuses API requests without a User-Agent.
constexpr wchar_t kUserAgent[] = L"TaskbarMedia/" TM_VERSION_WTEXT;
// The pinned API version keeps the reply's shape from changing under us.
constexpr wchar_t kHeaders[] = L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28\r\n";
constexpr int kTimeoutMs = 15000;
// A release reply is a few KB; anything this big is not one.
constexpr size_t kMaxReplyBytes = 1 << 20;

struct CloseInternetHandle {
    void operator()(HINTERNET handle) const { WinHttpCloseHandle(handle); }
};
using InternetHandle = std::unique_ptr<void, CloseInternetHandle>;

std::wstring NetworkError(DWORD code) {
    switch (code) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return L"Couldn't find GitHub. Check your internet connection.";
    case ERROR_WINHTTP_CANNOT_CONNECT: return L"Couldn't connect to GitHub. Check your internet connection.";
    case ERROR_WINHTTP_TIMEOUT: return L"GitHub took too long to answer. Try again later.";
    case ERROR_WINHTTP_SECURE_FAILURE: return L"The secure connection to GitHub failed, so the reply wasn't trusted.";
    default: return L"The network request failed (WinHTTP error " + std::to_wstring(code) + L").";
    }
}

// Downloads the latest-release reply. False with `error` set if no reply came.
bool Fetch(std::string& body, DWORD& httpStatus, std::wstring& error) {
    const auto fail = [&] {
        error = NetworkError(GetLastError());
        return false;
    };
    InternetHandle session(WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                       WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) return fail();
    WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);
    InternetHandle connection(WinHttpConnect(session.get(), kApiHost, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) return fail();
    // WINHTTP_FLAG_SECURE: HTTPS only, with the certificate checked by Windows.
    InternetHandle request(WinHttpOpenRequest(connection.get(), L"GET", kLatestReleasePath, nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request) return fail();
    if (!WinHttpSendRequest(request.get(), kHeaders, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        return fail();
    }
    DWORD size = sizeof(httpStatus);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &httpStatus, &size, WINHTTP_NO_HEADER_INDEX)) {
        return fail();
    }
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &available)) return fail();
        if (available == 0) return true;
        if (body.size() + available > kMaxReplyBytes) {
            error = L"GitHub's reply was far larger than a release, so it was ignored.";
            return false;
        }
        const size_t start = body.size();
        body.resize(start + available);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), body.data() + start, available, &read)) return fail();
        body.resize(start + read);
    }
}

std::wstring FromUtf8(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

// A text field of the reply, or "" when it's missing or not text: a release
// with no notes has "body": null.
std::wstring TextField(const winrt::Windows::Data::Json::JsonObject& object, const wchar_t* name) {
    using winrt::Windows::Data::Json::JsonValueType;
    if (!object.HasKey(name)) return {};
    const auto value = object.GetNamedValue(name);
    return value.ValueType() == JsonValueType::String ? std::wstring(value.GetString()) : std::wstring();
}

UpdateResult Check() {
    UpdateResult result;
    std::string body;
    DWORD httpStatus = 0;
    if (!Fetch(body, httpStatus, result.error)) return result;
    if (httpStatus == 404) {
        result.status = UpdateResult::Status::NoRelease;
        return result;
    }
    if (httpStatus == 403 || httpStatus == 429) {
        result.error = L"GitHub is limiting requests from this network. Try again in an hour.";
        return result;
    }
    if (httpStatus != 200) {
        result.error = L"GitHub answered with HTTP status " + std::to_wstring(httpStatus) + L".";
        return result;
    }

    using winrt::Windows::Data::Json::JsonObject;
    JsonObject release{nullptr};
    if (!JsonObject::TryParse(FromUtf8(body), release)) {
        result.error = L"GitHub's reply couldn't be read.";
        return result;
    }
    result.version = TextField(release, L"tag_name");
    result.notes = TextField(release, L"body");
    // Opened in the browser later, so only a page of this project is accepted.
    const std::wstring page = TextField(release, L"html_url");
    result.pageUrl = page.starts_with(kProjectUrl) ? page : kReleasesUrl;

    Version ignored;
    if (!ParseVersion(result.version, ignored)) {
        result.error = L"The latest release's tag, \"" + result.version + L"\", isn't a version number.";
        return result;
    }
    result.status = IsNewerVersion(result.version, CurrentVersion()) ? UpdateResult::Status::Available
                                                                      : UpdateResult::Status::UpToDate;
    return result;
}

} // namespace

const wchar_t* CurrentVersion() { return TM_VERSION_WTEXT; }

const wchar_t* ReleasesPageUrl() { return kReleasesUrl; }

void StartUpdateCheck(HWND window, UINT message) {
    // Detached: the check has its own timeouts, and if the app exits first,
    // the post below simply fails and the result is freed here.
    std::thread([window, message] {
        auto result = std::make_unique<UpdateResult>();
        bool apartment = false; // C++/WinRT, for the JSON reader
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            apartment = true;
            *result = Check();
        } catch (const winrt::hresult_error& e) {
            result->status = UpdateResult::Status::Failed;
            result->error = L"Reading GitHub's reply failed: " + std::wstring(e.message());
        } catch (...) {
            result->status = UpdateResult::Status::Failed;
            result->error = L"The update check failed unexpectedly.";
        }
        if (apartment) winrt::uninit_apartment();
        if (PostMessageW(window, message, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
    }).detach();
}
