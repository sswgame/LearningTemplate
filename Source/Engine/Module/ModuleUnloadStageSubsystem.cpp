#include "pch.h"

#include "Core/Task/TaskSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Module/ModuleLoadStageSubsystem.h"
#include "Engine/Module/ModuleLoaderSubsystem.h"
#include "Engine/Presentation/IEngineAudioDriver.h"
#include "Engine/Reflection/ReflectionSubsystem.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"
#include "Foundation/File/AsyncFileIOSubsystem.h"

namespace sw
{
    ModuleUnloadStageSubsystem::ModuleUnloadStageSubsystem( const ISubsystemLocator* pScope )
        : _pScope{ pScope }
    {
    }

    void ModuleUnloadStageSubsystem::shutdownSubsystem()
    {
        ModuleLoaderSubsystem* pHost = findSubsystemFrom<ModuleLoaderSubsystem>( _pScope );
        if ( pHost != nullptr )
            pHost->onScenesReleased();
    }

    span<const utf8* const> ModuleUnloadStageSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { CompressionCodecRegistrySubsystem::kSubsystemName, ReflectionSubsystem::kSubsystemName, AssetManager::kSubsystemName,
                                                          TaskSubsystem::kSubsystemName };
        return kArrDependency;
    }

    span<const utf8* const> ModuleUnloadStageSubsystem::getSubsystemDependents() const
    {
        // 오디오는 헤더 없이 이름으로 적는다(`IEngineAudioDriver::kOwnerSubsystemName`) — 서버는 오디오를 짓지 않고, 없는 이름은 건너뛴다.
        static constexpr const utf8* kArrDependent[] = { AsyncFileIOSubsystem::kSubsystemName, IEngineAudioDriver::kOwnerSubsystemName, InputSubsystem::kSubsystemName, SceneSubsystem::kSubsystemName };
        return kArrDependent;
    }
} // namespace sw

namespace sw
{
    // 모듈 라이브러리 창구는 호스트 범위에 있다 — 두 단계가 자기 범위에서 부모로 올라가며 찾는다(호스트 범위가 없으면 올리고 내릴 모듈이 없다).
    SW_ENGINE_SUBSYSTEM( ModuleUnloadStageSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        (void)scope.emplaceSubsystem<ModuleUnloadStageSubsystem>( &scope.getScope() );
    } );
} // namespace sw
