#include "pch.h"

#include "Game/Framework/Kits/Feature/Network/NetSimulation/Editor/Sample/NetSimSampleGame.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Automation/Watch/AutomationWatchValue.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Network/NetMessageBodyCodec.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Presentation/InstanceHighlight.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Game/Framework/Kits/Feature/Network/NetSimulation/NetSimGameRegistry.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/Message/INetMessageHandler.h"
#include "Foundation/Network/Message/NetMessageTable.h"
#include "Foundation/Network/Message/NetMessageWriter.h"

namespace sw
{
    namespace
    {
        struct NetSimSampleGameInternal
        {
            static constexpr float32 kSlotSpacing    = 2.0f; ///< 시작 위치 사이의 간격(미터)
            static constexpr float32 kAvatarHalfSize = 0.5f; ///< 아바타 상자 한 변의 절반 — 아레나 벽에 닿는 거리를 정한다
            static constexpr int32   kPaletteCount   = 4;
            static constexpr float32 kFloorMargin    = 2.0f;   ///< 뷰포트가 깔아 주는 바닥이 아레나 벽 밖으로 더 나가는 폭(미터)
            static constexpr float32 kSmoothing      = 0.5f;   ///< 클라이언트가 받은 위치로 틱마다 다가가는 비율
            static constexpr float32 kSnapDistance   = 0.001f; ///< 이 거리 안이면 받은 위치로 붙는다(멈춘 뒤 서버와 같은 값이 되게)
            /** @brief 클라이언트 → 서버: 이동 입력(`NetSimSampleInputBody`). */
            using InputMessage = NetLimitedMessageDesc<NetMessageBodyDesc<0, NetMessageDirection::ToServer, NetChannelKind::Unreliable, NetSimSampleInputBody>, NetRequestLimit::kPerTick>;
            /** @brief 서버 → 클라이언트: 아바타 목록(`NetSimSampleStateBody`). */
            using StateMessage = NetMessageBodyDesc<1, NetMessageDirection::ToClient, NetChannelKind::Unreliable, NetSimSampleStateBody>;
            using MessageTable = NetMessageTable<NetMessageRange::kGame, InputMessage, StateMessage>;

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

            static string makeAvatarName( uint32 netObjectID )
            {
                StringBuilder<constant::buffer::kMax64> name;
                name.appendFormat( "%#%#", NetSimSampleGame::kAvatarNamePrefix, netObjectID );
                return string( name.view() );
            }

            /** @brief 키보드 이동 액션의 이름입니다(`NetSimSampleGame::readKeyboardMove` 가 입력 맵에 묶는다). */
            static const hashed_string& getMoveAction()
            {
                static const hashed_string kAction{ "NetSimSample.Move" };
                return kAction;
            }

            /** @brief 키보드 이동 바인딩이 드는 레이어입니다. 게임 맵 파일의 게임플레이 레이어와 같이 켜지고 꺼진다. */
            static const hashed_string& getMoveLayer()
            {
                static const hashed_string kLayer{ "Gameplay" };
                return kLayer;
            }

            /** @brief 이동 입력을 정수 축으로 양자화합니다. */
            static int32 quantizeAxis( float32 value ) { return MathUtil::clamp( MathUtil::roundToInt<int32>( value ), -NetSimSampleLimit::kAxisMax, NetSimSampleLimit::kAxisMax ); }

            /** @brief 아바타 오브젝트를 만들거나 찾아 위치를 놓습니다. */
            static void placeAvatar( GameObjectManager& manager, uint32 netObjectID, float32 x, float32 z )
            {
                const hashed_string name( makeAvatarName( netObjectID ) );
                GameObject*         pObject = manager.findGameObjectByName( name );
                if ( pObject == nullptr )
                {
                    pObject              = manager.createGameObject( name );
                    MeshComponent* pMesh = pObject != nullptr ? pObject->addComponent<MeshComponent>() : nullptr;
                    if ( pMesh == nullptr )
                    {
                        SW_LOG_ERROR_ID( "NetSimSampleGame.AvatarCouldNotGet", "Avatar %# could not get a mesh", netObjectID );
                        return;
                    }
                    pMesh->setMeshID( "Cube" );
                    pMesh->setHighlight( InstanceHighlightStyle::Outline, pickColor( netObjectID ) );
                }
                SceneComponent* pScene = pObject->getPrimarySceneComponent();
                if ( pScene != nullptr )
                    pScene->setLocalPosition( float3{ x, 0.0f, z } );
            }

