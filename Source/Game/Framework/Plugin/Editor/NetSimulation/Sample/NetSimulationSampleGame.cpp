#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Sample/NetSimulationSampleGame.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchValue.h"
#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"

#include "Engine/Network/Session/NetMessageBodyCodec.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 이동 입력(클라이언트 → 서버) 본문입니다. 순서가 뒤바뀐 낡은 입력은 서버가 버린다. */
    REFLECT()
    struct NetSimulationSampleInputBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _clientTick{ 0 };
        PROPERTY( Min = NetSimulationSampleLimit::kAxisMin, Max = NetSimulationSampleLimit::kAxisMax )
        int32 _moveX{ 0 };
        PROPERTY( Min = NetSimulationSampleLimit::kAxisMin, Max = NetSimulationSampleLimit::kAxisMax )
        int32 _moveY{ 0 };
    };

    /** @brief 아바타 하나의 위치입니다(서버 상태 본문의 원소). */
    REFLECT()
    struct NetSimulationSampleAvatarState
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _netObjectID{ 0 };
        PROPERTY( Min = -100000, Max = 100000 )
        float32 _x{ 0.0f }; ///< 허용 범위 검사(유한하지 않은 값도 거절한다)
        PROPERTY( Min = -100000, Max = 100000 )
        float32 _z{ 0.0f };
    };

    /** @brief 아바타 목록(서버 → 클라이언트) 본문입니다. 낡은 것은 클라이언트가 버린다. */
    REFLECT()
    struct NetSimulationSampleStateBody
    {
        REFLECT_BODY();
        PROPERTY()
        uint32 _serverTick{ 0 };
        PROPERTY( MaxCount = NetSimulationSampleLimit::kMaxAvatarCount )
        vector<NetSimulationSampleAvatarState> _listAvatar{};
    };

    namespace
    {
        /** @brief 샘플 선 형식의 상한입니다. */
        struct NetSimulationSampleLimit
        {
            static constexpr int32 kMaxAvatarCount = 64; ///< 상태 메시지 하나의 아바타 수 상한(연결 하나에 아바타 하나)
            static constexpr int32 kAxisMin        = -1; ///< 이동 입력 한 축의 정수 범위 아래 끝(본문 `PROPERTY( Min )` 이 이 값을 쓴다)
            static constexpr int32 kAxisMax        = 1;  ///< 이동 입력 한 축의 정수 범위 위 끝
        };

        struct NetSimulationSampleGameInternal
        {
            static constexpr float32 kSlotSpacing    = 2.0f; ///< 시작 위치 사이의 간격(미터)
            static constexpr float32 kAvatarHalfSize = 0.5f; ///< 아바타 상자 한 변의 절반 — 아레나 벽에 닿는 거리를 정한다
            static constexpr int32   kPaletteCount   = 4;
            static constexpr float32 kFloorMargin    = 2.0f;                     ///< 뷰포트가 깔아 주는 바닥이 아레나 벽 밖으로 더 나가는 폭(미터)
            static constexpr float32 kSmoothing      = 0.5f;                     ///< 클라이언트가 받은 위치로 틱마다 다가가는 비율
            static constexpr float32 kSnapDistance   = MathUtil::kCoarseEpsilon; ///< 이 거리 안이면 받은 위치로 붙는다(멈춘 뒤 서버와 같은 값이 되게)

            using MessageTable = NetMessageTable<NetMessageRange::kGame,
                                                 // 클라이언트 → 서버: 이동 입력
                                                 NetLimitedMessageDesc<NetMessageBodyDesc<struct NetSimulationSampleInputMessage, 0, NetMessageDirection::ToServer, NetChannelType::Unreliable, NetSimulationSampleInputBody>, NetRequestLimit::kPerTick>,
                                                 // 서버 → 클라이언트: 아바타 목록
                                                 NetMessageBodyDesc<struct NetSimulationSampleStateMessage, 1, NetMessageDirection::ToClient, NetChannelType::Unreliable, NetSimulationSampleStateBody>>;

            /** @brief 아바타 외곽선 색입니다. 복제 객체 id 로 고른다. */
            static float3 pickColor( uint32 netObjectID )
            {
                static const float3 kArrColor[kPaletteCount] = {
                    float3{ 1.0f, 0.35f, 0.25f},
                    float3{ 0.3f,  0.7f,  1.0f},
                    float3{0.45f,  0.9f,  0.4f},
                    float3{ 1.0f, 0.85f,  0.2f},
                };
                return kArrColor[( netObjectID + kPaletteCount - 1 ) % kPaletteCount];
            }

            /** @brief 아바타 오브젝트 이름(`Avatar<id>`)입니다. */
            static hashed_string makeAvatarName( uint32 netObjectID )
            {
                fixed_string<constant::buffer::kMax32> name;
                formatstring( name, "Avatar%#", netObjectID );
                return hashed_string( name.view() );
            }

            /** @brief 키보드 이동 액션의 이름입니다(`NetSimulationSampleGame::readKeyboardMove` 가 입력 맵에 묶는다). */
            static const hashed_string& getMoveAction() { return Names::get()._moveAction; }

            /** @brief 키보드 이동 바인딩이 드는 레이어입니다. 게임 맵 파일의 게임플레이 레이어와 같이 켜지고 꺼진다. */
            static const hashed_string& getMoveLayer() { return Names::get()._moveLayer; }

            /** @brief 이름을 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
            struct Names
            {
                hashed_string _moveAction{ "NetSimulationSample.Move" };
                hashed_string _moveLayer{ "Gameplay" };

                static const Names& get()
                {
                    static const Names s_names{};
                    return s_names;
                }
            };

            /** @brief 이동 입력을 정수 축으로 양자화합니다. */
            static int32 quantizeAxis( float32 value ) { return MathUtil::clamp( MathUtil::roundToInt<int32>( value ), NetSimulationSampleLimit::kAxisMin, NetSimulationSampleLimit::kAxisMax ); }

            /** @brief 아바타 오브젝트를 만들거나 찾아 위치를 놓습니다. */
            static void placeAvatar( GameObjectManager& manager, uint32 netObjectID, float32 x, float32 z )
            {
                const hashed_string name    = makeAvatarName( netObjectID );
                GameObject*         pObject = manager.findGameObjectByName( name );
                if ( pObject == nullptr )
                {
                    pObject              = manager.createGameObject( name );
                    MeshComponent* pMesh = pObject != nullptr ? pObject->addComponent<MeshComponent>() : nullptr;
                    if ( pMesh == nullptr )
                    {
                        SW_LOG_ERROR_ID( "NetSimulationSampleGame.AvatarCouldNotGet", "Avatar %# could not get a mesh", netObjectID );
                        return;
                    }
                    pMesh->setMeshID( MeshAssetFormat::kBuiltinCube );
                    pMesh->setHighlight( InstanceHighlightStyle::Outline, pickColor( netObjectID ) );
                }
                SceneComponent* pScene = pObject->getPrimarySceneComponent();
                if ( pScene != nullptr )
                    pScene->setLocalPosition( float3{ x, 0.0f, z } );
            }

            static void removeAvatar( GameObjectManager& manager, uint32 netObjectID )
            {
                GameObject* pObject = manager.findGameObjectByName( makeAvatarName( netObjectID ) );
                if ( pObject != nullptr )
                    manager.destroyGameObject( pObject );
            }

            /** @brief `NetSimulationGameRegistry` 에 등록할 생성 함수입니다(기본 조정 값 · 키보드 입력). */
            static unique_ptr<INetSimulationGame> create()
            {
                return make_unique<NetSimulationSampleGame>();
            }

            /** @brief 입력 초점이 있는 월드에서만 입력 맵 액션 `NetSimulationSample.Move` 를 읽습니다(WASD · 화살표를 처음 읽을 때 묶는다). 초점이 없거나 입력 매니저가 없으면 0 입니다. */
            static float2 readKeyboardMove( const NetSimulationWorld& world )
            {
                InputSubsystem* pInput = world.hasInputFocus() ? GameInstanceSubsystem::findSubsystem<InputSubsystem>() : nullptr;
                if ( pInput == nullptr )
                    return float2{ 0.0f, 0.0f };
                // 장치를 직접 묻지 않고 입력 맵 액션으로 읽는다 — 처음 읽을 때 WASD · 화살표를 한 액션에 묶는다(이미 있으면 그대로).
                InputMap&            inputMap = pInput->getInputMap();
                const hashed_string& action   = NetSimulationSampleGameInternal::getMoveAction();
                if ( inputMap.getActionHandle( action ).isValid() == false )
                {
                    const hashed_string& layer = NetSimulationSampleGameInternal::getMoveLayer();
                    inputMap.bindVector2D( action, Key::W, Key::S, Key::A, Key::D, 0.0f, layer );
                    inputMap.bindVector2D( action, Key::Up, Key::Down, Key::Left, Key::Right, 0.0f, layer );
                }
                return inputMap.getVector2D( action );
            }
        };

        /**
         * @brief 서버 월드의 세션입니다 — 연결마다 아바타를 만들고, 받은 이동 입력으로 움직여 모든 클라이언트에 보냅니다.
         * @details 메시지 처리(`INetMessageHandler`)는 상속하지 않는다. 라우터는 처리기 포인터 하나만 빌리므로 세션이 가진 어댑터 멤버를 건다.
         */
        class NetSimulationSampleServerSession final : public INetSimulationSession
        {
        public:
            NetSimulationSampleServerSession( NetSimulationWorld& world, const NetSimulationSampleGame::Settings& settings )
                : _settings{ settings }
                , _listAvatar{}
                , _listPendingMove{}
                , _listConnectionScratch{}
                , _stateBody{}
                , _stateWriter{}
                , _messageHandler{ *this }
                , _routerSubscription{}
            {
                _routerSubscription = world.getRouter().registerHandler( &_messageHandler );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "NetSimulationSampleGame.NetSimulationSampleGameServerCouldNot", "NetSimulationSampleGame: the server could not claim its message types - no input arrives" );
            }

            NetHandleResult receive( NetMessageKey<NetSimulationSampleInputMessage>, const NetMessageContext& context, const NetSimulationSampleInputBody& body )
            {
                const uint32 clientTick = body._clientTick;
                const int32  x          = body._moveX;
                const int32  y          = body._moveY;
                PendingMove& pending    = getOrCreatePendingMove( context._connectionID );
                // 비신뢰 채널이라 순서가 뒤바뀔 수 있다 — 더 낡은 틱의 입력은 버린다.
                if ( pending._bHasInput && clientTick <= pending._clientTick )
                    return NetHandleResult::Handled;
                pending._bHasInput  = true;
                pending._clientTick = clientTick;
                pending._move       = float2{ static_cast<float32>( x ), static_cast<float32>( y ) };
                return NetHandleResult::Handled;
            }

            /** @brief 같은 슬롯에 새 연결이 오면 앞 연결의 입력을 물려받지 않는다. */
            void onConnectionOpened( int32 connectionID ) { removePendingMove( connectionID ); }
            void onConnectionClosed( int32 connectionID, NetDisconnectReason /*reason*/ )
            {
                // 이유와 상관없이 그 연결의 입력은 버린다
                removePendingMove( connectionID );
            }

            void onTickBegin( NetSimulationWorld& world, float32 deltaTime ) override
            {
                syncAvatars( world );
                const float32 limit = _settings._arenaHalfSize - NetSimulationSampleGameInternal::kAvatarHalfSize;
                for ( Avatar& avatar : _listAvatar )
                {
                    const PendingMove* pPending = findPendingMove( avatar._connectionID );
                    const float2       move     = pPending != nullptr ? pPending->_move : float2{ 0.0f, 0.0f }; // 입력이 한 번도 오지 않은 연결은 서 있다
                    const float32      nextX    = MathUtil::clamp( avatar._x + move._x * _settings._avatarSpeed * deltaTime, -limit, limit );
                    const float32      nextZ    = MathUtil::clamp( avatar._z + move._y * _settings._avatarSpeed * deltaTime, -limit, limit );
                    // 서 있는 아바타는 이름 짓기 · 오브젝트 찾기 · 위치 쓰기를 틱마다 되풀이하지 않는다. 처음 한 번과 움직인 틱에만 놓는다.
                    const bool bNeedsPlace = avatar._bPlaced == false || nextX != avatar._x || nextZ != avatar._z;
                    avatar._x              = nextX;
                    avatar._z              = nextZ;
                    if ( bNeedsPlace )
                    {
                        NetSimulationSampleGameInternal::placeAvatar( world.getObjectManager(), avatar._netObjectID, avatar._x, avatar._z );
                        avatar._bPlaced = true;
                    }
                }
            }

            void onTickEnd( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                // 이동은 onTickBegin 에서 끝났다
                NetSimulationSampleStateBody& body = _stateBody; // 틱마다 새 벡터를 짓지 않고 저장 공간을 다시 쓴다
                body._serverTick                   = world.getLocalTick();
                body._listAvatar.clear();
                for ( const Avatar& avatar : _listAvatar )
                {
                    NetSimulationSampleAvatarState state;
                    state._netObjectID = avatar._netObjectID;
                    state._x           = avatar._x;
                    state._z           = avatar._z;
                    body._listAvatar.push_back( state );
                }
                if ( _stateWriter.writeMessage<NetSimulationSampleGameInternal::MessageTable, NetSimulationSampleStateMessage>( body ) )
                    (void)_stateWriter.send( world.getPeers(), NetSendTarget::all() ); // 보낸 수는 쓰지 않는다 — 못 보낸 틱은 다음 틱이 덮는다
            }

            /**
             * @brief `MovingAvatars` 는 마지막 입력이 0 이 아닌 연결 수입니다. 0 이면 서버의 위치가 멈췄다 — 시나리오가 틱 수 대신 이 값으로 멈춤을 기다린다(`editor.net_sim`).
             */
            bool readValue( string_view key, AutomationWatchValue& outValue ) const override
            {
                if ( key != "MovingAvatars" )
                    return false;
                uint32 movingCount = 0;
                for ( const PendingMove& pending : _listPendingMove )
                {
                    const bool bMoving = pending._move._x != 0.0f || pending._move._y != 0.0f;
                    movingCount += bMoving ? 1u : 0u;
                }
                outValue.setNumber( movingCount );
                return true;
            }

        private:
            /** @brief 월드 라우터에 거는 메시지 처리기입니다. 영역 · 마스크 · 디스패치는 표가 맡고, 받은 입력과 연결 사건을 세션으로 넘깁니다(수명은 세션과 같다). */
            class MessageHandler final : public NetTableHandler<MessageHandler, NetSimulationSampleGameInternal::MessageTable, NetMessageDirection::ToServer>
            {
            public:
                explicit MessageHandler( NetSimulationSampleServerSession& owner )
                    : _owner{ owner }
                {
                }

                NetHandleResult receive( NetMessageKey<NetSimulationSampleInputMessage> message, const NetMessageContext& context, const NetSimulationSampleInputBody& body ) { return _owner.receive( message, context, body ); }
                void            onConnectionOpened( int32 connectionID ) override { _owner.onConnectionOpened( connectionID ); }
                void            onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override { _owner.onConnectionClosed( connectionID, reason ); }

            private:
                NetSimulationSampleServerSession& _owner;
            };

            struct Avatar
            {
                int32   _connectionID{ constant::invalid_index::kInt32 };
                uint32  _netObjectID{ 0 };
                float32 _x{ 0.0f };
                float32 _z{ 0.0f };
                bool    _bPlaced{ false }; ///< 씬 오브젝트에 위치를 한 번 놓았으면 true
            };

            /** @brief 연결 하나가 마지막으로 보낸 이동 입력입니다. */
            struct PendingMove
            {
                int32  _connectionID{ constant::invalid_index::kInt32 };
                uint32 _clientTick{ 0 };
                float2 _move{ 0.0f, 0.0f };
                bool   _bHasInput{ false };
            };

            PendingMove* findPendingMove( int32 connectionID )
            {
                return VectorUtil::findBy<&PendingMove::_connectionID>( _listPendingMove, connectionID );
            }

            PendingMove& getOrCreatePendingMove( int32 connectionID )
            {
                PendingMove* pFound = findPendingMove( connectionID );
                if ( pFound != nullptr )
                    return *pFound;
                _listPendingMove.push_back( PendingMove{} );
                _listPendingMove.back()._connectionID = connectionID;
                return _listPendingMove.back();
            }

            void removePendingMove( int32 connectionID )
            {
                (void)VectorUtil::removeIf( _listPendingMove, [connectionID]( const PendingMove& pending )
                { return pending._connectionID == connectionID; } ); // 지운 수는 쓰지 않는다 — 없으면 할 일이 없다
            }

            /** @brief 연결된 클라이언트마다 아바타 하나를 두고, 떠난 연결의 아바타는 지웁니다. */
            void syncAvatars( NetSimulationWorld& world )
            {
                vector<int32>& listConnection = _listConnectionScratch; // 틱마다 부르므로 저장 공간을 다시 쓴다
                world.getPeers().collectConnected( listConnection );
                GameObjectManager& manager = world.getObjectManager();
                VectorUtil::removeIf( _listAvatar, [&manager, &listConnection]( const Avatar& avatar )
                {
                    if ( VectorUtil::contains( listConnection, avatar._connectionID ) )
                        return false;
                    NetSimulationSampleGameInternal::removeAvatar( manager, avatar._netObjectID );
                    return true;
                } );
                for ( const int32 connectionID : listConnection )
                {
                    if ( VectorUtil::containsBy<&Avatar::_connectionID>( _listAvatar, connectionID ) )
                        continue;
                    Avatar avatar;
                    avatar._connectionID = connectionID;
                    avatar._netObjectID  = static_cast<uint32>( connectionID ) + 1u;
                    const int32 slot     = connectionID % NetSimulationSampleGame::kSlotCount;
                    avatar._x            = ( static_cast<float32>( slot ) - 0.5f * static_cast<float32>( NetSimulationSampleGame::kSlotCount - 1 ) ) * NetSimulationSampleGameInternal::kSlotSpacing;
                    _listAvatar.push_back( avatar );
                }
            }

        private:
            NetSimulationSampleGame::Settings _settings;
            vector<Avatar>                    _listAvatar;
            vector<PendingMove>               _listPendingMove;
            vector<int32>                     _listConnectionScratch; ///< `syncAvatars` 가 틱마다 채우는 연결 목록
            NetSimulationSampleStateBody      _stateBody;             ///< `onTickEnd` 가 틱마다 채워 보내는 상태 본문
            NetMessageWriter                  _stateWriter;
            MessageHandler                    _messageHandler;     ///< 라우터에 거는 처리기. 등록(`_routerSubscription`)보다 앞에 두어 등록이 먼저 떨어진다
            Subscription                      _routerSubscription; ///< 월드 라우터에 단 이 세션의 등록. 세션이 사라지면 뗀다
        };

        /** @brief 클라이언트 월드의 세션입니다 — 이동 입력을 보내고 받은 아바타 목록으로 자기 씬의 아바타를 옮깁니다. */
        class NetSimulationSampleClientSession final : public INetSimulationSession
        {
        public:
            NetSimulationSampleClientSession( NetSimulationWorld& world, const NetSimulationSampleGame::Settings& settings )
                : _settings{ settings }
                , _listTarget{}
                , _listShown{}
                , _inputWriter{}
                , _nextInputTick{ 0 }
                , _lastStateTick{ 0 }
                , _bHasState{ SW_FALSE }
                , _messageHandler{ *this }
                , _routerSubscription{}
            {
                _routerSubscription = world.getRouter().registerHandler( &_messageHandler );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "NetSimulationSampleGame.NetSimulationSampleGameClientCouldNot", "NetSimulationSampleGame: the client could not claim its message types - nothing is shown" );
            }

            NetHandleResult receive( NetMessageKey<NetSimulationSampleStateMessage>, const NetMessageContext& /*context*/, const NetSimulationSampleStateBody& body )
            {
                // 서버(연결 0)가 보낸 것뿐이다
                const uint32 serverTick = body._serverTick;
                // 비신뢰 채널이라 순서가 뒤바뀔 수 있다 — 더 낡은 틱의 목록은 버린다.
                if ( _bHasState && serverTick <= _lastStateTick )
                    return NetHandleResult::Handled;
                _bHasState     = SW_TRUE;
                _lastStateTick = serverTick;
                _listTarget    = body._listAvatar;
                return NetHandleResult::Handled;
            }

            void onTickBegin( NetSimulationWorld& world, float32 /*deltaTime*/ ) override
            {
                // 이동은 틱마다 고정 비율로 다가간다
                if ( world.isConnected() )
                    sendMove( world );
                showAvatars( world );
            }

        private:
            /** @brief 월드 라우터에 거는 메시지 처리기입니다. 영역 · 마스크 · 디스패치는 표가 맡고, 받은 상태를 세션으로 넘깁니다(수명은 세션과 같다). */
            class MessageHandler final : public NetTableHandler<MessageHandler, NetSimulationSampleGameInternal::MessageTable, NetMessageDirection::ToClient>
            {
            public:
                explicit MessageHandler( NetSimulationSampleClientSession& owner )
                    : _owner{ owner }
                {
                }

                NetHandleResult receive( NetMessageKey<NetSimulationSampleStateMessage> message, const NetMessageContext& context, const NetSimulationSampleStateBody& body ) { return _owner.receive( message, context, body ); }

            private:
                NetSimulationSampleClientSession& _owner;
            };

            /** @brief 이번 틱의 이동 입력을 서버로 보냅니다. 입력 초점이 없는 월드도 0 이동을 보낸다(서버가 마지막 입력을 계속 쓰지 않게). */
            void sendMove( NetSimulationWorld& world )
            {
                const NetSimulationSampleMoveSource pfnSource = _settings._pfnMoveSource != nullptr ? _settings._pfnMoveSource : &NetSimulationSampleGameInternal::readKeyboardMove;
                const float2                        move      = world.hasInputFocus() ? pfnSource( world ) : float2{ 0.0f, 0.0f };
                NetSimulationSampleInputBody        body;
                body._clientTick = _nextInputTick;
                body._moveX      = NetSimulationSampleGameInternal::quantizeAxis( move._x );
                body._moveY      = NetSimulationSampleGameInternal::quantizeAxis( move._y );
                if ( _inputWriter.writeMessage<NetSimulationSampleGameInternal::MessageTable, NetSimulationSampleInputMessage>( body ) == false )
                    return; // 축은 범위로 잘랐으므로 닿지 않는다
                ++_nextInputTick;
                (void)_inputWriter.send( world.getPeers(), NetSendTarget::peers() ); // 못 보낸 입력은 다음 틱의 입력이 덮는다
            }

            /** @brief 받은 목록의 아바타를 만들고 옮기며, 목록에서 빠진 아바타는 지웁니다. */
            void showAvatars( NetSimulationWorld& world )
            {
                GameObjectManager& manager = world.getObjectManager();
                for ( const NetSimulationSampleAvatarState& target : _listTarget )
                {
                    NetSimulationSampleAvatarState* pShown   = findShown( target._netObjectID );
                    bool                            bChanged = pShown == nullptr; // 처음 보이면 씬에 놓아야 한다
                    if ( pShown == nullptr )
                    {
                        _listShown.push_back( target ); // 처음 보이면 그 위치에 선다
                        pShown = &_listShown.back();
                    }
                    const float32 nextX = approach( pShown->_x, target._x );
                    const float32 nextZ = approach( pShown->_z, target._z );
                    bChanged            = bChanged || nextX != pShown->_x || nextZ != pShown->_z;
                    pShown->_x          = nextX;
                    pShown->_z          = nextZ;
                    if ( bChanged ) // 멈춘 아바타는 이름 짓기 · 오브젝트 찾기 · 위치 쓰기를 틱마다 되풀이하지 않는다
                        NetSimulationSampleGameInternal::placeAvatar( manager, pShown->_netObjectID, pShown->_x, pShown->_z );
                }
                VectorUtil::removeIf( _listShown, [this, &manager]( const NetSimulationSampleAvatarState& shown )
                {
                    if ( VectorUtil::containsBy<&NetSimulationSampleAvatarState::_netObjectID>( _listTarget, shown._netObjectID ) )
                        return false;
                    NetSimulationSampleGameInternal::removeAvatar( manager, shown._netObjectID );
                    return true;
                } );
            }

            NetSimulationSampleAvatarState* findShown( uint32 netObjectID )
            {
                return VectorUtil::findBy<&NetSimulationSampleAvatarState::_netObjectID>( _listShown, netObjectID );
            }

            static float32 approach( float32 current, float32 target )
            {
                const float32 difference = target - current;
                return MathUtil::abs( difference ) < NetSimulationSampleGameInternal::kSnapDistance ? target : current + difference * NetSimulationSampleGameInternal::kSmoothing;
            }

        private:
            NetSimulationSampleGame::Settings      _settings;
            vector<NetSimulationSampleAvatarState> _listTarget; ///< 마지막으로 받은 아바타 목록
            vector<NetSimulationSampleAvatarState> _listShown;  ///< 지금 그리는 위치. 받은 위치로 틱마다 다가간다
            NetMessageWriter                       _inputWriter;
            uint32                                 _nextInputTick;
            uint32                                 _lastStateTick;
            uint8                                  _bHasState : 1;
            MessageHandler                         _messageHandler;     ///< 라우터에 거는 처리기. 등록(`_routerSubscription`)보다 앞에 두어 등록이 먼저 떨어진다
            Subscription                           _routerSubscription; ///< 월드 라우터에 단 이 세션의 등록. 세션이 사라지면 뗀다
        };

        /** @brief 아레나 전체가 보이는 위에서 내려다보는 카메라입니다(등록하는 기본 조정 값의 아레나 크기). */
        const NetSimulationSampleGame::Settings kSampleSettings{};
        const NetSimulationPreviewFraming       kSampleFraming{
            float3{ 0.0f, 0.0f, 0.0f },
            kSampleSettings._arenaHalfSize * 3.0f, 0.0f, 1.0f,
            kSampleSettings._arenaHalfSize * 2.0f + NetSimulationSampleGameInternal::kFloorMargin
        };

        /** @brief 이 확장 모듈이 로드된 동안 본보기 게임을 한 프로세스 재생의 게임 목록에 등록합니다. 실제 게임은 자기 모듈에서 같은 줄로 등록한다. */
        const NetSimulationGameAutoRegister s_netSimulationSampleAutoRegister{ NetSimulationSampleGame::kName, &NetSimulationSampleGameInternal::create, kSampleFraming };
    } // namespace

    NetSimulationSampleGame::NetSimulationSampleGame( const Settings& settings )
        : _settings{ settings }
    {
    }

    unique_ptr<INetSimulationSession> NetSimulationSampleGame::createSession( NetSimulationWorld& world )
    {
        if ( world.isServer() )
            return make_unique<NetSimulationSampleServerSession>( world, _settings );
        return make_unique<NetSimulationSampleClientSession>( world, _settings );
    }

    GameObject* NetSimulationSampleGame::findAvatar( NetSimulationWorld& world, uint32 netObjectID )
    {
        return world.getObjectManager().findGameObjectByName( NetSimulationSampleGameInternal::makeAvatarName( netObjectID ) );
    }
} // namespace sw

#include "NetSimulationSampleGame.cpp.gen.inl"
