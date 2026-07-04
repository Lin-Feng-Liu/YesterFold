#pragma once

#include <string>

namespace backup {

enum class BackupProviderKind {
    None,
    GitHub,
};

enum class BackupTrigger {
    Manual,
    AfterTodayEdit,
    OnExit,
    AfterEveryLocalSave,
};

enum class SaveReason {
    TodayEdit,
    DateEdit,
    Import,
    CounterChange,
    PasswordChange,
    Exit,
    ManualBackup,
};

struct BackupResult {
    bool ok = false;
    std::string message;
    bool attempted = false;
};

}