            static void removeAvatar( GameObjectManager& manager, uint32 netObjectID )
            {
                GameObject* pObject = manager.findGameObjectByName( hashed_string( makeAvatarName( netObjectID ) ) );
                if ( pObject != nullptr )
                    manager.destroyGameObject( pObject );
            }
        };

        /**
         * @brief 서버 월드의 세션입니다 — 연결마다 아바타를 만들고, 받은 이동 입력으로 움직여 모든 클라이언트에 보냅니다.
         * @details 메시지 처리(`INetMessageHandler`)는 상속하지 않는다. 라우터는 처리기 포인터 하나만 빌리므로 세션이 가진 어댑터 멤버를 건다.
         */
        class NetSimSampleServerSession final : public INetSimSession
        {
        public:
            NetSimSampleServerSession( NetSimWorld& world, const NetSimSampleSettings& settings )
                : _settings{ settings }
                , _listAvatar{}
                , _listPendingMove{}
                , _stateWriter{}
                , _messageHandler{ *this }
                , _routerSubscription{}
            {
                _routerSubscription = world.getRouter().registerHandler( &_messageHandler );
                if ( _routerSubscription.isActive() == false )
                    SW_LOG_ERROR_ID( "NetSimSampleGame.NetSimSampleGameServerCouldNot", "NetSimSampleGame: the server could not claim its message kinds - no input arrives" );
            }

            uint8                   getMessageRangeBase() const { return NetSimSampleGameInternal::MessageTable::kRangeBase; }
            uint16                  getMessageKindMask() const { return NetSimSampleGameInternal::MessageTable::makeMask<NetSimSampleGameInternal::InputMessage>(); }
            NetMessageDirectionMask getMessageDirectionMask() const { return NetSimSampleGameInternal::MessageTable::makeDirectionMask<NetSimSampleGameInternal::InputMessage>(); }

            /** @brief 맡은 종류가 입력 하나뿐이다 — 표 받기(`NetMessageDelivery`)가 본문을 다 읽은 뒤 `receive` 로 넘긴다. */
            NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body )
            {
                return NetMessageDelivery::deliver<NetSimSampleGameInternal::InputMessage>( *this, context, body );
            }

