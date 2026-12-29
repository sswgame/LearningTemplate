/**
 * @file CoopPawnNetSessionComponent.h
 * @brief 협동 파티 폰의 여러 사람 플레이입니다. 클라이언트의 입력을 그 자리의 서버 폰에 싣고, 자리마다의 폰을 클라이언트 월드에 보이며, 서버에서 사라진 씬 픽업을 감추고 플레이 중 떨군 픽업을 클라이언트에도 세웁니다.
 *        씬에 `CoopGroupComponent` · `PartyNetSessionComponent` 와 함께 둡니다.
 * @details 연결을 협동 자리에 앉히는 것은 `PartyNetSessionComponent` 이고, 여기서는 연결이 앉은 협동 자리(`CoopGroupComponent::findSeatOf`)만 씁니다. 넷 자리(`SeatSession`)의 번호와 협동 자리 번호는 다를 수 있어
 *          상태에 받는 쪽의 협동 자리를 함께 싣는다. 클라이언트는 자리마다 `_pawnPrefab` 을 저장하지 않는 몸으로 세우고, 자기 자리의 몸은 자기 플레이어 조종자가 쥐며 나머지는 받은 자리를 보간한다.
 *          shortcut: 클라이언트 몸의 상호작용(`InteractorComponent`)은 꺼서 안내 문구가 뜨지 않는다. 판정은 서버가 하며, 클라이언트에 안내가 필요하면 안내만 계산하는 길을 둔다
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationClient.h"
#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationServer.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Party/CoopGroupComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 협동 자리 하나의 폰 자리입니다. */
    struct CoopPawnNetBody
    {
        float3  _position{ 0.0f, 0.0f, 0.0f };
        float32 _yaw{ 0.0f };
        uint8   _bPresent{ SW_FALSE }; ///< 그 자리에 폰이 있다
    };

    /** @brief 서버가 클라이언트에 보내는 폰 상태입니다. 받은 값은 읽을 때 개수와 범위를 검사합니다. */
    struct CoopPawnNetState
    {
        static constexpr StateFormatDesc kFormat{ "COPW" };
        static constexpr float32         kMaxPosition = 100000.0f;                    ///< 이보다 먼 자리는 거절한다(m)
        static constexpr uint32          kNoSeat      = CoopGroupComponent::kMaxSeat; ///< 받는 연결이 앉은 협동 자리가 없다

        vector<CoopPawnNetBody> _listBody{}; ///< 협동 자리 차례
        uint32                  _serverTick{ 0 };
        uint32                  _inputAck{ 0 };      ///< 받는 자리의 폰에 이미 든 마지막 입력 차례(`SeatInput::_sequence`)
        uint32                  _ownSeat{ kNoSeat }; ///< 받는 연결의 협동 자리

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.list( _listBody, []( StateIO& entry, CoopPawnNetBody& body )
            {
                entry.value( body._position._x );
                entry.value( body._position._y );
                entry.value( body._position._z );
                entry.value( body._yaw );
                entry.flag( body._bPresent );
                // NaN 은 비교가 거짓이라 함께 걸러진다
                const bool bX   = -kMaxPosition <= body._position._x && body._position._x <= kMaxPosition;
                const bool bY   = -kMaxPosition <= body._position._y && body._position._y <= kMaxPosition;
                const bool bZ   = -kMaxPosition <= body._position._z && body._position._z <= kMaxPosition;
                const bool bYaw = -kMaxPosition <= body._yaw && body._yaw <= kMaxPosition;
                entry.validate( bX && bY && bZ && bYaw );
            } );
            io.value( _serverTick );
            io.value( _inputAck );
            io.value( _ownSeat );
            io.validate( _listBody.size() <= CoopGroupComponent::kMaxSeat && _ownSeat <= kNoSeat );
            io.end();
        }
    };

    /**
     * @brief 서버에 남아 있는 씬 픽업의 씬 번호(`NetObjectTableSubsystem::computeSceneID`)입니다. 바뀔 때만 레코드로 보낸다(늦게 온 연결도 받는다).
     * @details 주운 것이 아니라 남은 것을 보낸다 — 서버가 세션 앞에 잃은 픽업도 클라이언트에서 사라지고, 되감아 되살린 픽업은 목록에 돌아온다.
     */
    struct CoopPickupNetState
    {
        static constexpr StateFormatDesc kFormat{ "COPU" };
        static constexpr uint32          kRecordKey  = 0;
        static constexpr uint32          kMaxPickups = 256; ///< 8 바이트씩이라 레코드 하나(`kMaxRecordBytes`)에 든다
        static_assert( kMaxPickups * sizeof( uint64 ) < SeatSessionMessage::kMaxRecordBytes, "the pickup record must fit in one seat record" );

        vector<uint64> _listAliveID{};

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.list( _listAliveID );
            io.validate( _listAliveID.size() <= kMaxPickups );
            io.end();
        }
    };

    /**
     * @brief 플레이 중 떨군 픽업(`PickupComponent::spawn`) 하나입니다. 칸마다 레코드 하나라 바뀔 때만 가고, 늦게 온 연결도 받습니다. 사라지면 빈 칸을 보냅니다.
     * @details shortcut: 자리는 칸을 잡을 때 한 번 싣는다(떨군 픽업은 그 자리에 놓인다). 굴러가는 픽업 프리팹이 생기면 자리를 되풀이해 보낸다
     */
    struct CoopDroppedPickupNetState
    {
        static constexpr StateFormatDesc kFormat{ "CODP" };
        static constexpr uint32          kFirstRecordKey = CoopPickupNetState::kRecordKey + 1u;
        static constexpr uint32          kMaxDropped     = 64;  ///< 함께 놓여 있을 수 있는 수. 넘은 것은 칸이 빌 때까지 클라이언트에 서지 않는다
        static constexpr size_t          kMaxPathBytes   = 256; ///< 이보다 긴 프리팹 경로는 거절한다
        static_assert( kFirstRecordKey + kMaxDropped <= SeatSessionMessage::kMaxRecordKeys, "every dropped pickup needs its own record key" );

        InventorySlot _item{};
        string        _prefabPath{};
        float3        _position{ 0.0f, 0.0f, 0.0f }; ///< 절대 자리(두 월드의 원점이 다를 수 있다)
        uint64        _serverObjectID{ 0 };          ///< 서버 월드의 오브젝트 번호. 0 이면 빈 칸이고 받는 쪽이 나머지를 쓰지 않는다

        void serializeState( StateIO& io )
        {
            io.header( kFormat );
            io.value( _serverObjectID );
            io.value( _prefabPath );
            io.value( _position._x );
            io.value( _position._y );
            io.value( _position._z );
            io.value( _item );
            // NaN 은 비교가 거짓이라 함께 걸러진다
            const bool bX      = -CoopPawnNetState::kMaxPosition <= _position._x && _position._x <= CoopPawnNetState::kMaxPosition;
            const bool bY      = -CoopPawnNetState::kMaxPosition <= _position._y && _position._y <= CoopPawnNetState::kMaxPosition;
            const bool bZ      = -CoopPawnNetState::kMaxPosition <= _position._z && _position._z <= CoopPawnNetState::kMaxPosition;
            const bool bFilled = _prefabPath.empty() == false && _item.isEmpty() == false;
            io.validate( bX && bY && bZ && _prefabPath.size() <= kMaxPathBytes );
            io.validate( _serverObjectID == 0 || bFilled );
            io.end();
        }
    };

    REFLECT( Category = "Network", DisplayName = "Co-op Pawn Net Session", Tooltip = "Drives each co-op pawn from its connection's input and shows the seats' pawns on clients" )
    class SW_GAME_API CoopPawnNetSessionComponent : public SeatNetSessionComponent
    {
    public:
        REFLECT_BODY();

        explicit CoopPawnNetSessionComponent( GameObject& owner );
        ~CoopPawnNetSessionComponent() override = default;

        /** @brief 클라이언트: 서버에서 사라져 이 월드에서 감춘 씬 픽업 수입니다. */
        FUNCTION( Watch = "Coop.HiddenPickupCount", Tooltip = "Scene pickups hidden on this client because the server no longer has them" )
        int32 getHiddenPickupCount() const;

    protected:
        int32   getSeatCount() const override;
        void    updateServerGame( GameObjectManager& manager, SeatSessionServer& server ) override;
        void    writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes ) override;
        void    updateClientGame( GameObjectManager& manager, SeatSessionClient& client ) override;
        float32 computeVoiceGain( int32 /*speaker*/, int32 /*listener*/ ) const override { return 0.0f; }

    private:
        /** @brief 클라이언트: 받은 상태대로 자리마다의 몸을 세우고 지우고 자리를 적용합니다. */
        void applyState( GameObjectManager& manager, const CoopGroupComponent& group, const CoopPawnNetState& state );
        /** @brief 클라이언트: 협동 자리 @p seat 의 몸입니다. 없으면 nullptr 입니다. */
        GameObject* findBody( GameObjectManager& manager, size_t seat ) const;

        /** @brief 떨군 픽업 칸 하나입니다. 서버는 `_serverObjectID` 만, 클라이언트는 둘 다 씁니다. */
        struct DroppedSlot
        {
            uint64 _serverObjectID{ 0 }; ///< 서버 월드의 오브젝트 번호(0 은 빈 칸)
            uint64 _localObjectID{ 0 };  ///< 클라이언트: 이 월드에 세운 오브젝트 번호(0 은 못 세웠다)
        };

        /** @brief 적어 둔 씬 픽업 하나입니다. */
        struct ScenePickup
        {
            uint64 _sceneID{ 0 };        ///< 두 월드가 함께 아는 씬 번호
            uint64 _objectID{ 0 };       ///< 이 월드의 오브젝트 번호
            uint8  _bGone{ SW_FALSE };   ///< 클라이언트: 받은 레코드에 없다(서버에서 사라졌다)
            uint8  _bHidden{ SW_FALSE }; ///< 클라이언트: 이 컴포넌트가 껐다(씬이 처음부터 꺼 둔 픽업은 돌아와도 켜지 않는다)
        };

        /** @brief 첫 갱신에 이 월드의 씬 픽업을 한 번 적어 둡니다. 떨군 픽업은 칸(`_listDropped`)으로 따로 복제합니다. */
        void capturePickups( GameObjectManager& manager );
        /** @brief 적어 둔 픽업 @p pickup 이 아직 있으면 그 오브젝트, 사라졌으면 nullptr 입니다. */
        static GameObject* findPickup( GameObjectManager& manager, const ScenePickup& pickup );
        /** @brief 서버: 남아 있는 픽업을 레코드로 냅니다. */
        void publishPickups( GameObjectManager& manager, SeatSessionServer& server ) const;
        /** @brief 클라이언트: 받은 레코드에 없는 픽업을 적어 두고(`hideGonePickups` 가 감춘다), 돌아온 것은 다시 보입니다. */
        void applyPickups( GameObjectManager& manager, const CoopPickupNetState& state );
        /** @brief 클라이언트: 서버에서 사라진 픽업을 감춥니다. 레코드가 온 때만이 아니라 갱신마다 본다 — 이 월드의 다른 장치가 뒤늦게 켤 수 있다. 지우지 않는 것은 서버가 줍기를 되감을 수 있어서다(`RewindComponent`). */
        void hideGonePickups( GameObjectManager& manager );
        /** @brief 서버: 사라진 떨군 픽업의 칸을 비우고, 새로 떨군 픽업에 칸을 주어 레코드로 냅니다. */
        void publishDroppedPickups( GameObjectManager& manager, SeatSessionServer& server );
        /** @brief 클라이언트: 칸 @p slot 의 떨군 픽업을 받은 것으로 바꿉니다(빈 칸이면 지운다). */
        void applyDroppedPickup( GameObjectManager& manager, size_t slot, const CoopDroppedPickupNetState& state );

    private:
        PROPERTY( Transient )
        SeatPawnReplicationServer _replicationServer{};
        PROPERTY( Transient )
        SeatPawnReplicationClient _replicationClient{};
        PROPERTY( Transient )
        vector<uint32> _listCoopSeat{}; ///< 서버: 넷 자리 → 협동 자리(없으면 `kNoSeat`)
        PROPERTY( Transient )
        vector<uint64> _listBodyID{}; ///< 클라이언트: 협동 자리 → 몸 오브젝트 번호(0 은 없음)
        PROPERTY( Transient, ReadOnly )
        uint32 _ownSeat{ CoopPawnNetState::kNoSeat }; ///< 클라이언트: 내 협동 자리
        PROPERTY( Transient )
        vector<ScenePickup> _listPickup{};
        PROPERTY( Transient )
        vector<DroppedSlot> _listDropped{}; ///< 칸 번호 = 레코드 번호 - `CoopDroppedPickupNetState::kFirstRecordKey`
        PROPERTY( Transient )
        uint8 _bPickupCaptured{ SW_FALSE };
        PROPERTY( Transient )
        uint8 _bDroppedOverflowReported{ SW_FALSE }; ///< 서버: 칸이 모자란 것을 알렸다
    };
} // namespace sw
