#include "diary_store.h"
#include "crypto.h"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <cstddef>
#include <windows.h>

const std::string& DiaryStore::inboxSecret() const {
    static const std::string empty;
    auto it = data_.find("agent_secret");
    return it == data_.end() ? empty : it->get_ref<const std::string&>();
}

void DiaryStore::setInboxSecret(const std::string& secret) {
    auto it = data_.find("agent_secret");
    if (it != data_.end() && it->is_string()) {
        auto& previous = it->get_ref<std::string&>();
        sodium_memzero(previous.data(), previous.size());
    }
    if (secret.empty()) data_.erase("agent_secret");
    else data_["agent_secret"] = secret;
}

// Retain receipts after edits or removal so a replay cannot resurrect a withdrawal.
bool DiaryStore::received(const std::string& id) const {
    return data_.contains("agent_receipts") && data_["agent_receipts"].contains(id);
}

void DiaryStore::setReceived(const std::string& id, bool value) {
    if (value) data_["agent_receipts"][id] = true;
    else if (data_.contains("agent_receipts")) data_["agent_receipts"].erase(id);
}

DiaryStore::~DiaryStore() {
    if (data_.is_object()) setInboxSecret("");
    auto it = data_.find("cloud_backup_password");
    if (it != data_.end() && it->is_string()) {
        auto& password = it->get_ref<std::string&>();
        sodium_memzero(password.data(), password.size());
    }
}

const std::string& DiaryStore::cloudBackupPassword() const {
    static const std::string empty;
    auto it = data_.find("cloud_backup_password");
    return it == data_.end() ? empty : it->get_ref<const std::string&>();
}

void DiaryStore::setCloudBackupPassword(const std::string& password) {
    auto it = data_.find("cloud_backup_password");
    if (it != data_.end() && it->is_string()) {
        auto& previous = it->get_ref<std::string&>();
        sodium_memzero(previous.data(), previous.size());
    }
    if (password.empty()) data_.erase("cloud_backup_password");
    else data_["cloud_backup_password"] = password;
}

bool DiaryStore::load(const std::string& filePath, const std::string& password) {
    loaded_ = false;

    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;

    std::streamsize fileSize = file.tellg();
    file.seekg(0, std::ios::beg);

    std::vector<unsigned char> buffer(fileSize);
    if (!file.read(reinterpret_cast<char*>(buffer.data()), fileSize)) return false;
    file.close();

    auto plaintext = crypto::decryptFile(buffer.data(), buffer.size(), password.c_str());
    if (!plaintext.has_value()) return false;

    try {
        data_ = nlohmann::json::parse(plaintext.value());
        sodium_memzero(plaintext->data(), plaintext->size());
        // A malformed key must never be treated as an unconfigured backup.
        if (data_.contains("cloud_backup_password") &&
            (!data_["cloud_backup_password"].is_string() ||
             cloudBackupPassword().find('\0') != std::string::npos)) return false;
        if (data_.contains("agent_secret") &&
            (!data_["agent_secret"].is_string() || inboxSecret().size() != 2 * crypto_box_SECRETKEYBYTES ||
             inboxSecret().find_first_not_of("0123456789abcdef") != std::string::npos)) return false;
        if (data_.contains("agent_receipts") && !data_["agent_receipts"].is_object()) return false;
        loaded_ = true;
        return true;
    } catch (const nlohmann::json::exception&) {
        sodium_memzero(plaintext->data(), plaintext->size());
        std::cerr << "日记数据格式错误。" << std::endl;
        return false;
    }
}

