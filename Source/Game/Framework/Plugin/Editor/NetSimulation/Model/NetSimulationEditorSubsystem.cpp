#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"

#include "Editor/Base/Workspace/HotReload/EditorExtensionHostSubsystem.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw::editor
{
    NetSimulationEditorSubsystem::NetSimulationEditorSubsystem()
        : _pSceneSource{}
        , _pGame{}
        , _framing{}
        , _pHarness{}
        , _listView{}
        , _stepTimer{}
        , _conditions{}
    {
    }

    NetSimulationEditorSubsystem::~NetSimulationEditorSubsystem()
    {
        stop();
    }

    expected<void> NetSimulationEditorSubsystem::start( const Desc& settings )
    {
        stop();
        const NetSimulationGameEntry* pEntry = NetSimulationGameRegistry::find( settings._gameName );
        if ( pEntry == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no in-process game has this name (NetSimulationGameRegistry)", settings._gameName } );
        if ( settings._clientCount < 1 || settings._clientCount > kMaxClients )
        {
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "%# (1 to %#)", settings._clientCount, kMaxClients );
            return unexpected( Error{ Error::Type::InvalidArgument, "the client count is out of range", detailBuilder.view() } );
        }
        SceneSubsystem* pSceneManager = GameInstanceSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return unexpected( Error{ Error::Type::NotFound, "no scene manager" } );

        _pSceneSource = make_unique<PreviewSceneSource>( *pSceneManager );
        _pGame        = pEntry->_pfnCreate();
        _framing      = pEntry->_framing;
        if ( _pGame == nullptr )
        {
            stop();
            return unexpected( Error{ Error::Type::ExternalFailure, "the game created nothing", settings._gameName } );
        }
        _conditions              = settings._conditions;
        NetSimulationDesc config = settings._harness;
        config._pSceneSource     = _pSceneSource.get();
        _pHarness                = make_unique<NetSimulationHarness>();
        if ( _pHarness->initialize( pSceneManager->getSceneEngineSubsystems(), config, _pGame.get() ) == false )
        {
            stop();
            return unexpected( Error{ Error::Type::ExternalFailure, "the harness did not start (see the log)" } );
        }
        for ( int32 index = 0; index < settings._clientCount; ++index )
        {
            const expected<int32> client = _pHarness->addClient( settings._conditions );
            if ( client.has_value() == false )
            {
                StringBuilder<constant::buffer::kMax256> detailBuilder;
                detailBuilder.appendFormat( "client %#: %#", index + 1, client.error() );
                stop();
                return unexpected( Error{ Error::Type::ExternalFailure, "a client did not start", detailBuilder.view() } );
            }
        }
        // 한 프레임에 `kMaxStepsPerFrame` 을 넘겨 밀린 시간은 버린다(중단점 뒤 몰아 돌지 않게). 상한에 딱 닿은 프레임의 나머지는 남도록 한 스텝 더 받는다.
        const float32 step = _pHarness->getTickInterval().toSecondsFloat32();
        _stepTimer.configure( step, step * static_cast<float32>( kMaxStepsPerFrame + 1 ) );
        (void)_pHarness->setInputFocus( 1 ); // 첫 클라이언트가 입력을 받으며 시작한다(창의 시작 단추와 `netsim.start` 가 같다). 클라이언트가 하나 이상이라 월드 1 이 있다
        SW_LOG_INFO_ID( "NetSimulation.PlayStarted", "In-process play started: %# with %# client(s)", settings._gameName, settings._clientCount );
        return {};
    }

    expected<int32> NetSimulationEditorSubsystem::addClient()
    {
        if ( _pHarness == nullptr )
            return unexpected( Error{ Error::Type::Unsupported, "no in-process play session is running" } );
        if ( _pHarness->getClientCount() >= kMaxClients )
        {
            StringBuilder<constant::buffer::kMax128> detailBuilder;
            detailBuilder.appendFormat( "%# clients", kMaxClients );
            return unexpected( Error{ Error::Type::InvalidArgument, "the session already has the most clients", detailBuilder.view() } );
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
        _stepTimer.reset();
    }

    uint32 NetSimulationEditorSubsystem::update( float64 frameSeconds )
    {
        if ( _pHarness == nullptr )
            return 0;
        const GameSeconds frameTime{ static_cast<float32>( frameSeconds ) };
        const uint32      stepCount = static_cast<uint32>( _stepTimer.consumeScaled( frameTime, 1.0f, kMaxStepsPerFrame ).getCount() );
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

    NetSimulationEditorSubsystem::PreviewSceneSource::PreviewSceneSource( SceneSubsystem& sceneManager )
        : _pSceneManager{ &sceneManager }
        , _listBorrowed{}
    {
    }

    NetSimulationEditorSubsystem::PreviewSceneSource::~PreviewSceneSource()
    {
        // 하니스가 먼저 내려가 모두 돌려받았어야 한다. 남았으면 씬 매니저에서 내린다(씬이 남아 렌더되지 않게).
        SW_ASSERT( _listBorrowed.empty() && "PreviewSceneSource destroyed before the harness returned its scenes" );
        for ( const BorrowedScene& borrowed : _listBorrowed )
        {
            (void)_pSceneManager->destroyPreviewScene( borrowed._pScene );
        }
    }

    Scene* NetSimulationEditorSubsystem::PreviewSceneSource::acquireScene( NetPeerRole role, int32 worldIndex )
    {
        ScenePreviewPolicy policy{};
        policy._tick     = ScenePreviewTick::External; // 하니스가 고정 스텝으로 매니저를 직접 틱한다 — 씬 매니저가 한 번 더 틱하면 두 배로 간다
        policy._bPhysics = true;
        policy._bAudio   = false;
        policy._bPlay    = false; // 하니스가 세션을 만든 뒤 `beginPlay` 를 부른다
        fixed_string<constant::buffer::kMax32> name;
        formatstring( name, "%#%#", role == NetPeerRole::Server ? "NetSimulationServer" : "NetSimulationClient", worldIndex );
        Scene* pScene = _pSceneManager->createPreviewScene( name.view(), policy );
        if ( pScene == nullptr )
            return nullptr;
        _listBorrowed.push_back( BorrowedScene{ pScene, worldIndex, _pSceneManager->getPreviewSceneKey( pScene ).value() } ); // 방금 만든 미리보기 씬이라 키가 있다
        return pScene;
    }

    void NetSimulationEditorSubsystem::PreviewSceneSource::releaseScene( Scene& scene )
    {
        const optional<size_t> index = VectorUtil::findIndexBy<&BorrowedScene::_pScene>( _listBorrowed, &scene );
        if ( index.has_value() == false )
        {
            SW_ASSERT( false && "PreviewSceneSource::releaseScene got a scene it did not lend" );
            return;
        }
        (void)_pSceneManager->destroyPreviewScene( &scene );
        VectorUtil::removeAt( _listBorrowed, *index );
    }

    optional<SceneKey> NetSimulationEditorSubsystem::PreviewSceneSource::findSceneKey( int32 worldIndex ) const
    {
        const BorrowedScene* pBorrowed = VectorUtil::findBy<&BorrowedScene::_worldIndex>( _listBorrowed, worldIndex );
        if ( pBorrowed == nullptr )
            return nullopt;
        return pBorrowed->_sceneKey;
    }

    SW_EDITOR_SUBSYSTEM( NetSimulationEditorSubsystem, 9420 );
} // namespace sw::editor
