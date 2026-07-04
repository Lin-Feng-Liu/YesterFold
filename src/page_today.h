#pragma once

#include <string>

class DiaryStore;
namespace backup { class SaveCoordinator; }

void writeOrEditToday(DiaryStore& store, backup::SaveCoordinator& saver);
