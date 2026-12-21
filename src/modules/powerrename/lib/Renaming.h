#pragma once

#include <PowerRenameInterfaces.h>

bool DoRename(Microsoft::WRL::ComPtr<IPowerRenameRegEx>& spRenameRegEx, unsigned long& itemEnumIndex, Microsoft::WRL::ComPtr<IPowerRenameItem>& spItem);
