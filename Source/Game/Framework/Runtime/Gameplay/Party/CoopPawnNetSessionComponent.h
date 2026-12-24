/**
 * @file CoopPawnNetSessionComponent.h
 * @brief 협동 파티 폰의 여러 사람 플레이입니다. 클라이언트의 입력을 그 자리의 서버 폰에 싣고, 자리마다의 폰을 클라이언트 월드에 보입니다. 씬에 `CoopGroupComponent` · `PartyNetSessionComponent` 와 함께 둡니다.
 * @details 연결을 협동 자리에 앉히는 것은 `PartyNetSessionComponent` 이고, 여기서는 연결이 앉은 협동 자리(`CoopGroupComponent::findSeatOf`)만 씁니다. 넷 자리(`SeatSession`)의 번호와 협동 자리 번호는 다를 수 있어
 *          상태에 받는 쪽의 협동 자리를 함께 싣는다. 클라이언트는 자리마다 `_pawnPrefab` 을 저장하지 않는 몸으로 세우고, 자기 자리의 몸은 자기 플레이어 조종자가 쥐며 나머지는 받은 자리를 보간한다.
 *          shortcut: 클라이언트 몸의 상호작용(`InteractorComponent`)은 꺼서 안내 문구가 뜨지 않는다. 판정은 서버가 하며, 클라이언트에 안내가 필요하면 안내만 계산하는 길을 둔다
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/SeatPawnReplica.h"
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
        static constexpr FormatDesc kFormat{ "COPW" };
        static constexpr float32    kMaxPosition = 100000.0f;                    ///< 이보다 먼 자리는 거절한다(m)
        static constexpr uint32     kNoSeat      = CoopGroupComponent::kMaxSeat; ///< 받는 연결이 앉은 협동 자리가 없다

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
                entry.check( bX && bY && bZ && bYaw );
            } );
            io.value( _serverTick );
            io.value( _inputAck );
            io.value( _ownSeat );
            io.check( _listBody.size() <= CoopGroupComponent::kMaxSeat && _ownSeat <= kNoSeat );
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

    private:
        PROPERTY( Transient )
        SeatPawnFeed _feed{};
        PROPERTY( Transient )
        SeatPawnReplica _replica{};
        PROPERTY( Transient )
        vector<uint32> _listCoopSeat{}; ///< 서버: 넷 자리 → 협동 자리(없으면 `kNoSeat`)
        PROPERTY( Transient )
        vector<uint64> _listBodyID{}; ///< 클라이언트: 협동 자리 → 몸 오브젝트 번호(0 은 없음)
        PROPERTY( Transient )
        uint32 _ownSeat{ CoopPawnNetState::kNoSeat }; ///< 클라이언트: 내 협동 자리
    };
} // namespace sw