bool DiaryStore::save(const std::string& filePath, const std::string& password) const {
    if (!loaded_) return false;

    std::string jsonStr = data_.dump(2);

    std::vector<unsigned char> encrypted;
    try {
        encrypted = crypto::encryptFile(jsonStr, password.c_str());
    } catch (const std::exception& e) {
        std::cerr << "加密失败: " << e.what() << std::endl;
        sodium_memzero(jsonStr.data(), jsonStr.size());
        return false;
    }
    sodium_memzero(jsonStr.data(), jsonStr.size());

    // Replace only a complete ciphertext, so a failed key change preserves the diary.
    unsigned char random[16];
    randombytes_buf(random, sizeof random);
    char suffix[33];
    sodium_bin2hex(suffix, sizeof suffix, random, sizeof random);
    std::string pendingPath = filePath + "." + suffix + ".tmp";
    std::ofstream file(pendingPath, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) return false;

    file.write(reinterpret_cast<const char*>(encrypted.data()), encrypted.size());
    file.close();
    bool ok = file.good() && MoveFileExA(pendingPath.c_str(), filePath.c_str(),
                                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileA(pendingPath.c_str());
    return ok;
}

void DiaryStore::initEmpty() {
    data_ = nlohmann::json::object();
    data_["version"] = 1;
    data_["entries"] = nlohmann::json::array();
    data_["counter"] = 0;
    data_["counter_history"] = nlohmann::json::array();
    loaded_ = true;
}

int DiaryStore::findEntry(int year, int month, int day) const {
    const auto& ents = entries();
    for (size_t i = 0; i < ents.size(); ++i) {
        const auto& e = ents[i];
        if (e.value("year", 0) == year &&
            e.value("month", 0) == month &&
            e.value("day", 0) == day) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DiaryStore::addEntry(nlohmann::json entry) {
    entries().push_back(std::move(entry));
}

bool DiaryStore::removeEntry(size_t index) {
    if (index >= entries().size()) return false;
    entries().erase(index);
    return true;
}

bool DiaryStore::updateEntry(size_t index, const nlohmann::json& entry) {
    if (index >= entries().size()) return false;
    entries()[index] = entry;
    return true;
}

std::vector<size_t> DiaryStore::getSortedIndices() const {
    std::vector<size_t> indices(entries().size());
    for (size_t i = 0; i < indices.size(); ++i) indices[i] = i;

    std::sort(indices.begin(), indices.end(), [this](size_t a, size_t b) {
        const auto& ea = entries()[a];
        const auto& eb = entries()[b];
        int ya = ea.value("year", 0), ma = ea.value("month", 0), da = ea.value("day", 0);
        int yb = eb.value("year", 0), mb = eb.value("month", 0), db = eb.value("day", 0);
        if (ya != yb) return ya < yb;
        if (ma != mb) return ma < mb;
        return da < db;
    });
    return indices;
}

int DiaryStore::getCounter() const {
    if (!data_.contains("counter")) return 0;
    return data_["counter"].get<int>();
}

void DiaryStore::setCounter(int value) {
    data_["counter"] = value;
}

std::vector<std::string> DiaryStore::getCounterHistory() const {
    std::vector<std::string> history;
    if (!data_.contains("counter_history") || !data_["counter_history"].is_array()) return history;

    for (const auto& item : data_["counter_history"]) {
        if (item.is_string()) history.push_back(item.get<std::string>());
    }
    return history;
}

void DiaryStore::pushCounterHistory(const std::string& timestamp, size_t maxCount) {
    if (!data_.contains("counter_history") || !data_["counter_history"].is_array()) {
        data_["counter_history"] = nlohmann::json::array();
    }

    auto& history = data_["counter_history"];
    history.push_back(timestamp);
    if (maxCount > 0) {
        while (history.size() > maxCount) {
            history.erase(history.begin());
        }
    }
}

void DiaryStore::trimCounterHistoryTail(size_t removeCount) {
    if (removeCount == 0) return;
    if (!data_.contains("counter_history") || !data_["counter_history"].is_array()) return;

    auto& history = data_["counter_history"];
    while (removeCount > 0 && !history.empty()) {
        history.erase(history.end() - 1);
        --removeCount;
    }
}

bool DiaryStore::removeCounterHistoryAt(size_t index) {
    if (!data_.contains("counter_history") || !data_["counter_history"].is_array()) return false;
    auto& history = data_["counter_history"];
    if (index >= history.size()) return false;
    history.erase(history.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}
