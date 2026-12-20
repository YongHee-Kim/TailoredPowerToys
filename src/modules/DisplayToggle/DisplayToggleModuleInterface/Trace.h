#pragma once

#include <common/Telemetry/TraceBase.h>

class Trace : public telemetry::TraceBase
{
public:
    static void EnableDisplayToggle(const bool enabled) noexcept;
    static void ActivateDisplayToggle() noexcept;
};
