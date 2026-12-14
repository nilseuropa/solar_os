// SolarOS replacement for hideakitai/DebugLog's DebugLog.h.
//
// MsgPack includes this header for its LOG_ERROR/LOG_WARN/ASSERT macros. Off
// Arduino, the upstream header includes <iostream> and logs through std::cout,
// which links the whole iostream and locale runtime into any image that
// includes MsgPack.h. This header keeps the names the macros in
// DebugLogEnable.h expand to and drops the logger: a message MsgPack logs is
// discarded.
#pragma once
#ifndef ARX_DEBUGLOG_H
#define ARX_DEBUGLOG_H

#include <string>
#include <string.h>

#include <ArxTypeTraits.h>
#include <ArxContainer.h>

namespace arx {
namespace debug {

    enum class LogLevel { LVL_NONE, LVL_ERROR, LVL_WARN, LVL_INFO, LVL_DEBUG, LVL_TRACE };

    class Manager {
    public:
        static Manager& get() {
            static Manager manager;
            return manager;
        }

        template <typename... Args>
        void log(LogLevel, Args&&...) {}
    };

}  // namespace debug
}  // namespace arx

namespace DebugLog = arx::debug;

#include "DebugLogRestoreState.h"

#endif  // ARX_DEBUGLOG_H
