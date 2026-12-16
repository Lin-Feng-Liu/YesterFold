#pragma once
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

class DiaryStore {
public:
    DiaryStore() : loaded_(false) {}
    ~DiaryStore();

    bool load(const std::string& filePath, const std::string& password);
    bool save(const std::string& filePath, const std::string& password) const;
    bool isLoaded() const { return loaded_; }

    void initEmpty();

    const std::string& inboxSecret() const;
    void setInboxSecret(const std::string& secret);
    bool received(const std::string& id) const;
    void setReceived(const std::string& id, bool value);

    const std::string& cloudBackupPassword() const;
    void setCloudBackupPassword(const std::string& password);

    nlohmann::json& entries() { return data_["entries"]; }
    const nlohmann::json& entries() const { return data_["entries"]; }
    size_t entryCount() const { return entries().size(); }

    // 查找指定日期的条目索引，未找到返回 -1
    int findEntry(int year, int month, int day) const;

    void addEntry(nlohmann::json entry);
    bool removeEntry(size_t index);
    bool updateEntry(size_t index, const nlohmann::json& entry);

    // 神秘计数器
    int getCounter() const;
    void setCounter(int value);
    std::vector<std::string> getCounterHistory() const;
    void pushCounterHistory(const std::string& timestamp, size_t maxCount = 0);
    void trimCounterHistoryTail(size_t removeCount);
    bool removeCounterHistoryAt(size_t index);

    // 返回按日期排序的条目索引
    std::vector<size_t> getSortedIndices() const;

private:
    nlohmann::json data_;
    bool loaded_;
};
