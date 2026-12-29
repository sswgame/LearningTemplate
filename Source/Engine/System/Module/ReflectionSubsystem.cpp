#include "pch.h"

#include "Engine/System/Module/ReflectionSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ReflectionSubsystem::ReflectionSubsystem( unique_ptr<TypeRegistry> typeRegistry )
        : _typeRegistry{ std::move( typeRegistry ) }
    {
    }

    ReflectionSubsystem::~ReflectionSubsystem() = default;

    SubsystemInitResult ReflectionSubsystem::initializeSubsystem()
    {
        if ( engine::ModuleRegistrationUtil::registerHostLibraryTypes() == false )
            return SubsystemInitResult::Failed;
        return registerEnumNames();
    }

    void ReflectionSubsystem::shutdownSubsystem()
    {
        engine::ModuleRegistrationUtil::unregisterGlobalVariableEnumNames();
    }

    span<const utf8* const> ReflectionSubsystem::getSubsystemDependents() const
    {
        // 설정 · 엔진 기본 에셋(enum 이름 풀이)과 파일 IO(기동 로그가 `EnumNameCache::getEnumName` 으로 백엔드 이름을 읽는다)는 아래 층이라 이 이름을 모른다 — 여기에 적는다.
        static constexpr const utf8* kDependentArray[] = { ConfigSubsystem::kSubsystemName, EngineDefaultAssetsSubsystem::kSubsystemName, AsyncFileIOSubsystem::kSubsystemName };
        return kDependentArray;
    }

    SubsystemInitResult ReflectionSubsystem::registerEnumNames()
    {
        if ( engine::ModuleRegistrationUtil::registerGlobalVariableEnumNames() )
            return SubsystemInitResult::Succeeded;
        engine::ModuleRegistrationUtil::unregisterGlobalVariableEnumNames();
        return SubsystemInitResult::Failed;
    }

    // 타입 표
    SW_ENGINE_SUBSYSTEM( ReflectionSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        const ReflectionSubsystem& reflection = scope.emplaceSubsystem<ReflectionSubsystem>( sw::make_unique<TypeRegistry>() );
        (void)scope.exposeMember( reflection, reflection.getTypeRegistry() ); // 새 범위 — 겹치지 않는다
    } );

    // 위 공장이 건 타입 표의 서브시스템 칸 — 컴포넌트 캐스트 · 직렬화가 프레임마다 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( TypeRegistry );
} // namespace sw
