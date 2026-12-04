#include "pch.h"

#include "Dev/Tools/ModuleReload/DynamicGameModuleManager.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/ModuleReload/HotReload/ModuleHotReloadManager.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Module/ModuleCatalog.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Host/ModuleManager/ModuleInstanceUtil.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    DynamicGameModuleManager::DynamicGameModuleManager( ModuleHotReloadManager& reloadManager )
        : GameModuleManager{}
        , _reloadManager{ reloadManager }
        , _moduleCompiler{ nullptr }
        , _listGameScopeModule{}
        , _listReloadSubscription{}
    {
    }

    DynamicGameModuleManager::~DynamicGameModuleManager()
    {
        // 공통 호스트의 소멸자 안에서는 가상 함수가 이 클래스로 오지 않는다 — 컴파일러 · 구독을 여기서 먼저 놓는다.
        shutdown();
    }

    bool DynamicGameModuleManager::loadModuleLibraries( const ModuleCatalog& catalog, const ModuleResolution& resolution )
    {
        const ScopedMemoryTag moduleMemoryTag{ kGameModuleMemoryTag }; // 라이브러리 로드가 모듈의 정적 등록자를 돌린다
        vector<string>        listGameModule;

        // 로드 순서는 매니페스트의 의존이 정한다(의존이 먼저, 동점은 이름 순). 공용 모듈(GameFramework)은 그것을 링크하는 키트와 SWGame 보다 먼저
        // 로드되므로 제 이름으로 등록된다(`ModuleHotReloadManager::loadSharedModule` 의 이유).
        for ( const string& moduleName : resolution._listLoadOrder )
        {
            const ModuleManifest* pManifest = catalog.findManifest( moduleName );
            if ( pManifest == nullptr )
                continue;
            if ( pManifest->_kind == ModuleKind::GameFramework )
            {
                if ( _reloadManager.loadSharedModule( moduleName ) == false )
                {
                    SW_LOG_ERROR_ID( "DynamicGameModuleManager.SharedModuleLoadFailed", "Shared module load failed (%#)", moduleName );
                    return false;
                }
                listGameModule.push_back( moduleName );
                continue;
            }
            if ( pManifest->_kind != ModuleKind::Kit )
                continue;

            if ( _reloadManager.registerModule( moduleName, pManifest->collectDependencyNames() ) == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleManager.KitModuleRegisterFailed", "Kit module register failed (%#)", moduleName );
                return false;
            }
            holdReloadSubscription( _reloadManager.registerModuleClient( moduleName, _kitReloadClient ) );
            listGameModule.push_back( moduleName );
        }

        // 게임 모듈은 라이브러리만 로드한다(타입 등록까지). 등록이 곧 첫 로드의 "리로드 직후" 를 부르므로 주인 창구는 등록 뒤에 건다 —
        // 인스턴스 생성은 기동(`startGameInstance` 의 `runAfterReload`)이 하고, 첫 로드의 API 표 대조는 그 바인딩(`linkGameAPI`)이 같은 검사로 한다.
        _listGameScopeModule = listGameModule; // SWGame 은 이름으로 따로 본다(onBeforeCommitBatch)
        if ( resolution.isActive( sw::config::kTargetGameModule ) == false )
            return true; // 테스트 자식이 연 모듈에 게임이 없다(`ModuleResolution::keepOnly`)
        if ( _reloadManager.registerModule( sw::config::kTargetGameModule, listGameModule ) == false )
        {
            SW_LOG_ERROR_ID( "DynamicGameModuleManager.SWGameModuleRegisterFailed", "SWGame module register failed" );
            return false;
        }
        holdReloadSubscription( _reloadManager.registerModuleClient( sw::config::kTargetGameModule, _gameReloadClient ) );

        if ( _reloadManager.isGraphBroken() )
        {
            SW_LOG_ERROR_ID( "DynamicGameModuleManager.HotReloadGraphBrokenDuring", "HotReload graph broken during module registration — aborting initialize" );
            return false;
        }

        holdReloadSubscription( _reloadManager.addOnBeforeCommitBatch(
            SW_DELEGATE_METHOD( ModuleHotReloadManager::OnBeforeCommitBatchDelegate, &DynamicGameModuleManager::onBeforeCommitBatch, this ) ) );
        return true;
    }

    bool DynamicGameModuleManager::startGameInstance()
    {
        _moduleCompiler = _reloadManager.createModuleCompiler(); // 빌드 시작 · 끝을 리로드 매니저에 알리는 구현

        // 매니저가 비우기를 부르는 것은 모듈을 내리기 직전(리로드)뿐이다 — 종료는 `shutdown` 이 이 콜백을 놓은 뒤 매니저를 내린다.
        holdReloadSubscription( _reloadManager.registerFlushWorkers( SW_DELEGATE_LAMBDA( ModuleHotReloadManager::FlushWorkersDelegate, [this]()
        { flushRenderWorkers( FlushReason::Reload ); } ) ) );

        BLOCK( "SWGame 인스턴스 생성" )
        {
            if ( _reloadManager.runAfterReload( sw::config::kTargetGameModule ) == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleManager.SWGameInstanceCouldNot", "SWGame instance could not be started" );
                return false;
            }
        }
        return true;
    }

    void DynamicGameModuleManager::shutdown()
    {
        _moduleCompiler.reset(); // 소멸이 도는 빌드를 취소하고 빌드 스레드를 기다린다
        GameModuleManager::shutdown();
        // 콜백은 이 객체의 메서드를 가리킨다. 실행 파일은 호스트를 먼저 지우고 나중에 리로드 매니저를 정리하므로, 이 객체가 건 것(모듈마다의 칸 ·
        // 배치 직전 · 비우기)을 지금 놓는다. 놓는 것은 이 객체의 구독뿐이다 — 다른 쪽(서버)이 건 배치 콜백은 그쪽 수명을 따른다.
        _listReloadSubscription.clear();
    }

    DynamicLibraryView DynamicGameModuleManager::getLoadedModuleHandle( string_view moduleName ) const
    {
        return _reloadManager.getModuleHandle( moduleName );
    }

    bool DynamicGameModuleManager::registerModuleTypes( string_view moduleName )
    {
        return _reloadManager.registerModuleTypes( moduleName );
    }

    void DynamicGameModuleManager::unregisterModuleTypes( string_view moduleName )
    {
        _reloadManager.unregisterModuleTypes( moduleName );
    }

    void DynamicGameModuleManager::markReloadGraphBroken( const utf8* pReason )
    {
        _reloadManager.markGraphBroken( pReason != nullptr ? pReason : "unspecified" );
    }

    // ======================================================================
    // HotReload 콜백. 리로드 매니저에 건 주인 창구(`GameReloadClient` · `KitReloadClient`)와 배치 직전 콜백이 부른다.
    // ======================================================================

    bool DynamicGameModuleManager::onBeforeCommitBatch( const vector<string>& listModuleName )
    {
        for ( const string& name : listModuleName )
        {
            const bool bGameScope = name == sw::config::kTargetGameModule || VectorUtil::contains( _listGameScopeModule, name );
            if ( bGameScope == false )
                continue;
            if ( suspendGameForReload() == false )
            {
                SW_LOG_ERROR_ID( "DynamicGameModuleManager.GameCouldNotSerialize", "The game could not serialize its state for the reload — keeping the old game modules running" );
                return false;
            }
            return true;
        }
        return true;
    }

    bool DynamicGameModuleManager::isGameLibraryUsable( DynamicLibraryView library ) const
    {
        return ModuleInstanceUtil::isLibraryUsable<GameAPI, PFN_ExportGameAPI>( library, getModuleSymbols() );
    }

    void DynamicGameModuleManager::onAfterKitReload()
    {
        if ( engine::isEveryEngineSubsystemBound() == false )
            return;
        vector<Scene*> listScene;
        engine::getSubsystem<SceneSubsystem>().collectAllScenes( listScene );
        for ( Scene* const pScene : listScene )
        {
            if ( pScene->getObjectManager() != nullptr )
                pScene->getObjectManager()->markTickStagesDirty(); // 기본값은 다시 저장하지 않는다(ModuleTypeRegistry 의 같은 위치 참고).
        }
    }

    void DynamicGameModuleManager::KitReloadClient::onReloadFault( uint32 faultCode )
    {
        // 키트에는 호스트가 받은 인스턴스 · API 표가 없어 버릴 것이 없다. 게임은 배치 앞에서 이미 내렸다(`onBeforeCommitBatch`).
        SW_LOG_ERROR_ID( "DynamicGameModuleManager.KitModuleFaultedAfter", "Kit module faulted after the reload (code 0x%#) — restart the process",
                         Fmt( faultCode, Format( 8, Format::Padding::Zero ).hex() ) );
    }
} // namespace sw
