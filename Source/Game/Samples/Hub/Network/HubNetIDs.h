/**
 * @file HubNetIDs.h
 * @brief Hub 의 복제 타입 번호와 오브젝트 id 범위를 한 표에서 나눠 줍니다. 컴포넌트는 자기 번호를 여기서 받고 숫자를 따로 적지 않습니다.
 * @details 타입 번호는 핸드셰이크(`HubGame::onRegisterReplicatedTypes`)가 uint8 로 올리는 한 공간이라 게임 전체에서 겹치면 안 된다. 번호는 `HubNetTypes`
 *          표에서만 나오고(`NetObjectTypeID`), 표가 겹침을 컴파일에서 멈춘다. 오브젝트 id 범위는 복제 서버(허브 · 사격장)마다 한 공간이고 아래 static_assert 가 본다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Network/Session/NetTableID.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @struct HubNetIDs @brief 복제 서버마다의 오브젝트 id 범위 표입니다. */
    struct HubNetIDs
    {
        /** @brief 사격장 복제 타입 번호의 시작입니다(허브 번호 1 ~ 8 뒤에 틈을 둔다). */
        static constexpr uint8 kShooterTypeBase = 16;

        /** @brief 기믹 조각 오브젝트 범위의 폭입니다(`GimmickSnapshotCodec::kMaxCircuitCount * kMaxChunksPerCircuit`, `HubPawnReplicationComponent.cpp` 의 static_assert 가 맞춘다). */
        static constexpr uint32 kGimmickNetObjectSpan = 4096u * 16u;

        // 허브 복제 서버(MMO 복제와 폰 복제가 아바타 · 놓인 것 번호를 같이 쓴다)
        static constexpr NetObjectIDRange kHubAvatarIDs{ 1, 100000 };
        static constexpr NetObjectIDRange kHubPlacementIDs{ 100000, 100000 + 1024 };
        static constexpr NetObjectIDRange kHubMountIDs{ 200000, 200000 + 8 };
        static constexpr NetObjectIDRange kHubGimmickIDs{ 300000, 300000 + kGimmickNetObjectSpan };
        static constexpr NetObjectIDRange kHubPickupIDs{ 400000, 400000 + 256 }; ///< 바닥에 함께 놓여 보일 수 있는 수
        static constexpr NetObjectIDRange kHubRanges[] = { kHubAvatarIDs, kHubPlacementIDs, kHubMountIDs, kHubGimmickIDs, kHubPickupIDs };

        // 사격장 복제 서버
        static constexpr NetObjectIDRange kShooterPawnIDs{ 1, 1 + 8 };                           ///< 자리마다 몸 하나
        static constexpr NetObjectIDRange kShooterEnemyIDs{ kShooterPawnIDs._end, 0x40000000u }; ///< 적 id 할당기(`ShooterGameModeComponent`)가 여기서부터 낸다
        static constexpr NetObjectIDRange kShooterGimmickIDs{ 0x40000000u, 0x40000000u + kGimmickNetObjectSpan };
        static constexpr NetObjectIDRange kShooterRanges[] = { kShooterPawnIDs, kShooterEnemyIDs, kShooterGimmickIDs };
    };

    /** @brief Hub 의 복제 타입 · 스키마 번호입니다(한 공간). 열거자를 더하면 `HubNetTypes` 목록에도 넣는다. */
    ENUM()
    enum class HubNetObjectType : uint8
    {
        HubAvatar          = 1, ///< `HubNetObjectTypeID::kAvatar`(MMO)
        HubCreature        = 2,
        HubHerb            = 3,
        HubPawnOwnerSchema = 4, ///< `HubPawnState` 소유자 상태 스키마(오브젝트 타입이 아니다)
        HubPawn            = 5,
        HubMount           = 6,
        HubGimmick         = 7,
        HubPickup          = 8,                           ///< 바닥에 놓인 것(`HubPickupState`)
        ShooterPawn        = HubNetIDs::kShooterTypeBase, ///< 사격장 번호는 16 부터 이어진다
        ShooterEnemy       = HubNetIDs::kShooterTypeBase + 1,
        ShooterOwnerSchema = HubNetIDs::kShooterTypeBase + 2, ///< `ShooterOwnerNetState` 소유자 상태 스키마
        ShooterGimmick     = HubNetIDs::kShooterTypeBase + 3,
    };

    using HubNetTypes = NetObjectTypeTable<HubNetObjectType, HubNetObjectType::HubAvatar, HubNetObjectType::HubCreature, HubNetObjectType::HubHerb,
                                           HubNetObjectType::HubPawnOwnerSchema, HubNetObjectType::HubPawn, HubNetObjectType::HubMount,
                                           HubNetObjectType::HubGimmick, HubNetObjectType::HubPickup, HubNetObjectType::ShooterPawn,
                                           HubNetObjectType::ShooterEnemy, HubNetObjectType::ShooterOwnerSchema, HubNetObjectType::ShooterGimmick>;

    static_assert( NetObjectIDRange::isDisjoint( HubNetIDs::kHubRanges ), "허브 복제 오브젝트 id 범위가 겹친다" );
    static_assert( NetObjectIDRange::isDisjoint( HubNetIDs::kShooterRanges ), "사격장 복제 오브젝트 id 범위가 겹친다" );
} // namespace sw
