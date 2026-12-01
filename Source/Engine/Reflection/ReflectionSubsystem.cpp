#include "pch.h"

#include "Engine/Reflection/ReflectionSubsystem.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Module/ModuleRegistrarHeads.h"
#include "Engine/Reflection/TypeRegistry.h"

namespace sw
{
    ReflectionSubsystem::ReflectionSubsystem( unique_ptr<TypeRegistry> typeRegistry )
        : _typeRegistry{ std::move( typeRegistry ) }
    {
    }

    ReflectionSubsystem::~ReflectionSubsystem() = default;

    SubsystemInitResult ReflectionSubsystem::initializeSubsystem()
    {
        engine::registerHostLibraryTypes();
        return registerEnumNames();
    }

    void ReflectionSubsystem::shutdownSubsystem()
    {
        engine::unregisterGlobalVariableEnumNames();
    }

    span<const utf8* const> ReflectionSubsystem::getSubsystemDependents() const
    {
        static constexpr const utf8* kArrDependent[] = { ConfigSubsystem::kSubsystemName }; // 엔진 기본 에셋(위 층)은 자기 의존 칸에 리플렉션을 적는다
        return kArrDependent;
    }

    SubsystemInitResult ReflectionSubsystem::registerEnumNames()
    {
        if ( engine::registerGlobalVariableEnumNames() )
            return SubsystemInitResult::Succeeded;
        engine::unregisterGlobalVariableEnumNames();
        return SubsystemInitResult::Failed;
    }
} // namespace sw

namespace sw
{
    // 타입 표
    SW_ENGINE_SUBSYSTEM( ReflectionSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        const ReflectionSubsystem& reflection = scope.emplaceSubsystem<ReflectionSubsystem>( sw::make_unique<TypeRegistry>() );
        (void)scope.exposeMember( reflection, reflection.getTypeRegistry() ); // 새 범위 — 겹치지 않는다
    } );

    // 위 공장이 건 타입 표의 서브시스템 칸 — 컴포넌트 캐스트 · 직렬화가 프레임마다 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( TypeRegistry, GameVisible );
} // namespace sw
