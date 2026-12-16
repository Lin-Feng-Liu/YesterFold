#pragma once

#include <functional>
#include <string>

class DiaryStore;

int selectMainPage(const DiaryStore& store, const char* dataPath,
                   const std::function<bool()>& checkInbox, const std::wstring& notice);
