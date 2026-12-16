#include "agent_inbox.h"

#include "agent_entry.h"
#include "time_utils.h"
#include "ui_render.h"

#include <sodium.h>
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <iostream>
#include <utility>

namespace agent {
namespace {
using Json = nlohmann::json;
using Bytes = std::vector<unsigned char>;
const std::string folder = "data\\agent\\";
const std::string publicFile = folder + "recipient.pub";
constexpr DWORD MAX_PACKET = 4096;
constexpr int MAX_PENDING = 256;

struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

// Serialize publishers with the on/off transition. The diary session is separately
// locked by main. Closing a process also releases this lock.
bool lockInbox(File& lock, bool create) {
    if (create) CreateDirectoryA("data\\agent", nullptr);
    DWORD attr = GetFileAttributesA("data\\agent");
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY) ||
        (attr & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    for (int retry = 0; retry < 100; ++retry) {
        lock.h = CreateFileA((folder + "lock").c_str(), GENERIC_WRITE, 0, nullptr,
                             OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (lock) return true;
        if (GetLastError() != ERROR_SHARING_VIOLATION) return false;
        Sleep(20);
    }
    return false;
}

std::string hex(const unsigned char* data, size_t size) {
    std::string value(size * 2 + 1, '\0');
    sodium_bin2hex(value.data(), value.size(), data, size);
    value.pop_back();
    return value;
}

std::string randomId() {
    unsigned char bytes[16];
    randombytes_buf(bytes, sizeof bytes);
    return hex(bytes, sizeof bytes);
}

bool isId(const std::string& id) {
    return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

struct Secret {
    unsigned char data[crypto_box_SECRETKEYBYTES]{};
    ~Secret() { sodium_memzero(data, sizeof data); }
};

struct Sensitive {
    std::string value;
    ~Sensitive() { sodium_memzero(value.data(), value.size()); }
};

enum class Read { Ok, Bad, Unavailable };

Read readSmall(const std::string& path, Bytes& data, FILETIME* created = nullptr) {
    File file{CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (!file) return Read::Unavailable;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file.h, &info)) return Read::Unavailable;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nNumberOfLinks != 1 || info.nFileSizeHigh || info.nFileSizeLow > MAX_PACKET) return Read::Bad;
    if (created) *created = info.ftCreationTime;
    data.resize(info.nFileSizeLow);
    DWORD n = 0;
    if (!ReadFile(file.h, data.data(), info.nFileSizeLow, &n, nullptr) ||
        n != info.nFileSizeLow) return Read::Unavailable;
    return Read::Ok;
}

bool publish(const std::string& dst, const Bytes& data, bool replace) {
    const std::string tmp = folder + randomId() + ".tmp";
    bool ok;
    {
        File file{CreateFileA(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (!file) return false;
        DWORD n = 0;
        ok = WriteFile(file.h, data.data(), static_cast<DWORD>(data.size()), &n, nullptr)
             && n == data.size() && FlushFileBuffers(file.h);
    }
    DWORD flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
    if (ok && MoveFileExA(tmp.c_str(), dst.c_str(), flags)) return true;
    DeleteFileA(tmp.c_str());
    return false;
}

bool scan(std::vector<std::string>& paths) {
    WIN32_FIND_DATAA info{};
    HANDLE find = FindFirstFileA((folder + "*.letter").c_str(), &info);
    if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        std::string file = info.cFileName;
        if (file.size() == 39 && isId(file.substr(0, 32)) && file.substr(32) == ".letter" &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            paths.push_back(folder + file);
            if (paths.size() > MAX_PENDING) break;
        }
    } while (FindNextFileA(find, &info));
    bool ok = paths.size() > MAX_PENDING || GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(find);
    return ok;
}

bool validLabel(const std::string& s, int limit) {
    if (s.empty() || s.size() > 96 || s.front() == ' ' || s.back() == ' ') return false;
    std::wstring w = utf8_to_wstring(s);
    if (wstring_to_utf8(w) != s || w.size() > static_cast<size_t>(limit)) return false;
    bool hasLetter = false;
    for (auto c : w) {
        if ((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
            (c >= L'A' && c <= L'Z') || (c >= 0x3400 && c <= 0x9fff) ||
            (c >= 0x3041 && c <= 0x30ff) || (c >= 0xac00 && c <= 0xd7a3)) hasLetter = true;
        else if (std::wstring(L" ._-·").find(c) == std::wstring::npos) return false;
    }
    return hasLetter;
}

// Check both sides of the public inbox. No terminal escape sequences, hidden
// direction overrides, malformed UTF-8, or unbounded parser input.
std::string validateBody(const std::string& body) {
    if (body.size() > 2400) return "too_long";
    auto w = utf8_to_wstring(body);
    if (wstring_to_utf8(w) != body) return "invalid_text";
    bool visible = false;
    int count = 0;
    for (wchar_t c : w) {
        if ((c < 32 && c != '\n') || (c >= 0x7f && c <= 0x9f) ||
            (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) ||
            c == 0x200e || c == 0x200f || c == 0xfeff) return "invalid_text";
        if (c < 0xdc00 || c > 0xdfff) ++count;
        if (c > 32 && c != 0x3000 && c != 0xa0 && !(c >= 0x2000 && c <= 0x200d)) visible = true;
    }
    if (!visible) return "empty";
    return count > 600 ? "too_long" : "";
}

bool parseTime(const std::string& stamp, SYSTEMTIME& t) {
    if (stamp.size() != 19) return false;
    int y, m, d, h, min, s;
    if (std::sscanf(stamp.c_str(), "%4d/%2d/%2d %2d:%2d:%2d", &y, &m, &d, &h, &min, &s) != 6)
        return false;
    char normalized[40];
    std::snprintf(normalized, sizeof normalized, "%04d/%02d/%02d %02d:%02d:%02d", y,m,d,h,min,s);
    if (stamp != normalized) return false;
    t = {};
    t.wYear = y; t.wMonth = m; t.wDay = d;
    t.wHour = h; t.wMinute = min; t.wSecond = s;
    FILETIME unused{};
    return SystemTimeToFileTime(&t, &unused) != 0;
}

std::string digest(const std::string& value) {
    unsigned char id[16];
    crypto_generichash(id, sizeof id, reinterpret_cast<const unsigned char*>(value.data()),
                       value.size(), nullptr, 0);
    return hex(id, sizeof id);
}

bool keys(const DiaryStore& store, Secret& sk, Bytes& pk) {
    const std::string& s = store.inboxSecret();
    return s.size() == 2 * sizeof sk.data &&
           sodium_hex2bin(sk.data, sizeof sk.data, s.data(), s.size(), nullptr, nullptr, nullptr) == 0 &&
           crypto_scalarmult_base(pk.data(), sk.data) == 0;
}

bool ensurePublic(const Bytes& pk) {
    Bytes current;
    return (readSmall(publicFile, current) == Read::Ok && current == pk) || publish(publicFile, pk, true);
}

struct Letter {
    std::string path, id, name, source, stamp, body;
    SYSTEMTIME time{};
    FILETIME created{};
};

Read decode(Letter& letter, const Bytes& pk, const Secret& sk) {
    Bytes box;
    auto result = readSmall(letter.path, box, &letter.created);
    if (result != Read::Ok) return result;
    if (box.size() <= crypto_box_SEALBYTES) return Read::Bad;
    Sensitive plain;
    auto& text = plain.value;
    text.resize(box.size() - crypto_box_SEALBYTES);
    if (crypto_box_seal_open(reinterpret_cast<unsigned char*>(text.data()), box.data(),
                             box.size(), pk.data(), sk.data) != 0) return Read::Bad;
    size_t pos = 0;
    std::string version;
    for (auto field : {&version, &letter.id, &letter.stamp, &letter.name, &letter.source}) {
        auto end = text.find('\n', pos);
        if (end == std::string::npos) return Read::Bad;
        *field = text.substr(pos, end - pos);
        pos = end + 1;
    }
    letter.body = text.substr(pos);
    if (version != "YF1" || !isId(letter.id) || !validName(letter.name) ||
        !validSource(letter.source) || !validateBody(letter.body).empty() ||
        !parseTime(letter.stamp, letter.time)) return Read::Bad;
    // An ordinary posting is timestamped and published in the same operation.
    // Compare with the OS creation time to reject hand-crafted dates.
    FILETIME localTime{}, claimed{};
    if (!FileTimeToLocalFileTime(&letter.created, &localTime) ||
        !SystemTimeToFileTime(&letter.time, &claimed)) return Read::Bad;
    auto seconds = [](FILETIME f) {
        return ((static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime) / 10000000;
    };
    auto a = seconds(localTime), b = seconds(claimed);
    if ((a > b ? a - b : b - a) > 120) return Read::Bad;
    return Read::Ok;
}

void recordSave(Result& result, const backup::SaveResult& saved) {
    result.saved = saved.localOk;
    if (!saved.localOk || (saved.backup.attempted && !saved.backup.ok)) result.error = saved.message;
}

void addLetter(DiaryStore& store, const Letter& letter, const std::string& merged) {
    const auto& t = letter.time;
    int i = store.findEntry(t.wYear, t.wMonth, t.wDay);
    if (i < 0) {
        store.addEntry({{"year", t.wYear}, {"month", t.wMonth}, {"day", t.wDay}, {"segments", Json::array()}});
        i = static_cast<int>(store.entryCount()) - 1;
    }
    Json meta = {{"id", letter.id}, {"name", letter.name}, {"source", letter.source},
                 {"posted", letter.stamp}, {"merged", merged}, {"unread", true}};
    std::string time = letter.stamp.substr(11, 5);
    auto& rows = store.entries()[i]["segments"];
    auto pos = std::find_if(rows.begin(), rows.end(), [&](const Json& row) {
        return row.value("time", "") > time;
    });
    rows.insert(pos, Json{{"time", time}, {"content", letter.body}, {"agent", std::move(meta)}});
    store.setReceived(letter.id, true);
}

Result drain(DiaryStore& store, backup::SaveCoordinator& saver, const Bytes& pk, const Secret& sk) {
    Result result;
    std::vector<std::string> paths;
    if (!scan(paths)) {
        result.error = "无法读取投递箱，将稍后重试。";
        return result;
    }
    std::vector<Letter> letters;
    for (const auto& path : paths) {
        Letter letter;
        letter.path = path;
        switch (decode(letter, pk, sk)) {
            case Read::Ok:
                letters.push_back(std::move(letter));
                break;
            case Read::Bad:
                if (MoveFileA(path.c_str(), (path + "." + randomId() + ".bad").c_str())) ++result.rejected;
                else result.error = "有异常投递未能隔离。";
                break;
            case Read::Unavailable:
                result.error = "投递暂不可用，将稍后重试。";
                break;
        }
    }
    if (letters.empty()) return result;
    std::sort(letters.begin(), letters.end(), [](const Letter& a, const Letter& b) {
        return CompareFileTime(&a.created, &b.created) < 0;
    });
    auto original = store.entries();
    const auto merged = getCurrentTimestampStr();
    std::vector<std::string> newIds;
    for (const auto& letter : letters) {
        if (store.received(letter.id)) continue;
        newIds.push_back(letter.id);
        addLetter(store, letter, merged);
    }
    if (!newIds.empty()) {
        recordSave(result, saver.save(backup::SaveReason::AgentMerge));
        if (!result.saved) {
            store.entries() = std::move(original);
            for (const auto& id : newIds) store.setReceived(id, false);
            return result; // All ciphertexts remain available for retry.
        }
        result.merged = static_cast<int>(newIds.size());
    }
    for (const auto& letter : letters) {
        if (!DeleteFileA(letter.path.c_str()) && result.error.empty())
            result.error = "投递清理失败，已入库记录不会重复写入。";
    }
    return result;
}
} // namespace

bool validName(const std::string& name) {
    return validLabel(name, 16) && name.find("代写") == std::string::npos;
}

bool validSource(const std::string& source) {
    return source.empty() || validLabel(source, 24);
}

Reply append(const std::string& name, const std::string& source, std::string text,
             const std::string& requestId) {
    if (!validName(name)) return {"invalid_name", ""};
    if (!validSource(source)) return {"invalid_source", ""};
    if (!requestId.empty() && !isId(requestId)) return {"invalid_id", ""};
    if (text.compare(0, 3, "\xef\xbb\xbf") == 0) text.erase(0, 3);
    std::string body;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
            c = '\n';
        }
        body.push_back(c);
    }
    sodium_memzero(text.data(), text.size());
    if (!body.empty() && body.back() == '\n') body.pop_back(); // pipeline terminator
    std::string problem = validateBody(body);
    if (!problem.empty()) return {problem, ""};

    if (GetFileAttributesA(publicFile.c_str()) == INVALID_FILE_ATTRIBUTES) return {"disabled", ""};
    File lock;
    if (!lockInbox(lock, false)) return {"busy", ""};
    Bytes pk;
    if (readSmall(publicFile, pk) != Read::Ok || pk.size() != crypto_box_PUBLICKEYBYTES)
        return {"disabled", ""};
    std::vector<std::string> paths;
    if (!scan(paths) || paths.size() >= MAX_PENDING) return {"unavailable", ""};

    const std::string stamp = getCurrentTimestampStr();
    std::string id = requestId.empty() ? digest("auto\n" + stamp.substr(0, 10) + "\n" +
                                                name + "\n" + source + "\n" + body)
                                       : digest("request\n" + requestId);
    Sensitive plain{"YF1\n" + id + "\n" + stamp + "\n" + name + "\n" + source + "\n" + body};
    sodium_memzero(body.data(), body.size());
    Bytes box(plain.value.size() + crypto_box_SEALBYTES);
    if (crypto_box_seal(box.data(), reinterpret_cast<const unsigned char*>(plain.value.data()),
                        plain.value.size(), pk.data()) != 0 ||
        !publish(folder + randomId() + ".letter", box, false)) return {"unavailable", ""};
    return {"queued", stamp};
}

int command(const std::vector<std::wstring>& args) {
    auto answer = [](const Reply& reply) {
        bool ok = reply.status == "queued";
        Json message{{"success", ok}, {"status", reply.status}};
        if (ok) message["time"] = reply.time;
        std::cout << message.dump() << std::endl;
        return ok ? 0 : 1;
    };
    if (args.size() < 5 || args[0] != L"agent" || args[1] != L"append")
        return answer({"invalid_arguments", ""});
    bool pipe = false;
    std::string name, source, id;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == L"--stdin" && !pipe) { pipe = true; continue; }
        std::string* out = nullptr;
        if (args[i] == L"--name") out = &name;
        if (args[i] == L"--source") out = &source;
        if (args[i] == L"--id") out = &id;
        if (!out || !out->empty() || ++i >= args.size() || args[i].empty() || args[i].find(L"--") == 0)
            return answer({"invalid_arguments", ""});
        *out = wstring_to_utf8(args[i]);
    }
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (!pipe || name.empty() || GetFileType(input) != FILE_TYPE_PIPE)
        return answer({"pipe_required", ""});
    std::string body;
    for (;;) {
        char buffer[1024];
        DWORD n = 0;
        if (!ReadFile(input, buffer, sizeof buffer, &n, nullptr)) {
            if (GetLastError() == ERROR_BROKEN_PIPE) break;
            return answer({"input_error", ""});
        }
        if (!n) break;
        body.append(buffer, n);
        if (body.size() > MAX_PACKET) return answer({"too_long", ""});
    }
    return answer(append(name, source, std::move(body), id));
}

