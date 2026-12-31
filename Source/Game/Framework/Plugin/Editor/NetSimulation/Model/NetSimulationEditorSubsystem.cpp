#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Container/array.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Network/Session/Interface/NetSimulationGameRegistry.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 월드 뷰포트의 조명 환경을 프레임마다 하나씩 놓는 차례입니다(오브젝트를 놓는 `EditorPreviewEnvironment` 의 칸 전부). */
        constexpr array<bool EditorPreviewEnvironment::*, 3> kArrEnvironmentPart( &EditorPreviewEnvironment::_bDirectionalLight, &EditorPreviewEnvironment::_bFloor, &EditorPreviewEnvironment::_bSky ); // 중괄호는 상수식이 아닌 초기화 목록 생성자를 고른다

        /** @brief 이번 프레임에 탭이 요청한 만큼 서버 · 클라이언트 월드를 진행합니다. */
        void runNetSimulationStep( const EditorPlaySessionWriteKey& /*key*/ )
        {
            NetSimulationEditorSubsystem* const pSession = editor::EditorSubsystem::findSubsystem<NetSimulationEditorSubsystem>();
            if ( pSession != nullptr )
                (void)pSession->updateRequested(); // 진행한 스텝 수는 쓰지 않는다
        }
    } // namespace

    NetSimulationEditorSubsystem::NetSimulationEditorSubsystem()
        : _pSceneSource{}
        , _pGame{}
        , _framing{}
        , _pHarness{}
        , _listView{}
        , _stepTimer{}
        , _requestedTime{}
        , _conditions{}
        , _bViewAttached{ SW_FALSE }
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
        _requestedTime = GameSeconds{};
        _bViewAttached = SW_FALSE;
    }

    void NetSimulationEditorSubsystem::requestUpdate( GameSeconds frameTime )
    {
        _bViewAttached = SW_FALSE;
        if ( _pHarness != nullptr )
            _requestedTime += frameTime;
    }

    uint32 NetSimulationEditorSubsystem::updateRequested()
    {
        if ( _pHarness == nullptr )
            return 0;
        const uint32 stepCount = static_cast<uint32>( _stepTimer.consumeScaled( _requestedTime, 1.0f, kMaxStepsPerFrame ).getCount() ); // 요청이 없으면 0 이라 쌓이지 않는다
        _requestedTime         = GameSeconds{};
        _pHarness->stepTicks( stepCount );
        return stepCount;
    }

    bool NetSimulationEditorSubsystem::setInputFocus( int32 worldIndex )
    {
        return _pHarness != nullptr && _pHarness->setInputFocus( worldIndex );
    }

    int32 NetSimulationEditorSubsystem::getInputFocus() const
    {
        return _pHarness != nullptr ? _pHarness->getInputFocus() : constant::InvalidIndex::kInt32;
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
        WorldView* pView = VectorUtil::findBy<&WorldView::_worldIndex>( _listView, worldIndex );
        if ( pView != nullptr )
        {
            spawnNextEnvironmentPart( *pView );
            return pView->_pViewport.get();
        }
        NetSimulationWorld* pWorld = _pHarness->findWorld( worldIndex );
        if ( pWorld == nullptr || _bViewAttached == SW_TRUE )
            return nullptr;
        _bViewAttached                              = SW_TRUE; // 실패한 시도도 이 프레임의 몫을 쓴다
        unique_ptr<EditorPreviewViewport> pViewport = make_unique<EditorPreviewViewport>();
        const optional<SceneKey>          sceneKey  = _pSceneSource->findSceneKey( worldIndex );
        if ( sceneKey.has_value() == false || pViewport->attachScene( pWorld->getScene(), *sceneKey ) == false )
        {
            SW_LOG_ERROR_ID( "NetSimulationEditorSubsystem.ProcessPlayWorldNo", "In-process play: world %# has no preview scene key", worldIndex );
            return nullptr;
        }
        // 월드 내용을 아는 게임이 카메라와 바닥을 알리면 그대로 잡고, 조명 환경은 다음 프레임부터 부분마다 더한다(`spawnNextEnvironmentPart`).
        if ( _framing.has_value() )
            pViewport->setOrbit( _framing->_target, _framing->_distance, _framing->_yaw, _framing->_pitch );
        _listView.push_back( WorldView{ worldIndex, _framing.has_value() ? 0u : static_cast<uint32>( kArrEnvironmentPart.size() ), std::move( pViewport ) } );
        return _listView.back()._pViewport.get();
    }

    int32 NetSimulationEditorSubsystem::getViewportCount() const
    {
        int32 count = 0;
        for ( const WorldView& view : _listView )
        {
            count += view._environmentPartCount == kArrEnvironmentPart.size() ? 1 : 0;
        }
        return count;
    }

    void NetSimulationEditorSubsystem::spawnNextEnvironmentPart( WorldView& view )
    {
        if ( _bViewAttached == SW_TRUE || _framing.has_value() == false )
            return;
        EditorPreviewEnvironment requested;
        requested._bFloor                    = _framing->_floorSize > 0.0f;
        requested._floorSize                 = _framing->_floorSize;
        EditorPreviewEnvironment environment = requested;
        for ( bool EditorPreviewEnvironment::* const pPart : kArrEnvironmentPart )
        {
            environment.*pPart = false;
        }
        while ( view._environmentPartCount < kArrEnvironmentPart.size() )
        {
            bool EditorPreviewEnvironment::* const pPart = kArrEnvironmentPart[view._environmentPartCount];
            ++view._environmentPartCount;
            if ( requested.*pPart == false )
                continue;
            _bViewAttached     = SW_TRUE;
            environment.*pPart = true;
            (void)view._pViewport->spawnEnvironment( environment ); // 실패 오류는 spawnEnvironment 가 남겼다. 같은 부분을 프레임마다 다시 시도하지 않는다
            return;
        }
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

    SW_EDITOR_SUBSYSTEM( NetSimulationEditorSubsystem );
    // 씬 편집 명령 다음 — 월드가 이 프레임의 패킷에 실리기 전에 진행한다.
    SW_EDITOR_REGISTER( EditorGameStepRegistration, NetSimulationEditorSubsystem, { "netSimulation", EditorGameStepOrder::kSceneCommands + 25 }, &runNetSimulationStep );
} // namespace sw::editor
