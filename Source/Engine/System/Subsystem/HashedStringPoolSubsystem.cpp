#include "pch.h"

#include "Engine/System/Subsystem/HashedStringPoolSubsystem.h"

#include "Core/String/Name/hashed_string.h"

#include "Engine/System/Subsystem/DiagnosticsSubsystem.h"

namespace sw
{
    HashedStringPoolSubsystem::HashedStringPoolSubsystem()
        : _bInitialized{ SW_FALSE }
    {
    }

    HashedStringPoolSubsystem::~HashedStringPoolSubsystem()
    {
        if ( _bInitialized )
            HashedStringPool::shutdown();
    }

    SubsystemInitResult HashedStringPoolSubsystem::initializeSubsystem()
    {
        HashedStringPool::initialize();
        _bInitialized = SW_TRUE;
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> HashedStringPoolSubsystem::getSubsystemDependencies() const
    {
        // 풀의 블록도 메모리 프로파일러가 센다 — 그것이 먼저 선다.
        static constexpr const utf8* kArrDependency[] = { DiagnosticsSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw
