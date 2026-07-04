#pragma once

#include <string>

class DiaryStore;
namespace backup { class SaveCoordinator; }

void exportImportMenu(DiaryStore& store,
                      backup::SaveCoordinator& saver,
                      const char* exportPath,
                      const char* importPath);
