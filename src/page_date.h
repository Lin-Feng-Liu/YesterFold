#pragma once

#include <string>

class DiaryStore;
namespace backup { class SaveCoordinator; }

void editByDate(DiaryStore& store, backup::SaveCoordinator& saver);
