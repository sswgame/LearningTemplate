/**
 * @file HitDecalComponent.h
 * @brief 맞으면 뒤 벽이나 발밑 땅에 데칼(피 · 흙탕 · 기름)을 튀깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterHitResult;
    struct HitInfo;

    class GameObjectManager;

    /**
     * @class HitDecalComponent
     * @brief 맞음 사건(`GameObjectEvents::_hitReceived`)마다 때린 방향 뒤의 면에, 없으면 맞은 자리 아래의 면에 데칼 프리팹을 하나 세웁니다.
     * @details 무엇이 튀는지(색 · 텍스처 · 수명 · 비 씻김)는 프리팹의 `DecalComponent` 가 정한다 — 피는 비에 씻기고(`_rainWashPerSecond`) 시간이 지나면 흐려진다. 언리얼 `SpawnDecalAtLocation` 을
     *          피격 이벤트에 거는 자리다. 움직이는 것(동적 · 키네마틱 강체, 캐릭터) 위에는 세우지 않는다(데칼은 투영이라 미끄러진다).
     *          세우기 · 동시에 남는 수는 씬의 반응 데칼과 한 목록이다(`SurfaceReactionSubsystem::spawnDecal`, 상한은 엔진 설정 하나). 전용 서버는 그리지 않으므로 세우지 않는다.
     */
    REFLECT( Category = "Combat", DisplayName = "Hit Decal", Tooltip = "Spawns a decal (blood) on the surface behind or below each received hit" )
    class SW_GAME_API HitDecalComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HitDecalComponent( GameObject& owner );
        ~HitDecalComponent() override = default;

        /**
         * @brief 맞음 @p hit 의 데칼이 놓일 면을 찾습니다 — 때린 방향으로 @p reach 안, 없으면 아래로 @p reach 안입니다. 3D 물리만 봅니다.
         * @param inoutListScratch 광선 질의(`raycastAll`)의 결과를 받는 그릇입니다. 호출자가 멤버로 쥐고 넘기며 안에서 지운다.
         * @return 움직이지 않는 면을 찾았으면 true 입니다.
         */
        [[nodiscard]] static bool findSurface( const GameObjectManager& manager, const HitInfo& hit, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                               CharacterHitResult& outSurface );

    protected:
        /** @brief 맞음 사건을 구독하고 난수를 씨앗에서 다시 시작합니다. */
        void onRegister( GameObjectManager& manager ) override;

    private:
        void handleHit( const HitInfo& hit );

    private:
        PROPERTY( Required, Category = "Decal", DisplayName = "Decal Prefab", Tooltip = "Prefab whose primary component is a Decal (texture, colour, lifetime, rain wash)" )
        AssetRef<PrefabAsset> _decalPrefab;
        PROPERTY( Category = "Decal", DisplayName = "Reach", Min = 0.0, Units = m, Tooltip = "How far behind (then below) the hit a surface is searched" )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Decal", DisplayName = "Size Min", Min = 0.01, Units = m, Tooltip = "Smallest decal side" )
        float32 _sizeMin{ 0.5f };
        PROPERTY( Category = "Decal", DisplayName = "Size Max", Min = 0.01, Units = m, Tooltip = "Largest decal side" )
        float32 _sizeMax{ 1.0f };
        PROPERTY( Category = "Decal", DisplayName = "Depth", Min = 0.01, Units = m, Tooltip = "Projection depth of the decal box" )
        float32 _depth{ 0.4f };
        PROPERTY( Category = "Decal", DisplayName = "Min Damage", Min = 0.0, Tooltip = "Hits below this damage (after the zone multiplier) leave no decal" )
        float32 _minDamage{ 1.0f };
        PROPERTY( Category = "Decal", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the size and angle sequence" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        PROPERTY( Transient )
        DeterministicRandom32 _random;
        PROPERTY( Transient )
        vector<PhysicsCastHit3D> _listCastScratch; ///< `findSurface` 의 광선 질의 그릇 — 맞음마다 할당하지 않는다
        PROPERTY( Transient )
        uint32       _spawnedCount;    ///< 지금까지 세운 데칼 수(지워진 것 포함). 런타임은 읽지 않아 getter 가 없고 감시 값 `Hit.DecalCount` 는 반사 칸으로 읽는다
        Subscription _hitSubscription; ///< 맞음 사건 구독(`handleHit`)
    };
} // namespace sw
