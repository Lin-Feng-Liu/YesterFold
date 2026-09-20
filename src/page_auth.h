#pragma once

#include "ui_render.h"

#include <string>

namespace backup { class SaveCoordinator; }

std::string readPassword(const std::string& prompt);
std::string readLoginPassword(int failedAttempts, int maxAttempts);
InputResult readPasswordCancelable(const std::string& prompt);
InputResult readCloudBackupPassword(bool confirmation);
bool changePasswordInteractive(const std::string& currentPass, backup::SaveCoordinator& saver);
