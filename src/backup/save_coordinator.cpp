#include "save_coordinator.h"

#include "../diary_store.h"

#include <windows.h>

#include <utility>

namespace backup {

namespace {

void secureZeroString(std::string& value) {
    if (!value.empty()) {
        SecureZeroMemory(&value[0], value.size());
    }
}

std::string buildSaveMessage(const SaveResult& result) {
    if (!result.localOk) return "保存失败，不触发备份。";
    if (result.backup.attempted && !result.backup.ok) {
        return "本地已保存。云备份失败：" + result.backup.message;
    }
    if (result.backup.attempted && result.backup.ok) {
        return "本地已保存。云备份成功：" + result.backup.message;
    }
    return "本地已保存。";
}

}

SaveCoordinator::SaveCoordinator(DiaryStore& store,
                                 std::string& password,
                                 std::string diaryPath,
                                 BackupCoordinator& backupCoordinator)
    : store_(store),
      password_(password),
      diaryPath_(std::move(diaryPath)),
      backupCoordinator_(backupCoordinator) {}

SaveResult SaveCoordinator::saveUsingPassword(SaveReason reason, const std::string& passwordForSave) {
    SaveResult result;
    result.localOk = store_.save(diaryPath_, passwordForSave);
    result.localMessage = result.localOk ? "本地已保存。" : "本地保存失败。";

    if (result.localOk) {
        result.backup = backupCoordinator_.afterLocalSave(store_, diaryPath_, reason);
    }

    result.message = buildSaveMessage(result);
    return result;
}

SaveResult SaveCoordinator::save(SaveReason reason) {
    return saveUsingPassword(reason, password_);
}

SaveResult SaveCoordinator::saveWithNewPassword(const std::string& newPassword) {
    SaveResult result = saveUsingPassword(SaveReason::PasswordChange, newPassword);
    if (result.localOk) {
        secureZeroString(password_);
        password_ = newPassword;
    }
    return result;
}

BackupResult SaveCoordinator::backupNow(SaveReason reason) {
    return backupCoordinator_.backupNow(store_, diaryPath_, reason);
}

bool SaveCoordinator::hasCloudBackupPassword() const {
    return !store_.cloudBackupPassword().empty();
}

bool SaveCoordinator::verifyPassword(const std::string& password) const {
    return password == password_;
}

SaveResult SaveCoordinator::saveCloudBackupPassword(const std::string& newPassword) {
    std::string previous = store_.cloudBackupPassword();
    store_.setCloudBackupPassword(newPassword);
    SaveResult result = save(SaveReason::PasswordChange);
    if (!result.localOk) store_.setCloudBackupPassword(previous);
    secureZeroString(previous);
    return result;
}

}
