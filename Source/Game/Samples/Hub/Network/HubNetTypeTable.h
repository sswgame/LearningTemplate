/**
 * @file HubNetTypeTable.h
 * @brief Hub 의 복제 타입 표(`HubNetTypeTable`)와 복제 오브젝트 id 범위(`HubNetIDRanges` · `ShooterNetIDRanges`)입니다. 컴포넌트는 자기 번호를 여기서 받고 숫자를 따로 적지 않습니다.
 * @details 복제 타입을 더할 때 고치는 곳은 `HubNetTypeTable` 의 줄 하나다. 핸드셰이크 등록(`HubGame::onRegisterReplicatedTypes`)과 클라이언트가 받는 모음은 표에서 나온다.
 *          자기 id 범위가 필요하면 그 복제 서버의 범위 구조체에 멤버 하나를 더한다. 타입 번호는 게임 전체, id 범위는 복제 서버(허브 · 사격장)마다 한 공간이고 겹치면 컴파일이 멈춘다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/StructRows.h"

#include "Engine/Network/Session/NetTableID.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 허브 복제 서버의 오브젝트 id 범위입니다(MMO 복제와 폰 복제가 아바타 · 놓인 것 번호를 같이 쓴다).
     * @details 범위는 32 비트 id 공간을 나누는 일만 한다. 씬에 둘 수 있는 수를 정하지 않도록 다음 범위까지의 빈 번호를 모두 준다.
     */
    struct HubNetIDRanges
    {
        /** @brief 기믹 오브젝트 범위의 폭입니다(`GimmickSnapshotCodec::kCircuitIDSpan`, `HubPawnReplicationComponent.cpp` 의 static_assert 가 맞춘다). */
        static constexpr uint32 kGimmickNetObjectSpan = 1u << 20;

        NetObjectIDRange _avatars{ 1, 100000 };
        NetObjectIDRange _placements{ 100000, 200000 };
        NetObjectIDRange _mounts{ 200000, 300000 };
        NetObjectIDRange _pickups{ 400000, 500000 };
        NetObjectIDRange _tameables{ 500000, 600000 };
        NetObjectIDRange _gimmicks{ 0x00100000u, 0x00100000u + kGimmickNetObjectSpan };
    };
    inline constexpr HubNetIDRanges kHubNetIDRanges{};
    static_assert( NetObjectIDRange::isDisjoint( StructRows<HubNetIDRanges, NetObjectIDRange>::copy( kHubNetIDRanges )._arrRow ), "허브 복제 오브젝트 id 범위가 겹친다" );

    /** @brief 사격장 복제 서버의 오브젝트 id 범위입니다. */
    struct ShooterNetIDRanges
    {
        NetObjectIDRange _pawns{ 1, 1 + 8 };                   ///< 자리마다 몸 하나
        NetObjectIDRange _enemies{ _pawns._end, 0x40000000u }; ///< 적 id 할당기(`ShooterGameModeComponent`)가 여기서부터 낸다
        NetObjectIDRange _gimmicks{ 0x40000000u, 0x40000000u + HubNetIDRanges::kGimmickNetObjectSpan };
    };
    inline constexpr ShooterNetIDRanges kShooterNetIDRanges{};
    static_assert( NetObjectIDRange::isDisjoint( StructRows<ShooterNetIDRanges, NetObjectIDRange>::copy( kShooterNetIDRanges )._arrRow ), "사격장 복제 오브젝트 id 범위가 겹친다" );

    /** @brief 복제 타입을 받는 쪽입니다. 클라이언트마다 자기 쪽의 번호만 받고 나머지는 와이어에서 거절한다. */
    ENUM()
    enum class HubNetReceiver : uint8
    {
        MMOView,         ///< 허브의 MMO 보기(`HubClientLink`)
        HubSnapshot,     ///< 허브 폰 복제의 스냅샷(`HubPawnReplicationComponent`)
        ShooterSnapshot, ///< 사격장의 스냅샷(`ShooterNetPawnComponent`)
        OwnerState,      ///< 소유자 상태의 스키마 번호. 복제 객체가 아니라 어느 모음에도 들지 않는다
    };

    /** @brief Hub 의 복제 타입 표입니다(줄: 이름표 · 와이어 번호 · 상태 · 받는 쪽). 사격장 번호는 16 부터 이어진다. */
    using HubNetTypeTable = NetObjectTypeTable<
        NetReplicatedTypeDesc<struct HubAvatarNetType, 1, struct HubNetObjectState, HubNetReceiver::MMOView>,
        NetReplicatedTypeDesc<struct HubCreatureNetType, 2, struct HubNetObjectState, HubNetReceiver::MMOView>,
        NetReplicatedTypeDesc<struct HubHerbNetType, 3, struct HubNetObjectState, HubNetReceiver::MMOView>,
        NetReplicatedTypeDesc<struct HubPawnOwnerNetType, 4, struct HubPawnState, HubNetReceiver::OwnerState>,
        NetReplicatedTypeDesc<struct HubPawnNetType, 5, struct HubPawnPose, HubNetReceiver::HubSnapshot>,
        NetReplicatedTypeDesc<struct HubMountNetType, 6, struct HubPawnPose, HubNetReceiver::HubSnapshot>,
        NetReplicatedTypeDesc<struct HubGimmickNetType, 7, void, HubNetReceiver::HubSnapshot>, // 회로마다 스키마 해시를 싣는다(`GimmickSnapshotCodec`)
        NetReplicatedTypeDesc<struct HubPickupNetType, 8, struct HubPickupState, HubNetReceiver::HubSnapshot>,
        NetReplicatedTypeDesc<struct HubTameableNetType, 9, struct HubTameableState, HubNetReceiver::HubSnapshot>,
        NetReplicatedTypeDesc<struct ShooterPawnNetType, 16, struct ShooterPawnNetState, HubNetReceiver::ShooterSnapshot>,
        NetReplicatedTypeDesc<struct ShooterEnemyNetType, 17, struct ShooterEnemyNetState, HubNetReceiver::ShooterSnapshot>,
        NetReplicatedTypeDesc<struct ShooterOwnerNetType, 18, struct ShooterOwnerNetState, HubNetReceiver::OwnerState>,
        NetReplicatedTypeDesc<struct ShooterGimmickNetType, 19, void, HubNetReceiver::ShooterSnapshot>>;
} // namespace sw
