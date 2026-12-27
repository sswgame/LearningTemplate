#include "pch.h"

#include "Engine/System/Subsystem/MemoryBudgetSubsystem.h"

#include "Core/File/FileUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/System/Subsystem/ContentRootSubsystem.h"
#include "Engine/System/Subsystem/CrashHandlerSubsystem.h"

namespace sw
{
    MemoryBudgetSubsystem::MemoryBudgetSubsystem( const CrashHandlerSubsystem& crashHandler )
        : _crashHandler{ crashHandler }
        , _monitor{}
        , _bBudgetApplied{ SW_FALSE }
    {
    }

    void MemoryBudgetSubsystem::onFrameEnd()
    {
        if ( _bBudgetApplied == false )
        {
            _bBudgetApplied = SW_TRUE;
            if ( _crashHandler.isCrashReporterProcess() == false )
                MemoryBudgetMonitor::applyEngineBudget();
        }
        _monitor.onFrameEnd();
    }

    span<const utf8* const> MemoryBudgetSubsystem::getSubsystemDependencies() const
    {
        // 예산 표는 게임 프로젝트 폴더에 있다 — 콘텐츠 루트 · 게임을 정하는 단계 뒤에 선다.
        static constexpr const utf8* kArrDependency[] = { ContentRootSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw
