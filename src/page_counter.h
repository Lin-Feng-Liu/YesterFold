#pragma once

#include <string>

class DiaryStore;
namespace backup { class SaveCoordinator; }

void counterPage(DiaryStore& store, backup::SaveCoordinator& saver);
