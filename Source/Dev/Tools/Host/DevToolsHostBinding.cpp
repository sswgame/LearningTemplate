#include "pch.h"

#include "Dev/Tools/Host/DevToolsHostBinding.h"

#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Dev/Tools/AssetReload/ContentFolderWatcher.h"
#include "Dev/Tools/DevToolsHostSubsystem.h"
#include "Dev/Tools/FileWatch/FileChangeWatcher.h"

#include "Engine/Launch/Engine.h"

// 개발 구성에만 있다(`Dev/Tools/Host/` — 배포는 폴더째 짓지 않는다). 호스트는 개발 계층(`IHostDevLayer`)으로만 닿는다.
namespace sw
{
    void DevToolsHostBinding::addToHostScope( SubsystemCollection& host, Engine& engine, FileChangeWatcher& fileWatch )
    {
        // 개발 도구 — 엔진 기동 확장(델리게이트)으로 걸어, 엔진이 기동 단계 범위를 채울 때 자기 서브시스템을 더한다(엔진은 무엇인지 모른다).
        _pDevTools = &host.emplaceSubsystem<DevToolsHostSubsystem>( fileWatch );
        engine.setStartupExtension( _pDevTools->makeStartupExtension() );
        // 콘텐츠 폴더 감시 — 기능 · 게임의 데이터 다시 읽기가 범위에서 찾는다(배포에는 없다).
        const bool bFolderWatchBound = host.exposeMember<IContentFolderWatch>( *_pDevTools, _pDevTools->getContentFolderWatch() ); // 주인은 `DevToolsHostSubsystem` — 함께 지워진다
        SW_ASSERT( bFolderWatchBound );
        (void)bFolderWatchBound;
        // 파일 감시 창구 — 에디터의 에셋 리로드가 찾아 건다. 주인은 호스트 개발 계층이라 개발 도구보다 오래 산다.
        const bool bFileWatchBound = host.exposeMember<FileChangeWatcher>( *_pDevTools, fileWatch );
        SW_ASSERT( bFileWatchBound );
        (void)bFileWatchBound;
    }

    void DevToolsHostBinding::attachFrameHooks( Engine& engine )
    {
        _frameSubscription = engine.getFrameHooks().add( _pDevTools->makeFrameHooks() );
        _pDevTools->attachDevFeatures();
    }

    void DevToolsHostBinding::startConsole( HostKind hostKind )
    {
        _pDevTools->startConsole( hostKind );
    }

    void DevToolsHostBinding::stopConsole()
    {
        _pDevTools->stopConsole();
    }

    void DevToolsHostBinding::detach()
    {
        if ( _pDevTools != nullptr ) // 호스트 범위를 세우기 전에 기동이 멈춘 길
            _pDevTools->detachDevFeatures();
        _frameSubscription.reset();
    }
} // namespace sw
