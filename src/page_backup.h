#pragma once

namespace backup {
class BackupCoordinator;
class SaveCoordinator;
}

void backupPage(backup::SaveCoordinator& saver, backup::BackupCoordinator& backupCoordinator);
