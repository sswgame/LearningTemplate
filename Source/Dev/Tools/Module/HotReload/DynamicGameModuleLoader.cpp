#include "pch.h"

#include "Dev/Tools/Module/HotReload/DynamicGameModuleLoader.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Module/HotReload/ModuleCompiler.h"
#include "Dev/Tools/Module/HotReload/ModuleHotReloadManager.h"

#include "Engine/Base/Module/GameAPI.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Module/ModuleCatalog.h"
#include "Engine/System/Module/ModuleInstanceUtil.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        /** @brief 이 TU 전용 도우미 모음입니다(유니티 빌드에서 이름이 충돌하지 않도록 TU 이름을 붙입니다). */
        struct DynamicGameModuleLoaderInternal
        {
            /** @brief 게임 모듈 라이브러리의 ABI · API 표 심볼 이름입니다. 바인딩과 리로드 전 검사가 같이 쓴다. */
            static constexpr ModuleAPISymbols kGameModuleSymbols{ config::kTargetGameModule, "exportGameAPI", "Game" };
        };
    } // namespace

    DynamicGameModuleLoader::DynamicGameModuleLoader( IHostLoop& loop, ModuleHotReloadManager& reloadManager )
        : _loop{ loop }
        , _reloadManager{ reloadManager }
        , _moduleCompiler{ nullptr }
        , _listGameScopeModule{}
        , _beforeCommitBatchSubscription{}
    {
    }

    DynamicGameModuleLoader::~DynamicGameModuleLoader()
    {
        DynamicGameModuleLoader::onAfterShutdown(); // 루프가 `shutdown` 없이 지워지는 길(헤드리스 부팅)도 뗀다
    }

    void DynamicGameModuleLoader::onAfterShutdown()
    {
        _beforeCommitBatchSubscription.reset();
        _reloadManager.unregisterFlushWorkers();
        _reloadManager.unregisterModuleClient( sw::config::kTargetGameModule, _gameReloadClient );
        for ( const string& moduleName : _listGameScopeModule )
        {
            _reloadManager.unregisterModuleClient( moduleName, _kitReloadClient ); // 공용 모듈 이름은 칸이 없어 아무 일도 없다
        }
    }

    bool DynamicGameModuleLoader::loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution )
    {
        const ScopedMemoryTag moduleMemoryTag{ kGameModuleMemoryTag }; // 라이브러리 로드가 모듈의 정적 등록자를 돌린다

        // 로드 순서는 매니페스트의 의존이 정한다(의존이 먼저, 동점은 이름 순). 공용 모듈(GameFramework)은 그것을 링크하는 키트와 SWGame 보다 먼저
        // 로드되므로 제 이름으로 등록된다(`ModuleHotReloadManager::loadSharedModule` 의 이유).
        for ( const string& moduleName : resolution._listLoadOrder )
        {
            const ModuleManifest* pManifest = catalog.findManifest( moduleName );
            if ( pManifest == nullptr )
                continue;
            if ( pManifest->_type == ModuleType::GameFramework )
            {
                if ( _reloadManager.loadSharedModule( moduleName ) == false )
                {
                    SW_LOG_ERROR_ID( "DynamicGameModuleLoader.SharedModuleLoadFailed", "Shared module load failed (%#)", moduleName );
                    return false;
                }
                _listGameScopeModule.push_back( moduleName );
                continue;
            }
            if ( pManifest->_type == ModuleType::DevFeature )
            {
                // 개발 기능은 게임 범위가 아니다. 게임이 의존하지 않고 리로드가 게임을 내리지 않는다. 주인 창구 없이 등록자(`SW_DEV_FEATURE`)로만 붙고 떨어지며,
                // 못 올리면 그 기능만 없이 돈다(에디터 확장과 같다 — 언리얼도 Developer 모듈 하나가 지면 그 플러그인만 끈다).
                if ( _reloadManager.registerModule( moduleName, pManifest->_listDependency ) == false )
                    SW_LOG_ERROR_ID( "DynamicGameModuleLoader.DevFeatureRegisterFailed", "Dev feature module %# could not be loaded - the game runs without it", moduleName );
                continue;
            }
            if ( pManifest->_type != ModuleType::Kit )
                continue;

            if ( _reloadManager.registerModule( moduleName, pManifest->_listDependency ) == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleLoader.KitModuleRegisterFailed", "Kit module register failed (%#)", moduleName );
                return false;
            }
            _reloadManager.rebindModuleClient( moduleName, _kitReloadClient );
            _listGameScopeModule.push_back( moduleName ); // 중간에 지고 나가도 건 창구를 뗄 수 있게 걸 때마다 적는다
        }

        // 게임 모듈은 라이브러리만 로드한다(타입 등록까지). 등록이 곧 첫 로드의 "리로드 직후" 를 부르므로 주인 창구는 등록 뒤에 건다 —
        // 인스턴스 생성은 기동(`startGameInstance` 의 `runAfterReload`)이 하고, 첫 로드의 API 표 대조는 그 바인딩(`linkGameAPI`)이 같은 검사로 한다.
        if ( resolution.isActive( sw::config::kTargetGameModule ) == false )
            return true; // 테스트 자식이 연 모듈에 게임이 없다(`ModuleResolution::keepOnly`)
        if ( _reloadManager.registerModule( sw::config::kTargetGameModule, _listGameScopeModule ) == false )
        {
            SW_LOG_ERROR_ID( "DynamicGameModuleLoader.SWGameModuleRegisterFailed", "SWGame module register failed" );
            return false;
        }
        _reloadManager.rebindModuleClient( sw::config::kTargetGameModule, _gameReloadClient );

        if ( _reloadManager.isGraphBroken() )
        {
            SW_LOG_ERROR_ID( "DynamicGameModuleLoader.HotReloadGraphBrokenDuring", "HotReload graph broken during module registration — aborting initialize" );
            return false;
        }

        _beforeCommitBatchSubscription = _reloadManager.addOnBeforeCommitBatch(
            SW_DELEGATE_METHOD( ModuleHotReloadManager::OnBeforeCommitBatchDelegate, &DynamicGameModuleLoader::onBeforeCommitBatch, this ) );
        return true;
    }

    bool DynamicGameModuleLoader::startGameInstance()
    {
        _moduleCompiler = make_unique<ModuleCompiler>( _reloadManager.getBuildWatch() ); // 빌드 시작 · 끝을 리로드 매니저에 알리는 구현

        // 매니저가 비우기를 부르는 것은 모듈을 내리기 직전(리로드)뿐이다 — 종료는 루프의 `shutdown` 이 이 콜백을 놓은 뒤 매니저를 내린다.
        _reloadManager.rebindFlushWorkers( SW_DELEGATE_LAMBDA( ModuleHotReloadManager::FlushWorkersDelegate, [this]()
        { _loop.flushRenderWorkers( FlushReason::Reload ); } ) );

        BLOCK( "SWGame 인스턴스 생성" )
        {
            if ( _reloadManager.runAfterReload( sw::config::kTargetGameModule ) == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleLoader.SWGameInstanceCouldNot", "SWGame instance could not be started" );
                return false;
            }
        }
        return true;
    }

    DynamicLibraryView DynamicGameModuleLoader::getLoadedModuleHandle( string_view moduleName ) const
    {
        return _reloadManager.getModuleHandle( moduleName );
    }

    bool DynamicGameModuleLoader::exportGameAPITable( DynamicLibraryView library, GameAPI& outAPI )
    {
        return ModuleInstanceUtil::exportAPIFromLibrary<GameAPI, PFN_ExportGameAPI>( library, DynamicGameModuleLoaderInternal::kGameModuleSymbols, outAPI );
    }

    bool DynamicGameModuleLoader::registerModuleTypes( string_view moduleName )
    {
        return _reloadManager.registerModuleTypes( moduleName );
    }

    void DynamicGameModuleLoader::unregisterModuleTypes( string_view moduleName )
    {
        _reloadManager.unregisterModuleTypes( moduleName );
    }

    // ======================================================================
    // HotReload 콜백. 리로드 매니저에 건 주인 창구(`GameReloadClient` · `KitReloadClient`)와 배치 직전 콜백이 부른다.
    // ======================================================================

    bool DynamicGameModuleLoader::onBeforeCommitBatch( const vector<string>& listModuleName )
    {
        for ( const string& name : listModuleName )
        {
            const bool bGameScope = name == sw::config::kTargetGameModule || VectorUtil::contains( _listGameScopeModule, name );
            if ( bGameScope == false )
                continue;
            if ( _loop.suspendGameForReload() == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleLoader.GameCouldNotSerialize", "The game could not serialize its state for the reload — keeping the old game modules running" );
                return false;
            }
            return true;
        }
        return true;
    }

    bool DynamicGameModuleLoader::isGameLibraryUsable( DynamicLibraryView library ) const
    {
        return ModuleInstanceUtil::isLibraryUsable<GameAPI, PFN_ExportGameAPI>( library, DynamicGameModuleLoaderInternal::kGameModuleSymbols );
    }

    void DynamicGameModuleLoader::onAfterKitReload()
    {
        SceneSubsystem* const pSceneManager = engine::EngineScopeUtil::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return;
        vector<Scene*> listScene;
        pSceneManager->collectAllScenes( listScene );
        for ( Scene* const pScene : listScene )
        {
            if ( pScene->getObjectManager() != nullptr )
                pScene->getObjectManager()->markTickStagesDirty(); // 기본값은 다시 저장하지 않는다(ModuleTypeRegistry 의 같은 위치 참고).
        }
    }

    expected<void> DynamicGameModuleLoader::KitReloadClient::onAfterReload( DynamicLibraryView /*library*/ )
    {
        _owner.onAfterKitReload();
        return {}; // 키트는 세울 인스턴스가 없어 지지 않는다
    }

    void DynamicGameModuleLoader::KitReloadClient::onReloadFault( uint32 faultCode )
    {
        // 키트에는 호스트가 받은 인스턴스 · API 표가 없어 버릴 것이 없다. 게임은 배치 앞에서 이미 내렸다(`onBeforeCommitBatch`).
        SW_LOG_ERROR_ID( "DynamicGameModuleLoader.KitModuleFaultedAfter", "Kit module faulted after the reload (code 0x%08x) — restart the process",
                         faultCode );
    }
} // namespace sw
