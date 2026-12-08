/**
 * @file ObjectIDAllocatorSubsystem.cpp
 * @brief 오브젝트 · 컴포넌트 id 번호 공간의 구현과 엔진 서비스 등록입니다.
 */
#include "pch.h"

#include "Engine/Object/GameObject/ObjectIDAllocatorSubsystem.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"

namespace sw
{
    ObjectIDAllocatorSubsystem::ObjectIDAllocatorSubsystem()
        : _objectIDs{}
        , _componentIDs{}
        , _objectNameInternCount{ 0 }
    {
    }

    uint64 ObjectIDAllocatorSubsystem::reserveObjectID( uint64 objectID )
    {
        _objectIDs.reserve( objectID );
        return objectID;
    }

    uint64 ObjectIDAllocatorSubsystem::reserveComponentID( uint64 componentID )
    {
        _componentIDs.reserve( componentID );
        return componentID;
    }
} // namespace sw

namespace sw
{
    // 오브젝트 · 컴포넌트 id 공간 — 엔진의 모든 씬이 나눠 쓴다(`SceneEngineSubsystems::makeFromBoundEngine` 이 칸에 싣는다).
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( ObjectIDAllocatorSubsystem, HostOnly, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( ObjectIDAllocatorSubsystem ) );
} // namespace sw
