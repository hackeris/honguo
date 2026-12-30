// SPDX-License-Identifier: GPL-3.0-or-later
#include "download_store.h"
#include "app_extractor.h"

#include <napi/native_api.h>
#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <memory>
#include <unistd.h>

namespace honguo {
namespace {

struct DownloadWork {
    std::string files;
    downloads::Request request;
    downloads::Result result;
    bool extract = false;
    int error = 0;
    napi_deferred deferred = nullptr;
    napi_async_work work = nullptr;
    ~DownloadWork() { if (request.fd >= 0) close(request.fd); }
};

bool stringValue(napi_env env, napi_value value, std::string &text)
{
    size_t length = 0;
    if (napi_get_value_string_utf8(env, value, nullptr, 0, &length) != napi_ok || length > PATH_MAX)
        return false;
    text.resize(length);
    size_t bytes = 0;
    return napi_get_value_string_utf8(env, value, text.data(), length + 1, &bytes) == napi_ok &&
           bytes == length && text.find('\0') == std::string::npos;
}

bool parseDownload(napi_env env, napi_value params, DownloadWork &job)
{
    using downloads::Action;
    auto &req = job.request;
    auto read = [&](const char *key, std::string &out) {
        napi_value item;
        return napi_get_named_property(env, params, key, &item) == napi_ok && stringValue(env, item, out);
    };
    std::string action;
    if (!read("action", action) || !read("folder", req.folder)) return false;
    if (action == "list") return true;
    if (!read("name", req.name)) return false;
    if (action == "makeFolder") req.action = Action::MakeFolder;
    else if (action == "import") req.action = Action::Import;
    else {
        if (!read("identity", req.identity)) return false;
        if (action == "extract" && req.folder.empty()) job.extract = true;
        else if (action == "export") req.action = Action::Export;
        else if (action == "remove") req.action = Action::Remove;
        else if (action == "rename" && read("newName", req.newName)) req.action = Action::Rename;
        else return false;
    }
    if (req.action == Action::Import || req.action == Action::Export) {
        napi_value value;
        double fd;
        if (napi_get_named_property(env, params, "fd", &value) != napi_ok ||
            napi_get_value_double(env, value, &fd) != napi_ok ||
            !(fd >= 0 && fd <= INT_MAX) || fd != static_cast<int>(fd)) return false;
        // Keep our own reference before returning the promise to ArkTS.
        req.fd = fcntl(static_cast<int>(fd), F_DUPFD_CLOEXEC, 3);
        if (req.fd < 0) job.error = errno;
    }
    return true;
}

bool put(napi_env env, napi_value object, const char *key, const std::string &value)
{
    napi_value v;
    return napi_create_string_utf8(env, value.data(), value.size(), &v) == napi_ok &&
           napi_set_named_property(env, object, key, v) == napi_ok;
}

bool put(napi_env env, napi_value object, const char *key, int64_t value)
{
    napi_value v;
    return napi_create_int64(env, value, &v) == napi_ok &&
           napi_set_named_property(env, object, key, v) == napi_ok;
}

bool flag(napi_env env, napi_value object, const char *key, bool value)
{
    napi_value v;
    return napi_get_boolean(env, value, &v) == napi_ok &&
           napi_set_named_property(env, object, key, v) == napi_ok;
}

napi_value downloadResult(napi_env env, const DownloadWork &job)
{
    napi_value out, array;
    const auto &items = job.result.entries;
    if (napi_create_object(env, &out) != napi_ok ||
        !put(env, out, "status", -job.error) || !put(env, out, "name", job.result.name) ||
        !put(env, out, "skipped", job.result.skipped) ||
        napi_create_array_with_length(env, items.size(), &array) != napi_ok) return nullptr;
    for (size_t i = 0; i < items.size(); ++i) {
        napi_handle_scope scope;
        if (napi_open_handle_scope(env, &scope) != napi_ok) return nullptr;
        const auto &item = items[i];
        napi_value entry;
        const bool ok = napi_create_object(env, &entry) == napi_ok &&
            put(env, entry, "name", item.name) && put(env, entry, "identity", item.identity) &&
            flag(env, entry, "folder", item.folder) && flag(env, entry, "transferable", item.transferable) &&
            put(env, entry, "size", item.size) && put(env, entry, "modified", item.modified) &&
            napi_set_element(env, array, i, entry) == napi_ok;
        napi_close_handle_scope(env, scope);
        if (!ok) return nullptr;
    }
    return napi_set_named_property(env, out, "entries", array) == napi_ok ? out : nullptr;
}

void completeDownload(napi_env env, napi_status status, void *data)
{
    std::unique_ptr<DownloadWork> job(static_cast<DownloadWork *>(data));
    if (job->work) napi_delete_async_work(env, job->work);
    if (status != napi_ok) job->error = ECANCELED;
    if (napi_value result = downloadResult(env, *job)) {
        napi_resolve_deferred(env, job->deferred, result);
    } else {
        napi_value reason;
        if (napi_get_undefined(env, &reason) == napi_ok) napi_reject_deferred(env, job->deferred, reason);
    }
}

} // namespace

napi_value manageDownloads(napi_env env, napi_callback_info info)
{
    size_t count = 2;
    napi_value values[2], label, promise;
    auto job = std::make_unique<DownloadWork>();
    if (napi_get_cb_info(env, info, &count, values, nullptr, nullptr) != napi_ok || count != 2 ||
        !stringValue(env, values[0], job->files) || !parseDownload(env, values[1], *job)) {
        napi_throw_type_error(env, nullptr, "Invalid Downloads request");
        return nullptr;
    }
    if (napi_create_string_utf8(env, "HonguoDownloads", NAPI_AUTO_LENGTH, &label) != napi_ok ||
        napi_create_promise(env, &job->deferred, &promise) != napi_ok) return nullptr;
    auto execute = [](napi_env, void *data) {
        auto &task = *static_cast<DownloadWork *>(data);
        if (task.error) return;
        if (task.extract) {
            task.error = downloads::extractApps(task.files, task.request.name, task.request.identity);
        } else {
            task.error = downloads::perform(task.files, task.request, task.result);
        }
    };
    if (napi_create_async_work(env, nullptr, label, execute, completeDownload, job.get(), &job->work) != napi_ok ||
        napi_queue_async_work(env, job->work) != napi_ok)
        completeDownload(env, napi_generic_failure, job.release());
    else
        job.release();
    return promise;
}

} // namespace honguo
