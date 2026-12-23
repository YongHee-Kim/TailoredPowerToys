#pragma once

#include <windows.h>

extern HINSTANCE g_hInst_imageResizer;

void ModuleAddRef() noexcept;
void ModuleRelease() noexcept;
