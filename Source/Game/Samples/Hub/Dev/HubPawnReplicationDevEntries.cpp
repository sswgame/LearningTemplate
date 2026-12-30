#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Network/HubPawnReplicationComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubPawnReplicationField{};
        template <>
        constexpr PrivateField<&HubPawnReplicationComponent::_localAvatarID> kHubPawnReplicationField<struct LocalAvatarID>{};
        template <>
        constexpr PrivateField<&HubPawnReplicationComponent::_predictedPawn> kHubPawnReplicationField<struct PredictedPawn>{};
        template <>
        constexpr PrivateField<&HubPawnReplicationComponent::_floor> kHubPawnReplicationField<struct Floor>{};
        template <>
        constexpr PrivateField<&HubPawnReplicationComponent::_remotePawnTable> kHubPawnReplicationField<struct RemotePawnTableValue>{};
    } // namespace

    /**
     * @struct HubPawnReplicationDevEntries
     * @brief `HubPawnReplicationComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubPawnReplicationDevEntries final : DevEntryExtension<HubPawnReplicationDevEntries, HubPawnReplicationComponent>
    {
        REFLECT_BODY();

        /** @brief 클라이언트가 자기 폰을 예측하고 있으면 1 입니다. */
        FUNCTION( Watch = "Hub.PawnPredicted", Tooltip = "1 while this client predicts its own pawn" )
        int32 getPredictedValue() const { return kHubPawnReplicationField<LocalAvatarID>.read( getTarget() ) != 0 ? 1 : 0; }
        /** @brief 예측이 서버와 달라 되감아 다시 돌린 횟수입니다. */
        FUNCTION( Watch = "Hub.PawnCorrections", Tooltip = "Times the server state rewound the predicted pawn" )
        uint32 getCorrectionCount() const { return kHubPawnReplicationField<PredictedPawn>.read( getTarget() ).getCorrectionCount(); }
        /** @brief 자기 폰이 디딘 움직이는 바닥의 번호입니다(0 이면 없다). */
        FUNCTION( Watch = "Hub.PawnFloor", Tooltip = "Number of the moving floor the own pawn stands on (0 none)" )
        int32 getFloorNumber() const { return getFloor().getNumber(); }
        /** @brief 움직이는 바닥 위에 보이는 첫 남의 폰이 디딘 바닥의 번호입니다(0 이면 없다). */
        FUNCTION( Watch = "Hub.RemotePawnFloor", Tooltip = "Number of the moving floor another player's pawn is shown standing on (0 none)" )
        int32 getRemoteFloorNumber() const { return findRemoteFloor().getNumber(); }
        // 바닥 기준 자리의 감시 값입니다. 두 클라이언트 시나리오가 `<Record>` 로 남기고 `Scripts login-connect-session mmo` 가 견준다. 바닥 위가 아니면 값이 없다.
        FUNCTION( Watch = "Hub.PawnFloorX", Tooltip = "Own pawn's X on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorX() const { return getFloor().findX(); }
        FUNCTION( Watch = "Hub.PawnFloorZ", Tooltip = "Own pawn's Z on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorZ() const { return getFloor().findZ(); }
        FUNCTION( Watch = "Hub.RemotePawnFloorX", Tooltip = "Another player's shown X on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorX() const { return findRemoteFloor().findX(); }
        FUNCTION( Watch = "Hub.RemotePawnFloorZ", Tooltip = "Another player's shown Z on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorZ() const { return findRemoteFloor().findZ(); }

    private:
        const PawnBasedPosition& getFloor() const { return kHubPawnReplicationField<Floor>.read( getTarget() ); }
        /** @brief 바닥 위에 보이는 첫 남의 폰의 바닥 자리입니다. 없으면 바닥 밖입니다. */
        PawnBasedPosition findRemoteFloor() const { return PawnBasedPosition::findFirstRider( kHubPawnReplicationField<RemotePawnTableValue>.read( getTarget() ).getEntries() ); }
    };
} // namespace sw

#include "HubPawnReplicationDevEntries.cpp.gen.inl"
