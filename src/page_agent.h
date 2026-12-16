#pragma once

class DiaryStore;
namespace backup { class SaveCoordinator; }

void agentPage(DiaryStore& store, backup::SaveCoordinator& saver);
