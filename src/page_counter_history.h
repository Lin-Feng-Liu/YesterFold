#pragma once

#include <string>

class DiaryStore;
namespace backup { class SaveCoordinator; }

void browseCounterHistory(DiaryStore& store, backup::SaveCoordinator& saver);