            NetHandleResult receive( NetSimSampleGameInternal::InputMessage, const NetMessageContext& context, const NetSimSampleInputBody& body )
            {
                const uint32 clientTick = body._clientTick;
                const int32  x          = body._moveX;
                const int32  y          = body._moveY;
                PendingMove& pending    = acquirePendingMove( context._connectionID );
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
            void onConnectionClosed( int32 connectionID, NetDisconnectReason reason )
            {
                (void)reason; // 이유와 상관없이 그 연결의 입력은 버린다
                removePendingMove( connectionID );
            }

            void onTickBegin( NetSimWorld& world, float32 deltaTime ) override
            {
                syncAvatars( world );
                const float32 limit = _settings._arenaHalfSize - NetSimSampleGameInternal::kAvatarHalfSize;
                for ( Avatar& avatar : _listAvatar )
                {
                    const PendingMove* pPending = findPendingMove( avatar._connectionID );
                    const float2       move     = pPending != nullptr ? pPending->_move : float2{ 0.0f, 0.0f }; // 입력이 한 번도 오지 않은 연결은 서 있다
                    avatar._x                   = MathUtil::clamp( avatar._x + move._x * _settings._avatarSpeed * deltaTime, -limit, limit );
                    avatar._z                   = MathUtil::clamp( avatar._z + move._y * _settings._avatarSpeed * deltaTime, -limit, limit );
                    NetSimSampleGameInternal::placeAvatar( world.getObjectManager(), avatar._netObjectID, avatar._x, avatar._z );
                }
            }

            void onTickEnd( NetSimWorld& world, float32 deltaTime ) override
            {
                (void)deltaTime; // 이동은 onTickBegin 에서 끝났다
                NetSimSampleStateBody body;
                body._serverTick = world.getLocalTick();
                body._listAvatar.reserve( _listAvatar.size() );
                for ( const Avatar& avatar : _listAvatar )
                {
                    NetSimSampleAvatarState state;
                    state._netObjectID = avatar._netObjectID;
                    state._x           = avatar._x;
                    state._z           = avatar._z;
                    body._listAvatar.push_back( state );
                }
                if ( _stateWriter.writeMessage<NetSimSampleGameInternal::MessageTable, NetSimSampleGameInternal::StateMessage>( body ) )
                    (void)_stateWriter.send( world.getPeers(), NetSendTarget::all() ); // 보낸 수는 쓰지 않는다 — 못 보낸 틱은 다음 틱이 덮는다
            }

            /**
             * @brief `MovingAvatars` 는 마지막 입력이 0 이 아닌 연결 수입니다. 0 이면 서버의 위치가 멈췄다 — 시나리오가 틱 수 대신 이 값으로 멈춤을 기다린다(`editor.netsim`).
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
                outValue.setNumber( static_cast<float64>( movingCount ) );
                return true;
            }

        private:
            /** @brief 월드 라우터에 거는 메시지 처리 능력입니다. 세션의 같은 이름 함수로 넘깁니다(수명은 세션과 같다). */
            class MessageHandler final : public INetMessageHandler
            {
            public:
                explicit MessageHandler( NetSimSampleServerSession& owner )
                    : _owner{ owner }
                {
                }

                uint8                   getMessageRangeBase() const override { return _owner.getMessageRangeBase(); }
                uint16                  getMessageKindMask() const override { return _owner.getMessageKindMask(); }
                NetMessageDirectionMask getMessageDirectionMask() const override { return _owner.getMessageDirectionMask(); }
                uint32                  getMaxPerPoll( uint8 kind ) const override { return NetSimSampleGameInternal::MessageTable::getMaxPerPollOf( kind ); }
                uint32                  getWireVersion() const override { return NetSimSampleGameInternal::MessageTable::computeWireVersion(); }
                NetHandleResult         handleNetMessage( const NetMessageContext& context, BitReader& body ) override { return _owner.handleNetMessage( context, body ); }
                void                    onConnectionOpened( int32 connectionID ) override { _owner.onConnectionOpened( connectionID ); }
                void                    onConnectionClosed( int32 connectionID, NetDisconnectReason reason ) override { _owner.onConnectionClosed( connectionID, reason ); }

            private:
                NetSimSampleServerSession& _owner;
            };

            struct Avatar
            {
                int32   _connectionID{ constant::invalid_index::kInt32 };
                uint32  _netObjectID{ 0 };
                float32 _x{ 0.0f };
                float32 _z{ 0.0f };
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

            PendingMove& acquirePendingMove( int32 connectionID )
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
            void syncAvatars( NetSimWorld& world )
            {
                vector<int32> listConnection;
                world.getPeers().collectConnected( listConnection );
                for ( size_t avatarIndex = 0; avatarIndex < _listAvatar.size(); )
                {
                    const bool bGone = std::find( listConnection.begin(), listConnection.end(), _listAvatar[avatarIndex]._connectionID ) == listConnection.end();
                    if ( bGone == false )
                    {
                        ++avatarIndex;
                        continue;
                    }
                    NetSimSampleGameInternal::removeAvatar( world.getObjectManager(), _listAvatar[avatarIndex]._netObjectID );
                    _listAvatar.erase( _listAvatar.begin() + static_cast<std::ptrdiff_t>( avatarIndex ) );
                }
                for ( const int32 connectionID : listConnection )
                {
                    const bool bKnown = VectorUtil::containsIf( _listAvatar, [connectionID]( const Avatar& avatar )
                    { return avatar._connectionID == connectionID; } );
                    if ( bKnown )
                        continue;
                    Avatar avatar;
                    avatar._connectionID = connectionID;
                    avatar._netObjectID  = static_cast<uint32>( connectionID ) + 1u;
                    const int32 slot     = connectionID % NetSimSampleGame::kSlotCount;
                    avatar._x            = ( static_cast<float32>( slot ) - 0.5f * static_cast<float32>( NetSimSampleGame::kSlotCount - 1 ) ) * NetSimSampleGameInternal::kSlotSpacing;
                    _listAvatar.push_back( avatar );
                }
            }

        private:
            NetSimSampleSettings _settings;
            vector<Avatar>       _listAvatar;
            vector<PendingMove>  _listPendingMove;
            NetMessageWriter     _stateWriter;
            MessageHandler       _messageHandler;     ///< 라우터에 거는 처리기. 등록(`_routerSubscription`)보다 앞에 두어 등록이 먼저 떨어진다
            Subscription         _routerSubscription; ///< 월드 라우터에 단 이 세션의 등록. 세션이 사라지면 뗀다
        };

        /** @brief 클라이언트 월드의 세션입니다 — 이동 입력을 보내고 받은 아바타 목록으로 자기 씬의 아바타를 옮깁니다. */
        class NetSimSampleClientSession final : public INetSimSession
        {
        public:
            NetSimSampleClientSession( NetSimWorld& world, const NetSimSampleSettings& settings )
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
                    SW_LOG_ERROR_ID( "NetSimSampleGame.NetSimSampleGameClientCouldNot", "NetSimSampleGame: the client could not claim its message kinds - nothing is shown" );
            }

            uint8                   getMessageRangeBase() const { return NetSimSampleGameInternal::MessageTable::kRangeBase; }
            uint16                  getMessageKindMask() const { return NetSimSampleGameInternal::MessageTable::makeMask<NetSimSampleGameInternal::StateMessage>(); }
            NetMessageDirectionMask getMessageDirectionMask() const { return NetSimSampleGameInternal::MessageTable::makeDirectionMask<NetSimSampleGameInternal::StateMessage>(); }

            /** @brief 맡은 종류가 상태 하나뿐이다 — 표 받기(`NetMessageDelivery`)가 본문을 다 읽은 뒤 `receive` 로 넘긴다. */
            NetHandleResult handleNetMessage( const NetMessageContext& context, BitReader& body )
            {
                return NetMessageDelivery::deliver<NetSimSampleGameInternal::StateMessage>( *this, context, body );
            }

            NetHandleResult receive( NetSimSampleGameInternal::StateMessage, const NetMessageContext& context, const NetSimSampleStateBody& body )
            {
                (void)context; // 서버(연결 0)가 보낸 것뿐이다
                const uint32   serverTick = body._serverTick;
                vector<Target> listParsed;
                listParsed.reserve( body._listAvatar.size() );
                for ( const NetSimSampleAvatarState& state : body._listAvatar )
                {
                    Target target;
                    target._netObjectID = state._netObjectID;
                    target._x           = state._x;
                    target._z           = state._z;
                    listParsed.push_back( target );
                }
                // 비신뢰 채널이라 순서가 뒤바뀔 수 있다 — 더 낡은 틱의 목록은 버린다.
                if ( _bHasState && serverTick <= _lastStateTick )
                    return NetHandleResult::Handled;
                _bHasState     = SW_TRUE;
                _lastStateTick = serverTick;
                _listTarget    = std::move( listParsed );
                return NetHandleResult::Handled;
            }

            void onTickBegin( NetSimWorld& world, float32 deltaTime ) override
            {
                (void)deltaTime; // 이동은 틱마다 고정 비율로 다가간다
                if ( world.isConnected() )
                    sendMove( world );
                showAvatars( world );
            }

        private:
            /** @brief 월드 라우터에 거는 메시지 처리 능력입니다. 세션의 같은 이름 함수로 넘깁니다(수명은 세션과 같다). */
            class MessageHandler final : public INetMessageHandler
            {
            public:
                explicit MessageHandler( NetSimSampleClientSession& owner )
                    : _owner{ owner }
                {
                }

                uint8                   getMessageRangeBase() const override { return _owner.getMessageRangeBase(); }
                uint16                  getMessageKindMask() const override { return _owner.getMessageKindMask(); }
                NetMessageDirectionMask getMessageDirectionMask() const override { return _owner.getMessageDirectionMask(); }
                uint32                  getWireVersion() const override { return NetSimSampleGameInternal::MessageTable::computeWireVersion(); }
                NetHandleResult         handleNetMessage( const NetMessageContext& context, BitReader& body ) override { return _owner.handleNetMessage( context, body ); }

            private:
                NetSimSampleClientSession& _owner;
            };

            struct Target
            {
                uint32  _netObjectID{ 0 };
                float32 _x{ 0.0f };
                float32 _z{ 0.0f };
            };

            /** @brief 지금 그리는 위치입니다. 받은 위치로 틱마다 다가간다. */
            struct Shown
            {
                uint32  _netObjectID{ 0 };
                float32 _x{ 0.0f };
                float32 _z{ 0.0f };
            };

            /** @brief 이번 틱의 이동 입력을 서버로 보냅니다. 입력 초점이 없는 월드도 0 이동을 보낸다(서버가 마지막 입력을 계속 쓰지 않게). */
            void sendMove( NetSimWorld& world )
            {
                const NetSimSampleMoveSource pfnSource = _settings._pfnMoveSource != nullptr ? _settings._pfnMoveSource : &NetSimSampleGame::readKeyboardMove;
                const float2                 move      = world.hasInputFocus() ? pfnSource( world ) : float2{ 0.0f, 0.0f };
                NetSimSampleInputBody        body;
                body._clientTick = _nextInputTick;
                body._moveX      = NetSimSampleGameInternal::quantizeAxis( move._x );
                body._moveY      = NetSimSampleGameInternal::quantizeAxis( move._y );
                if ( _inputWriter.writeMessage<NetSimSampleGameInternal::MessageTable, NetSimSampleGameInternal::InputMessage>( body ) == false )
                    return; // 축은 범위로 잘랐으므로 닿지 않는다
                ++_nextInputTick;
                (void)_inputWriter.send( world.getPeers(), NetSendTarget::peers() ); // 못 보낸 입력은 다음 틱의 입력이 덮는다
            }

            /** @brief 받은 목록의 아바타를 만들고 옮기며, 목록에서 빠진 아바타는 지웁니다. */
            void showAvatars( NetSimWorld& world )
            {
                GameObjectManager& manager = world.getObjectManager();
                for ( const Target& target : _listTarget )
                {
                    Shown* pShown = findShown( target._netObjectID );
                    if ( pShown == nullptr )
                    {
                        _listShown.push_back( Shown{ target._netObjectID, target._x, target._z } ); // 처음 보이면 그 위치에 선다
                        pShown = &_listShown.back();
                    }
                    pShown->_x = approach( pShown->_x, target._x );
                    pShown->_z = approach( pShown->_z, target._z );
                    NetSimSampleGameInternal::placeAvatar( manager, pShown->_netObjectID, pShown->_x, pShown->_z );
                }
                for ( size_t shownIndex = 0; shownIndex < _listShown.size(); )
                {
                    const uint32 shownID = _listShown[shownIndex]._netObjectID;
                    const bool   bKept   = VectorUtil::containsIf( _listTarget, [shownID]( const Target& target )
                        { return target._netObjectID == shownID; } );
                    if ( bKept )
                    {
                        ++shownIndex;
                        continue;
                    }
                    NetSimSampleGameInternal::removeAvatar( manager, shownID );
                    _listShown.erase( _listShown.begin() + static_cast<std::ptrdiff_t>( shownIndex ) );
                }
            }

            Shown* findShown( uint32 netObjectID )
            {
                return VectorUtil::findBy<&Shown::_netObjectID>( _listShown, netObjectID );
            }

            static float32 approach( float32 current, float32 target )
            {
                const float32 difference = target - current;
                return MathUtil::abs( difference ) < NetSimSampleGameInternal::kSnapDistance ? target : current + difference * NetSimSampleGameInternal::kSmoothing;
            }

        private:
            NetSimSampleSettings _settings;
            vector<Target>       _listTarget; ///< 마지막으로 받은 아바타 목록
            vector<Shown>        _listShown;
            NetMessageWriter     _inputWriter;
            uint32               _nextInputTick;
            uint32               _lastStateTick;
            uint8                _bHasState : 1;
            MessageHandler       _messageHandler;     ///< 라우터에 거는 처리기. 등록(`_routerSubscription`)보다 앞에 두어 등록이 먼저 떨어진다
            Subscription         _routerSubscription; ///< 월드 라우터에 단 이 세션의 등록. 세션이 사라지면 뗀다
        };
    } // namespace
} // namespace sw