Result collect(DiaryStore& store, backup::SaveCoordinator& saver, bool repair) {
    Result result;
    if (store.inboxSecret().empty()) return result;
    Secret sk;
    Bytes pk(crypto_box_PUBLICKEYBYTES);
    if (!keys(store, sk, pk)) {
        result.error = "代写密钥不可用。";
        return result;
    }
    {
        File lock;
        if (!lockInbox(lock, repair)) {
            result.error = "投递箱暂不可用，将稍后重试。";
            return result;
        }
        if (repair && !ensurePublic(pk)) result.error = "无法发布投递公钥，请检查目录权限。";
    }
    // Only one interactive process can consume. Published letters are immutable,
    // so normal merges need not block writers during encryption or cloud backup.
    auto merged = drain(store, saver, pk, sk);
    if (!result.error.empty() && merged.error.empty()) merged.error = result.error;
    return merged;
}

Result toggle(DiaryStore& store, backup::SaveCoordinator& saver) {
    File lock;
    Result result;
    if (!lockInbox(lock, true)) {
        result.error = "投递箱正在使用，请重试。";
        return result;
    }
    Secret sk;
    Bytes pk(crypto_box_PUBLICKEYBYTES);
    if (store.inboxSecret().empty()) {
        if (crypto_box_keypair(pk.data(), sk.data) != 0) {
            result.error = "生成代写密钥失败。";
            return result;
        }
        Sensitive encoded{hex(sk.data, sizeof sk.data)};
        store.setInboxSecret(encoded.value);
        recordSave(result, saver.save(backup::SaveReason::AgentSettings));
        if (!result.saved) store.setInboxSecret("");
        else if (!ensurePublic(pk)) result.error = "密钥已保存，公钥发布失败。请检查权限并重新登录。";
        return result;
    }

    if (!keys(store, sk, pk)) {
        result.error = "代写密钥不可用。";
        return result;
    }
    // Drain while holding the same lock as append, before retiring the key.
    result = drain(store, saver, pk, sk);
    std::vector<std::string> pending;
    if (!scan(pending) || !pending.empty()) {
        result.error = "仍有投递未处理，未关闭。请稍后重试。";
        return result;
    }
    if (!DeleteFileA(publicFile.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND) {
        result.error = "无法撤下公钥，未关闭。";
        return result;
    }
    Sensitive previous{store.inboxSecret()};
    store.setInboxSecret("");
    recordSave(result, saver.save(backup::SaveReason::AgentSettings));
    if (!result.saved) {
        store.setInboxSecret(previous.value);
        ensurePublic(pk);
    }
    return result;
}

int calendarDay(const std::string& stamp) {
    SYSTEMTIME time{};
    if (!parseTime(stamp, time)) return -1;
    FILETIME ft{};
    SystemTimeToFileTime(&time, &ft);
    return static_cast<int>(((static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) |
                             ft.dwLowDateTime) / 864000000000ULL);
}

bool recent(const Json& meta, int today) {
    int day = calendarDay(meta.value("merged", ""));
    return day >= 0 && today >= day && today - day < 3;
}

bool eligible(const Json& meta, int today) {
    return recent(meta, today) && isId(meta.value("id", "")) && !meta.value("edited", false);
}

Result withdraw(DiaryStore& store, backup::SaveCoordinator& saver, const std::set<std::string>& ids) {
    Result result;
    if (ids.empty()) return result;
    int today = calendarDay(getCurrentTimestampStr());
    auto original = store.entries();
    size_t removed = 0;
    for (size_t i = store.entryCount(); i-- > 0;) {
        auto& rows = store.entries()[i]["segments"];
        const size_t before = rows.size();
        for (size_t j = rows.size(); j-- > 0;) {
            if (!attributed(rows[j])) continue;
            const auto& meta = rows[j]["agent"];
            if (eligible(meta, today) && ids.count(meta.value("id", ""))) rows.erase(j);
        }
        removed += before - rows.size();
        if (before && rows.empty()) store.removeEntry(i);
    }
    if (removed != ids.size()) {
        store.entries() = std::move(original);
        result.error = "选择中存在过期或受保护的记录，未撤回。请重新选择。";
        return result;
    }
    recordSave(result, saver.save(backup::SaveReason::AgentWithdraw));
    if (!result.saved) store.entries() = std::move(original);
    return result;
}

int unread(const DiaryStore& store) {
    int count = 0;
    for (const auto& entry : store.entries()) {
        for (const auto& row : entry["segments"]) {
            if (attributed(row) && row["agent"].value("unread", false)) ++count;
        }
    }
    return count;
}

} // namespace agent
