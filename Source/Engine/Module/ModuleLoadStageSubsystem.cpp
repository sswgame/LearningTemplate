#include "pch.h"

#include "Engine/Module/ModuleLoadStageSubsystem.h"

#include "Core/Subsystem/DelegateSubsystem.h"
#include "Core/Subsystem/SubsystemCollection.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Localization/LocalizationSubsystem.h"
#include "Engine/Module/ModuleLoaderSubsystem.h"
#include "Engine/Module/ReflectionSubsystem.h"
#include "Engine/Presentation/IEngineAudio.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/File/AsyncFileIOSubsystem.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ModuleLoadStageSubsystem::ModuleLoadStageSubsystem( const ISubsystemLocator* pScope )
        : _pScope{ pScope }
    {
    }

    SubsystemInitResult ModuleLoadStageSubsystem::initializeSubsystem()
    {
        ModuleLoaderSubsystem* pHost = findSubsystemFrom<ModuleLoaderSubsystem>( _pScope );
        if ( pHost != nullptr && pHost->loadTypeProviders() == false )
        {
            SW_LOG_ERROR_ID( "ModuleLoadStage.HostCouldNotLoad", "The host could not load its type-providing modules - scenes are not read" );
            return SubsystemInitResult::Failed;
        }
        engine::getSubsystem<TypeRegistry>().markAllModuleTypesRegistered();
        // 올라온 키트의 현지화 프로젝트를 붙인다(언리얼 플러그인 현지화 타깃). 엔진 프로젝트를 올리는 단계와 순서가 바뀌어도 같은 결과다.
        if ( engine::getSubsystem<LocalizationSubsystem>().syncModuleProjects() == false )
            return SubsystemInitResult::Failed;
        return SubsystemInitResult::Succeeded;
    }

    span<const utf8* const> ModuleLoadStageSubsystem::getSubsystemDependencies() const
    {
        // 현지화 관리자는 Shared 단계라 늘 먼저 서고 여기 적지 않는다(의존 목록은 같은 단계만 받는다).
        // 씬 관리자: 모듈 타입 등록이 진행 중인 씬 로드를 기다리고 로드된 씬의 틱 표를 다시 짓게 한다(`registerModuleTypes`) — 선 뒤에 올린다(초기화 의존 검사가 잡은 자리).
        static constexpr const utf8* kArrDependency[] = { ConfigSubsystem::kSubsystemName, kUnloadStageName, ReflectionSubsystem::kSubsystemName, SceneSubsystem::kSubsystemName };
        return kArrDependency;
    }
} // namespace sw

namespace sw
{
    // 모듈 라이브러리 창구는 호스트 범위에 있다 — 두 단계가 자기 범위에서 부모로 올라가며 찾는다(호스트 범위가 없으면 올리고 내릴 모듈이 없다).
    // 내리는 짝(`kUnloadStageName`)은 정지 한 줄이라 `DelegateSubsystem` 으로 함께 더한다.
    SW_ENGINE_SUBSYSTEM( ModuleLoadStageSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        const ISubsystemLocator* const pScope = &scope.getScope();
        (void)scope.emplaceSubsystem<ModuleLoadStageSubsystem>( pScope );

        static constexpr const utf8* kArrUnloadDependency[] = { CompressionCodecRegistrySubsystem::kSubsystemName, ReflectionSubsystem::kSubsystemName, AssetManager::kSubsystemName,
                                                                TaskSubsystem::kSubsystemName };
        // 오디오는 헤더 없이 이름으로 적는다(`IEngineAudio::kOwnerSubsystemName`) — 서버는 오디오를 짓지 않고, 없는 이름은 건너뛴다.
        static constexpr const utf8* kArrUnloadDependent[] = { AsyncFileIOSubsystem::kSubsystemName, IEngineAudio::kOwnerSubsystemName, InputSubsystem::kSubsystemName,
                                                               SceneSubsystem::kSubsystemName };
        (void)scope.getScope().add( make_unique<DelegateSubsystem>( ModuleLoadStageSubsystem::kUnloadStageName, kArrUnloadDependency, nullptr,
                                                                    SW_DELEGATE_LAMBDA( DelegateSubsystem::StopDelegate, [pScope]()
        {
            ModuleLoaderSubsystem* pHost = findSubsystemFrom<ModuleLoaderSubsystem>( pScope );
            if ( pHost != nullptr )
                pHost->onScenesReleased();
        } ),
                                                                    kArrUnloadDependent ) );
    } );
} // namespace sw
