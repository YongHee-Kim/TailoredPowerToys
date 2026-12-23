#pragma once

#ifndef STRICT
#define STRICT
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "targetver.h"
#include "resource.h"

#include <windows.h>
#include <ShlObj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <wil/resource.h>
#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
