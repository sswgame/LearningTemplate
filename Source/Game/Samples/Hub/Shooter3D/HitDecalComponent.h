/**
 * @file HitDecalComponent.h
 * @brief 맞으면 몸의 표면 종류가 정한 반응(피 · 흙탕 · 기름 데칼)을 뒤 벽이나 발밑 땅에 튀깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CharacterHitResult;
    struct HitInfo;

    class GameObjectManager;

    /**
     * @class HitDecalComponent
     * @brief 맞음 사건(`GameObjectEvents::_hitReceived`)마다 때린 방향 뒤의 면에, 없으면 맞은 자리 아래의 면에 몸의 표면 종류(`_surfaceType`)의 몸 맞음 줄(`SurfaceEvent::BodyHit`)을 냅니다.
     * @details 무엇이 튀는지는 표면 종류 표의 줄이, 색 · 텍스처 · 수명 · 비 씻김은 줄이 가리키는 프리팹의 `DecalComponent` 가 정한다 — 피는 비에 씻기고(`_rainWashPerSecond`) 시간이 지나면 흐려진다. 언리얼 `SpawnDecalAtLocation` 을
     *          피격 이벤트에 거는 자리다. 움직이는 것(동적 · 키네마틱 강체, 캐릭터) 위에는 세우지 않는다(데칼은 투영이라 미끄러진다).
     *          발걸음 · 탄 맞음과 같은 `SurfaceReactionSubsystem::play` 로 내므로 데칼 상한 · 깊이도 씬의 반응 데칼과 하나다. 전용 서버는 그리지 않으므로 내지 않는다.
     */
    REFLECT( Category = "Combat", DisplayName = "Hit Decal", Tooltip = "Spawns a decal (blood) on the surface behind or below each received hit" )
    class HitDecalComponent : public Component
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
        [[nodiscard]] static bool tryGetSurface( const GameObjectManager& manager, const HitInfo& hit, float32 reach, uint64 ignoreObjectID, vector<PhysicsCastHit3D>& inoutListScratch,
                                                 CharacterHitResult& outSurface );

    protected:
        /** @brief 맞음 사건을 구독하고 난수를 씨앗에서 다시 시작합니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 표면 종류 표를 받고 `_surfaceType` 에 몸 맞음 줄이 있는지 봅니다. 없으면 오류를 남긴다. */
        void onBeginPlay() override;

    private:
        void handleHit( const HitInfo& hit );
        /** @brief 표의 `_surfaceType` 의 몸 맞음 줄입니다. 표나 줄이 없으면 nullptr 입니다. */
        const SurfaceReactionDef* findReaction() const;

    private:
        PROPERTY( Required, Category = "Decal", DisplayName = "Surface Type", Tooltip = "Surface type of this body (Flesh); its BodyHit reaction row says what splashes" )
        hashed_string _surfaceType;
        PROPERTY( Category = "Decal", DisplayName = "Reach", Min = 0.0, Units = m, Tooltip = "How far behind (then below) the hit a surface is searched" )
        float32 _reach{ 2.5f };
        PROPERTY( Category = "Decal", DisplayName = "Scale Min", Min = 0.01, Tooltip = "Smallest multiplier on the row's decal size" )
        float32 _scaleMin{ 0.5f };
        PROPERTY( Category = "Decal", DisplayName = "Scale Max", Min = 0.01, Tooltip = "Largest multiplier on the row's decal size" )
        float32 _scaleMax{ 1.0f };
        PROPERTY( Category = "Decal", DisplayName = "Min Damage", Min = 0.0, Tooltip = "Hits below this damage (after the zone multiplier) leave no decal" )
        float32 _minDamage{ 1.0f };
        PROPERTY( Category = "Decal", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the scale and angle sequence" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        PROPERTY( NoSave )
        DeterministicRandom32 _random;
        PROPERTY( NoSave )
        uint32 _spawnedCount; ///< 지금까지 세운 데칼 수(지워진 것 포함). 런타임은 읽지 않아 getter 가 없다(감시 값 `Hit.DecalCount`)
        PROPERTY( NoSave )
        SharedAssetRef<SurfaceTypeCatalog> _surfaceTableRef; ///< 몸 맞음 줄을 찾는 기본 표면 표
        PROPERTY( NoSave )
        vector<PhysicsCastHit3D> _listCastScratch; ///< `tryGetSurface` 의 광선 질의 그릇 — 맞음마다 할당하지 않는다
        Subscription             _hitSubscription; ///< 맞음 사건 구독(`handleHit`)
    };
} // namespace sw