namespace sw
{
    NetSimSampleGame::NetSimSampleGame( const NetSimSampleSettings& settings )
        : _settings{ settings }
    {
    }

    unique_ptr<INetSimSession> NetSimSampleGame::createSession( NetSimWorld& world )
    {
        if ( world.isServer() )
            return make_unique<NetSimSampleServerSession>( world, _settings );
        return make_unique<NetSimSampleClientSession>( world, _settings );
    }

    bool NetSimSampleGame::describePreviewFraming( NetSimPreviewFraming& outFraming ) const
    {
        outFraming._target    = float3{ 0.0f, 0.0f, 0.0f };
        outFraming._distance  = _settings._arenaHalfSize * 3.0f;
        outFraming._yaw       = 0.0f;
        outFraming._pitch     = 1.0f;
        outFraming._floorSize = _settings._arenaHalfSize * 2.0f + NetSimSampleGameInternal::kFloorMargin;
        return true;
    }

    unique_ptr<INetSimGame> NetSimSampleGame::create()
    {
        return make_unique<NetSimSampleGame>();
    }

    float2 NetSimSampleGame::readKeyboardMove( const NetSimWorld& world )
    {
        InputSubsystem* pInput = world.hasInputFocus() ? game::findSubsystem<InputSubsystem>() : nullptr;
        if ( pInput == nullptr )
            return float2{ 0.0f, 0.0f };
        // 장치를 직접 묻지 않고 입력 맵 액션으로 읽는다 — 처음 읽을 때 WASD · 화살표를 한 액션에 묶는다(이미 있으면 그대로).
        InputMap&            inputMap = pInput->getInputMap();
        const hashed_string& action   = NetSimSampleGameInternal::getMoveAction();
        if ( inputMap.getActionHandle( action ).isValid() == false )
        {
            const hashed_string& layer = NetSimSampleGameInternal::getMoveLayer();
            inputMap.bindVector2D( action, Key::W, Key::S, Key::A, Key::D, 0.0f, layer );
            inputMap.bindVector2D( action, Key::Up, Key::Down, Key::Left, Key::Right, 0.0f, layer );
        }
        return inputMap.getVector2D( action );
    }

    GameObject* NetSimSampleGame::findAvatar( NetSimWorld& world, uint32 netObjectID )
    {
        return world.getObjectManager().findGameObjectByName( hashed_string( NetSimSampleGameInternal::makeAvatarName( netObjectID ) ) );
    }
} // namespace sw

namespace sw::editor
{
    namespace
    {
        /** @brief 이 확장 모듈이 로드된 동안 본보기 게임을 한 프로세스 재생의 게임 목록에 등록합니다. 실제 게임은 자기 모듈에서 같은 줄로 등록한다. */
        const NetSimGameRegistrar s_netSimSampleRegistrar{ NetSimSampleGame::kName, &NetSimSampleGame::create };
    } // namespace
} // namespace sw::editor
