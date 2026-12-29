#include "pch.h"

#include "Host/GameHost/StaticGameModuleLoader.h"

#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Module/ModuleAutoRegisterHeads.h"

#include "Host/GameHost/GameHostLoop.h"

namespace sw
{
    StaticGameModuleLoader::StaticGameModuleLoader( GameHostLoop& loop )
        : _loop{ loop }
    {
    }

    bool StaticGameModuleLoader::loadModuleLibraries( const ModuleCatalog& /*catalog*/, const ModuleResolution& /*resolution*/ )
    {
        return true; // 타입은 리플렉션 단계가 이미 모았고, 무엇을 링크할지는 CMake 가 같은 매니페스트로 정했다
    }

    bool StaticGameModuleLoader::startGameInstance()
    {
        // 정적 링크 표로 바로 세운다. 이 답이 곧 기동 결과다 — true 로 덮으면 배포 호스트가 게임 없이 선다.
        const expected<void> started = _loop.onAfterGameReload( DynamicLibraryView{} );
        if ( started.has_value() == false )
            SW_LOG_ERROR_ID( "StaticGameModuleLoader.GameNotStarted", "The game could not be started: %#", started.error() );
        return started.has_value();
    }

    DynamicLibraryView StaticGameModuleLoader::getLoadedModuleHandle( string_view /*moduleName*/ ) const
    {
        return DynamicLibraryView{}; // 정적 링크에는 "올린 모듈" 이 없다. 부르는 쪽이 빈 핸들을 처리한다
    }

    bool StaticGameModuleLoader::registerModuleTypes( string_view /*moduleName*/ )
    {
        return true; // 리플렉션 단계가 링크된 모든 등록자를 이미 올렸다(`engine::ModuleRegistrationUtil::registerHostLibraryTypes`)
    }

    void StaticGameModuleLoader::unregisterModuleTypes( string_view moduleName )
    {
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            engine::ModuleRegistrationUtil::unregisterModuleTypes( moduleName );
    }

    // 링크된 `exportGameAPI` 는 정적 구성에만 있다 — 이 함수만 전처리로 가른다. 동적 구성의 호스트는 이 적재기를 만들지 않는다
    // (배포 `HostLaunch` 와 정적 구성의 개발 계층만 만든다).
#if SW_WITH_DYNAMIC_MODULES
    bool StaticGameModuleLoader::exportGameAPITable( DynamicLibraryView /*library*/, GameAPI& outAPI )
    {
        outAPI = {};
        SW_LOG_ERROR_ID( "StaticGameModuleLoader.LinkedGameAPIMissing", "The statically linked game API is not in a build with dynamic modules - use the dynamic game module loader" );
        return false;
    }
#else
    bool StaticGameModuleLoader::exportGameAPITable( DynamicLibraryView /*library*/, GameAPI& outAPI )
    {
        if ( exportGameAPI( &outAPI ) == false )
        {
            outAPI = {};
            SW_LOG_ERROR_ID( "StaticGameModuleLoader.FailedBindGameAPI", "Failed to bind the statically linked GameAPI" );
            return false;
        }
        return true;
    }
#endif
} // namespace sw
