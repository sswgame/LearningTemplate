#include "pch.h"

#include "Engine/System/Module/ModuleLoadPhaseSubsystem.h"

#include "Core/Subsystem/DelegateSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Audio/Interface/IEngineAudio.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Module/ModuleLoaderSubsystem.h"
#include "Engine/System/Module/ReflectionSubsystem.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ModuleLoadPhaseSubsystem::ModuleLoadPhaseSubsystem( const ISubsystemLocator* pScope )
        : _pScope{ pScope }
    {
    }

    SubsystemInitResult ModuleLoadPhaseSubsystem::initializeSubsystem()
    {
        ModuleLoaderSubsystem* pHost = ISubsystemLocator::findSubsystemFrom<ModuleLoaderSubsystem>( _pScope );
        if ( pHost != nullptr && pHost->loadTypeProviders() == false )
        {
            SW_LOG_ERROR_ID( "ModuleLoadStage.HostCouldNotLoad", "The host could not load its type-providing modules - scenes are not read" );
            return SubsystemInitResult::Failed;
        }
        engine::EngineScopeUtil::getSubsystem<TypeRegistry>().markAllModuleTypesRegistered();
        // 올라온 키트의 현지화 프로젝트를 붙인다(언리얼 플러그인 현지화 타깃). 엔진 프로젝트를 올리는 단계와 순서가 바뀌어도 같은 결과다.
        if ( engine::EngineScopeUtil::getSubsystem<LocalizationSubsystem>().syncModuleProjects() == false )
            return SubsystemInitResult::Failed;
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> ModuleLoadPhaseSubsystem::getSubsystemDependencies() const
    {
        // 현지화 관리자는 Shared 단계라 늘 먼저 서고 여기 적지 않는다(의존 목록은 같은 단계만 받는다).
        // 씬 관리자: 모듈 타입 등록이 진행 중인 씬 로드를 기다리고 로드된 씬의 틱 표를 다시 짓게 한다(`ModuleRegistrationUtil::registerModuleTypes`) — 선 뒤에 올린다(초기화 의존 검사가 잡은 자리).
        static constexpr const utf8* kDependencies[] = { ConfigSubsystem::kSubsystemName, kUnloadPhaseName, ReflectionSubsystem::kSubsystemName, SceneSubsystem::kSubsystemName };
        return kDependencies;
    }

    namespace
    {
        struct ModuleLoadPhaseSubsystemInternal
        {
            /** @brief 내리는 짝(`ModuleLoadPhaseSubsystem::kUnloadPhaseName`)을 @p scope 에 더합니다. 정지 한 줄이라 `DelegateSubsystem` 이다. 등록 매크로 인자 안에서는 중괄호 목록의 쉼표가 인자를 가르므로 배열을 여기 둔다. */
            static void addUnloadPhase( SubsystemCollection& scope )
            {
                static constexpr const utf8* kDependencies[] = { CompressionCodecRegistrySubsystem::kSubsystemName, ReflectionSubsystem::kSubsystemName, AssetManager::kSubsystemName,
                                                                 TaskSubsystem::kSubsystemName };
                // 오디오는 헤더 없이 이름으로 적는다(`IEngineAudio::kOwnerSubsystemName`). 서버는 오디오를 짓지 않고, 없는 이름은 건너뛴다.
                static constexpr const utf8*   kDependentArray[] = { AsyncFileIOSubsystem::kSubsystemName, IEngineAudio::kOwnerSubsystemName, InputSubsystem::kSubsystemName,
                                                                     SceneSubsystem::kSubsystemName };
                const ISubsystemLocator* const pScope            = &scope;
                (void)scope.add( make_unique<DelegateSubsystem>( ModuleLoadPhaseSubsystem::kUnloadPhaseName, MemoryTag::Reflection, kDependencies, nullptr,
                                                                 SW_DELEGATE_LAMBDA( DelegateSubsystem::StopDelegate, [pScope]()
                {
                    ModuleLoaderSubsystem* pHost = ISubsystemLocator::findSubsystemFrom<ModuleLoaderSubsystem>( pScope );
                    if ( pHost != nullptr )
                        pHost->onScenesReleased();
                } ),
                                                                 kDependentArray ) );
            }
        };
    } // namespace

    // 모듈 라이브러리 창구는 호스트 범위에 있다 — 두 단계가 자기 범위에서 부모로 올라가며 찾는다(호스트 범위가 없으면 올리고 내릴 모듈이 없다).
    SW_ENGINE_SUBSYSTEM( ModuleLoadPhaseSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        (void)scope.emplaceSubsystem<ModuleLoadPhaseSubsystem>( &scope.getScope() );
        ModuleLoadPhaseSubsystemInternal::addUnloadPhase( scope.getScope() );
    } );
} // namespace sw
