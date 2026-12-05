#include "pch.h"

#include "Engine/CoreSubsystems/StaticStorageSubsystem.h"

#include "Core/Memory/LifetimeScope.h"

#include "Engine/CoreSubsystems/ContentRootSubsystem.h"

namespace sw
{
    SubsystemInitResult StaticStorageSubsystem::initializeSubsystem()
    {
        // 범위는 `Engine::initialize` 가 코어 범위를 세우기 전에 연다(여기서 열면 앞선 코어 서브시스템이 닫힌 범위에서 돈다).
        SW_ASSERT( LifetimeScope::getGlobal().isClosed() == false );
        return SubsystemInitResult::Succeeded;
    }

    void StaticStorageSubsystem::shutdownSubsystem()
    {
        // 엔진 수명 범위를 닫는다 — 그 범위가 소유한 저장소(`ScopeOwned`)가 만든 역순으로 소멸한다. 레지스트리 저장소는 등록 해제가 비면 놓고, 남은 등록은 새로 잡지 않고 제자리에 둔다(`RegistrationList::remove`).
        LifetimeScope::getGlobal().close();
    }

    span<const utf8* const> StaticStorageSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { ContentRootSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw
