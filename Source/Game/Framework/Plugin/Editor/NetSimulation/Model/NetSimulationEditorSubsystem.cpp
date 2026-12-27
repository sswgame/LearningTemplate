#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Game/Network/NetSimulation/NetSimulationGameRegistry.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewViewport.h"
#include "Editor/Common/Workspace/HotReload/EditorExtensionHostSubsystem.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw::editor
{
    NetSimulationStepPacer::NetSimulationStepPacer()
        : _accumulatedSeconds{ 0.0 }
    {
    }

    uint32 NetSimulationStepPacer::consume( float64 frameSeconds, Duration tickInterval, uint32 maxSteps )
    {
        const float64 intervalSeconds = tickInterval.toSeconds(); // 프레임 시간이 float 초 누적이라 그 단위로 견준다
        // NaN 이 한 번 들어가면 모은 시간이 영원히 NaN 이라 재생이 말없이 멈췄다. 음수는 뒤로 가는 시간이다.
        const bool bFrameTimeUsable = frameSeconds > 0.0;
        if ( bFrameTimeUsable == false )
            return 0;
        _accumulatedSeconds += frameSeconds;
        uint32 stepCount = 0;
        while ( _accumulatedSeconds >= intervalSeconds && stepCount < maxSteps )
        {
            _accumulatedSeconds -= intervalSeconds;
            ++stepCount;
        }
        // 상한을 넘겨 밀린 것만 버린다. 예전에는 상한에 딱 닿기만 해도 남은 몫을 버려 그만큼 재생이 느려졌다.
        if ( _accumulatedSeconds >= intervalSeconds )
            _accumulatedSeconds = 0.0;
        return stepCount;
    }

    NetSimulationEditorSubsystem::NetSimulationEditorSubsystem()
        : _pSceneSource{}
        , _pGame{}
        , _framing{}
        , _pHarness{}
        , _listView{}
        , _stepPacer{}
        , _conditions{}
    {
    }

    NetSimulationEditorSubsystem::~NetSimulationEditorSubsystem()
    {
        stop();
    }

    expected<void> NetSimulationEditorSubsystem::start( const EditorNetSimulationDesc& settings )
    {
        stop();
        const NetSimulationGameEntry* pEntry = NetSimulationGameRegistry::find( settings._gameName );
        if ( pEntry == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no in-process game has this name (NetSimulationGameRegistry)", settings._gameName } );
        if ( settings._clientCount < 1 || settings._clientCount > kMaxClients )
        {
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "%# (1 to %#)", settings._clientCount, kMaxClients );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the client count is out of range", detailBuilder.view() } );
        }
        SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "no scene manager" } );

        _pSceneSource = make_unique<NetSimulationPreviewSceneSource>( *pSceneManager );
        _pGame        = pEntry->_pfnCreate();
        _framing      = pEntry->_framing;
        if ( _pGame == nullptr )
        {
            stop();
            return unexpected( Error{ ErrorKind::ExternalFailure, "the game created nothing", settings._gameName } );
        }
        _conditions              = settings._conditions;
        NetSimulationDesc config = settings._harness;
        config._pSceneSource     = _pSceneSource.get();
        _pHarness                = make_unique<NetSimulationHarness>();
        if ( _pHarness->initialize( pSceneManager->getSceneEngineSubsystems(), config, _pGame.get() ) == false )
        {
            stop();
            return unexpected( Error{ ErrorKind::ExternalFailure, "the harness did not start (see the log)" } );
        }
        for ( int32 index = 0; index < settings._clientCount; ++index )
        {
            const expected<int32> client = _pHarness->addClient( settings._conditions );
            if ( client.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax256> detailBuilder;
                detailBuilder.appendFormat( "client %#: %#", index + 1, client.error() );
                stop();
                return unexpected( Error{ ErrorKind::ExternalFailure, "a client did not start", detailBuilder.view() } );
            }
        }
        (void)_pHarness->setInputFocus( 1 ); // 첫 클라이언트가 입력을 받으며 시작한다(창의 시작 단추와 `netsim.start` 가 같다). 클라이언트가 하나 이상이라 월드 1 이 있다
        SW_LOG_INFO_ID( "NetSimulation.PlayStarted", "In-process play started: %# with %# client(s)", settings._gameName, settings._clientCount );
        return {};
    }

    expected<int32> NetSimulationEditorSubsystem::addClient()
    {
        if ( _pHarness == nullptr )
            return unexpected( Error{ ErrorKind::Unsupported, "no in-process play session is running" } );
        if ( _pHarness->getClientCount() >= kMaxClients )
        {
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "%# clients", kMaxClients );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the session already has the most clients", detailBuilder.view() } );
        }
        const expected<int32> client = _pHarness->addClient( _conditions );
        if ( client.has_value() )
            SW_LOG_INFO_ID( "NetSimulation.LateClientJoined", "In-process play: client world %# joined late", *client );
        return client;
    }

    void NetSimulationEditorSubsystem::stop()
    {
        // 뷰포트(렌더 타깃)를 먼저 놓고, 하니스가 씬을 공급자에 돌려준 뒤 공급자를 내린다.
        _listView.clear();
        if ( _pHarness != nullptr )
            _pHarness->shutdown();
        _pHarness.reset();
        _pGame.reset();
        _framing.reset();
        _pSceneSource.reset();
        _stepPacer.reset();
    }

    uint32 NetSimulationEditorSubsystem::update( float64 frameSeconds )
    {
        if ( _pHarness == nullptr )
            return 0;
        const uint32 stepCount = _stepPacer.consume( frameSeconds, _pHarness->getTickInterval(), kMaxStepsPerFrame );
        _pHarness->stepTicks( stepCount );
        return stepCount;
    }

    bool NetSimulationEditorSubsystem::setInputFocus( int32 worldIndex )
    {
        return _pHarness != nullptr && _pHarness->setInputFocus( worldIndex );
    }

    int32 NetSimulationEditorSubsystem::getInputFocus() const
    {
        return _pHarness != nullptr ? _pHarness->getInputFocus() : constant::invalid_index::kInt32;
    }

    void NetSimulationEditorSubsystem::collectWorldIndices( vector<int32>& outListWorldIndex ) const
    {
        outListWorldIndex.clear();
        if ( _pHarness == nullptr )
            return;
        _pHarness->collectWorldIndices( outListWorldIndex );
    }

    EditorPreviewViewport* NetSimulationEditorSubsystem::findViewport( int32 worldIndex )
    {
        if ( _pHarness == nullptr || _pSceneSource == nullptr )
            return nullptr;
        const WorldView* pView = VectorUtil::findBy<&WorldView::_worldIndex>( _listView, worldIndex );
        if ( pView != nullptr )
            return pView->_pViewport.get();
        NetSimulationWorld* pWorld = _pHarness->findWorld( worldIndex );
        if ( pWorld == nullptr )
            return nullptr;
        unique_ptr<EditorPreviewViewport> pViewport = make_unique<EditorPreviewViewport>();
        const optional<SceneKey>          sceneKey  = _pSceneSource->findSceneKey( worldIndex );
        if ( sceneKey.has_value() == false || pViewport->attachScene( pWorld->getScene(), *sceneKey ) == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationEditorSubsystem.ProcessPlayWorldNo", "In-process play: world %# has no preview scene key", worldIndex );
            return nullptr;
        }
        // 월드 내용을 아는 게임이 카메라와 바닥을 알리면 그대로 잡고, 조명 환경(방향광 · 하늘 · 바닥)은 그 월드 씬에 더한다.
        if ( _framing.has_value() )
        {
            const NetSimulationPreviewFraming& framing = *_framing;
            pViewport->setOrbit( framing._target, framing._distance, framing._yaw, framing._pitch );
            EditorPreviewEnvironment environment;
            environment._bFloor    = framing._floorSize > 0.0f;
            environment._floorSize = framing._floorSize;
            if ( pViewport->spawnEnvironment( environment ) == false ) // 붙인 월드 씬에 더한다(실패 오류는 spawnEnvironment 가 남겼다)
                return nullptr;
        }
        _listView.push_back( WorldView{ worldIndex, std::move( pViewport ) } );
        return _listView.back()._pViewport.get();
    }

    SW_EDITOR_SUBSYSTEM( NetSimulationEditorSubsystem, 9420 );
} // namespace sw::editor
