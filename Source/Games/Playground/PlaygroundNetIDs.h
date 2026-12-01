/**
 * @file PlaygroundNetIDs.h
 * @brief Playground 의 복제 타입 번호와 엔티티 id 범위를 한 표에서 나눠 줍니다. 컴포넌트는 자기 번호를 여기서 받고 숫자를 따로 적지 않습니다.
 * @details 타입 번호는 핸드셰이크(`PlaygroundGame::onRegisterReplicatedTypes`)가 uint8 로 올리는 한 공간이라 게임 전체에서 겹치면 안 된다.
 *          엔티티 id 범위는 복제 서버(허브 · 사격장)마다 한 공간이다. 둘 다 아래 static_assert 가 겹침을 컴파일에서 멈춘다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include <cstddef>

namespace sw
{
    /** @brief 엔티티 id 구간 `[_first, _end)` 입니다. */
    struct PlaygroundNetIDRange
    {
        uint32 _first;
        uint32 _end;

        constexpr uint32 getCount() const { return _end - _first; }
        constexpr bool   contains( uint32 entityID ) const { return _first <= entityID && entityID < _end; }
        constexpr bool   overlaps( const PlaygroundNetIDRange& other ) const { return _first < other._end && other._first < _end; }
    };

    /** @struct PlaygroundNetIDs @brief 복제 번호 표입니다. */
    struct PlaygroundNetIDs
    {
        // 타입 · 스키마 번호(한 공간). 새 번호는 kListType 에도 넣어야 겹침 검사를 받는다
        static constexpr uint32 kHubAvatarType      = 1; ///< `HubEntityType::kAvatar`(MMO)
        static constexpr uint32 kHubCreatureType    = 2;
        static constexpr uint32 kHubHerbType        = 3;
        static constexpr uint32 kHubPawnOwnerSchema = 4; ///< `HubPawnState` 소유자 상태 스키마(엔티티 타입이 아니다)
        static constexpr uint32 kHubPawnType        = 5;
        static constexpr uint32 kHubMountType       = 6;
        static constexpr uint32 kHubGimmickType     = 7;
        static constexpr uint32 kShooterPawnType    = 16;
        static constexpr uint32 kShooterEnemyType   = 17;
        static constexpr uint32 kShooterOwnerSchema = 18; ///< `ShooterOwnerNetState` 소유자 상태 스키마
        static constexpr uint32 kShooterGimmickType = 19;
        static constexpr uint32 kListType[]         = { kHubAvatarType, kHubCreatureType, kHubHerbType, kHubPawnOwnerSchema, kHubPawnType, kHubMountType,
                                                        kHubGimmickType, kShooterPawnType, kShooterEnemyType, kShooterOwnerSchema, kShooterGimmickType };

        /** @brief 기믹 조각 엔티티 범위의 폭입니다(`GimmickSnapshotCodec::kMaxCircuitCount * kMaxChunksPerCircuit`, `HubPawnReplicationComponent.cpp` 의 static_assert 가 맞춘다). */
        static constexpr uint32 kGimmickEntitySpan = 4096u * 16u;

        // 허브 복제 서버(MMO 복제와 폰 복제가 아바타 · 놓인 것 번호를 같이 쓴다)
        static constexpr PlaygroundNetIDRange kHubAvatarIDs{ 1, 100000 };
        static constexpr PlaygroundNetIDRange kHubPlacementIDs{ 100000, 100000 + 1024 };
        static constexpr PlaygroundNetIDRange kHubMountIDs{ 200000, 200000 + 8 };
        static constexpr PlaygroundNetIDRange kHubGimmickIDs{ 300000, 300000 + kGimmickEntitySpan };
        static constexpr PlaygroundNetIDRange kListHubRange[] = { kHubAvatarIDs, kHubPlacementIDs, kHubMountIDs, kHubGimmickIDs };

        // 사격장 복제 서버
        static constexpr PlaygroundNetIDRange kShooterPawnIDs{ 1, 1 + 8 };                           ///< 자리마다 몸 하나
        static constexpr PlaygroundNetIDRange kShooterEnemyIDs{ kShooterPawnIDs._end, 0x40000000u }; ///< 적 id 할당기(`ShooterGameModeComponent`)가 여기서부터 낸다
        static constexpr PlaygroundNetIDRange kShooterGimmickIDs{ 0x40000000u, 0x40000000u + kGimmickEntitySpan };
        static constexpr PlaygroundNetIDRange kListShooterRange[] = { kShooterPawnIDs, kShooterEnemyIDs, kShooterGimmickIDs };

        template <size_t N>
        static constexpr bool areDistinct( const uint32 ( &arrValue )[N] )
        {
            for ( size_t left = 0; left < N; ++left )
            {
                for ( size_t right = left + 1; right < N; ++right )
                {
                    if ( arrValue[left] == arrValue[right] )
                        return false;
                }
            }
            return true;
        }
        template <size_t N>
        static constexpr bool areDisjoint( const PlaygroundNetIDRange ( &arrRange )[N] )
        {
            for ( size_t left = 0; left < N; ++left )
            {
                if ( arrRange[left]._first >= arrRange[left]._end )
                    return false;
                for ( size_t right = left + 1; right < N; ++right )
                {
                    if ( arrRange[left].overlaps( arrRange[right] ) )
                        return false;
                }
            }
            return true;
        }
        template <size_t N>
        static constexpr bool isWithinHandshake( const uint32 ( &arrValue )[N] )
        {
            for ( size_t index = 0; index < N; ++index )
            {
                if ( arrValue[index] == 0 || arrValue[index] > 0xFFu )
                    return false;
            }
            return true;
        }
    };

    static_assert( PlaygroundNetIDs::areDistinct( PlaygroundNetIDs::kListType ), "Playground 복제 타입 · 스키마 번호가 겹친다" );
    static_assert( PlaygroundNetIDs::isWithinHandshake( PlaygroundNetIDs::kListType ), "복제 타입 번호는 핸드셰이크의 1 ~ 255 안이다" );
    static_assert( PlaygroundNetIDs::areDisjoint( PlaygroundNetIDs::kListHubRange ), "허브 복제 엔티티 id 범위가 겹친다" );
    static_assert( PlaygroundNetIDs::areDisjoint( PlaygroundNetIDs::kListShooterRange ), "사격장 복제 엔티티 id 범위가 겹친다" );
} // namespace sw
