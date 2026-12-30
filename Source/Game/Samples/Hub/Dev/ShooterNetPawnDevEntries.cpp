#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShooterNetPawnField{};
        template <>
        constexpr PrivateField<&ShooterNetPawnComponent::_remotePawnTable> kShooterNetPawnField<struct RemotePawnTableValue>{};
        template <>
        constexpr PrivateField<&ShooterNetPawnComponent::_floor> kShooterNetPawnField<struct Floor>{};
    } // namespace

    /**
     * @struct ShooterNetPawnDevEntries
     * @brief `ShooterNetPawnComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ShooterNetPawnDevEntries final : DevEntryExtension<ShooterNetPawnDevEntries, ShooterNetPawnComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 보이는 남의 몸 수입니다(클라이언트). */
        FUNCTION( Watch = "Shooter.RemotePawnCount", Tooltip = "Other players' bodies this client sees" )
        uint32 getRemotePawnCount() const { return static_cast<uint32>( kShooterNetPawnField<RemotePawnTableValue>.read( getTarget() ).getCount() ); }
        /** @brief 자기 몸이 디딘 움직이는 바닥의 번호입니다(클라이언트, 0 이면 없다). */
        FUNCTION( Watch = "Shooter.FloorNumber", Tooltip = "Number of the moving floor the own body stands on (0 none)" )
        int32 getFloorNumber() const { return getFloor().getNumber(); }
        /** @brief 움직이는 바닥 위에 보이는 첫 남의 몸이 디딘 바닥의 번호입니다(0 이면 없다). */
        FUNCTION( Watch = "Shooter.RemoteFloorNumber", Tooltip = "Number of the moving floor another player is shown standing on (0 none)" )
        int32 getRemoteFloorNumber() const { return findRemoteFloor().getNumber(); }
        // 바닥 기준 자리의 감시 값입니다. 두 클라이언트 시나리오가 `<Record>` 로 남기고 `Scripts login-connect-session match` 가 견준다. 바닥 위가 아니면 값이 없다.
        FUNCTION( Watch = "Shooter.FloorX", Tooltip = "Own body's X on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorX() const { return getFloor().findX(); }
        FUNCTION( Watch = "Shooter.FloorZ", Tooltip = "Own body's Z on the moving floor it stands on (floor space; no value off the floor)" )
        optional<float32> findFloorZ() const { return getFloor().findZ(); }
        FUNCTION( Watch = "Shooter.RemoteFloorX", Tooltip = "Another player's shown X on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorX() const { return findRemoteFloor().findX(); }
        FUNCTION( Watch = "Shooter.RemoteFloorZ", Tooltip = "Another player's shown Z on the moving floor (floor space; no value off the floor)" )
        optional<float32> findRemoteFloorZ() const { return findRemoteFloor().findZ(); }

    private:
        const PawnBasedPosition& getFloor() const { return kShooterNetPawnField<Floor>.read( getTarget() ); }
        /** @brief 움직이는 바닥 위에 보이는 첫 남의 몸의 바닥 자리입니다. 없으면 바닥 밖입니다. */
        PawnBasedPosition findRemoteFloor() const { return PawnBasedPosition::findFirstRider( kShooterNetPawnField<RemotePawnTableValue>.read( getTarget() ).getEntries() ); }
    };
} // namespace sw

#include "ShooterNetPawnDevEntries.cpp.gen.inl"
