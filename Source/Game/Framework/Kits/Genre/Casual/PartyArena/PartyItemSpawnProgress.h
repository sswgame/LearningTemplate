/**
 * @file PartyItemSpawnProgress.h
 * @brief 한 라운드에 놓인 파티 아이템의 진행입니다. 간격 · 종류(가중치) · 동시 상한은 공통 스폰 감독(`SpawnDirector` 간격 방식)이 빌린 카탈로그(`PartyItemSpawner`)의 표로 정하고,
 *        이 진행은 원판 위 위치를 굴려 놓고, 수명이 지나면 치우며, 가까이 온 사람이 줍습니다.
 * @details 같은 시드와 같은 걸음이면 같은 위치에 같은 아이템이 나온다. 카탈로그는 빌리기만 해서 복사 · 이동에 다시 묶을 것이 없다(카탈로그는 공유 캐시 · 디렉터의 `BoundAssetRef` 가 붙든다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawner.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Character/AI/SpawnDirector.h"

namespace sw
{
    /** @brief 놓여 있는 아이템 하나입니다. */
    struct PartyItemInstance
    {
        float3        _position{};
        hashed_string _itemID{};
        float32       _age{ 0.0f };
        uint32        _spawnID{ 0 }; ///< 감독(`SpawnDirector`)이 나눠 준 번호이다(0 은 놓이지 않은 것)
    };

    /** @brief 아이템에 일어난 일을 알리는 이벤트입니다. */
    struct PartyItemEvent
    {
        enum class Kind : uint8
        {
            Spawned = 0,
            Expired ///< 아무도 줍지 않아 사라졌다(주운 것은 줍는 쪽이 안다)
        };
        float3        _position{}; ///< 놓인 자리
        hashed_string _itemID{};
        uint32        _spawnID{ 0 };
        Kind          _kind{ Kind::Spawned };
    };

    /**
     * @class PartyItemSpawnProgress
     * @brief 빌린 카탈로그로 연 아이템 진행 한 판입니다. 카탈로그가 없으면 아무것도 나오지 않습니다.
     */
    class SW_KIT_API PartyItemSpawnProgress
    {
    public:
        PartyItemSpawnProgress();

        /**
         * @brief @p pCatalog 를 빌려 놓인 아이템을 비우고 처음부터 엽니다. 첫 아이템은 최소 간격 뒤에 나옵니다.
         * @details 놓는 원판(@p center · @p spawnRadius)은 무대가 정한다. 감독은 시드를, 위치 난수는 시드에서 가른 씨앗(`deriveSeed`)을 쓴다.
         *          @p pCatalog 는 이 진행보다 오래 살아야 하고, nullptr 이면 아이템이 나오지 않는다.
         */
        void start( const PartyItemSpawner* pCatalog, const float3& center, float32 spawnRadius, uint32 seed );

        void update( GameSeconds frameTime );
        /** @brief @p position 에서 @p radius 안의 가장 가까운 아이템을 줍습니다. 없으면 false 를 반환합니다. */
        [[nodiscard]] bool tryPickUp( const float3& position, float32 radius, PartyItemInstance& outItem );
        void               pollEvents( vector<PartyItemEvent>& outListEvent );

        /**
         * @brief 놓인 아이템(위치, 정의 id, 나이, 스폰 번호), 위치 난수, 감독 상태를 씁니다. 카탈로그 · 원판은 저장하지 않고, 이벤트는 읽을 때 비웁니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 같은 카탈로그로 `start` 한 뒤에 부르며, 모르는 아이템 id, 음수 나이, 감독이 살아 있다고 아는 번호와 어긋난 목록,
         *        상한을 넘는 수이거나 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        const vector<PartyItemInstance>& getInstances() const { return _listInstance; }
        float32                          getSpawnTimer() const { return _director.getIntervalRemaining(); }

    private:
        bool hasItem( const hashed_string& itemID ) const { return _pCatalog != nullptr && _pCatalog->hasItem( itemID ); }
        void place( const SpawnEvent& spawned );

    private:
        const PartyItemSpawner*            _pCatalog; ///< `start` 가 빌린 정의(아이템 없는 판이면 nullptr)
        SpawnDirector                      _director; ///< 카탈로그의 표를 빌려 읽는다
        vector<PartyItemInstance>          _listInstance;
        NotificationBuffer<PartyItemEvent> _eventBuffer;
        float3                             _center;
        float32                            _spawnRadius;     ///< 가운데에서 이 반지름의 원판 안에 고르게 나온다
        GameRandom                         _placementRandom; ///< 위치만 굴린다(종류 · 간격은 감독의 난수)
    };
} // namespace sw
