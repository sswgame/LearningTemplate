/**
 * @file PrefabViewPool.h
 * @brief 규칙 객체의 목록을 프리팹 인스턴스로 보이는 묶음입니다 — 프레임마다 `begin` → `show` … → `end` 로 지금 보일 자리를 적으면 그만큼만 켜 둡니다.
 * @details 신원이 없는 모습(트랙 조각 · 노트 · 카드 · 병사 표식)용이다 — N 번째로 적은 것은 N 번째 인스턴스가 보인다. 신원과 되돌리기가 필요한 모습은 `PrefabPool` · `SimulationViewSync` 를 쓴다.
 *          자리는 절대(`AbsolutePosition`)로 받아 원점 기준으로 옮긴다. 인스턴스는 파생 결과라 저장하지 않는다(`GameObject::setTransient`) — 상태를 되살린 씬에서는 다음 `show` 가 다시 세운다.
 *          프리팹의 첫 메시가 자리 · 크기 · 색을 받는다. 자리 · 크기는 프리팹이 적은 값에 더하고 곱한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameModeViewComponent;
    class GameObject;
    class GameObjectManager;
    class MeshComponent;
    class AreaGraph;
    class PrefabAsset;
    struct AbsolutePosition;
    struct AreaDef;
    struct AreaLink;

    /**
     * @class PrefabViewPool
     * @brief 프리팹 하나의 인스턴스 묶음입니다. 게임 스레드(틱 뒤)에서만 씁니다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API PrefabViewPool
    {
    public:
        REFLECT_BODY( DevReflect );
        PrefabViewPool();
        /** @brief 뷰 @p view 의 묶음으로 만듭니다 — 뷰에 등록해(`GameModeViewComponent::registerViewBatch`) 플레이가 끝날 때 베이스가 지우고, 묶음 목록 없는 `drawFrame` 이 프레임마다 비우고 끈다. */
        explicit PrefabViewPool( GameModeViewComponent& view );

        /** @brief 모자란 인스턴스를 뷰 @p pView 의 스폰 예산(`GameModeViewComponent::tryStartSpawn`) 안에서 세웁니다. 뷰를 받는 생성자가 부르고, 등록하지 않는 묶음은 `PrefabViewPoolSet` 이 부른다. */
        void setBudgetView( GameModeViewComponent* pView ) { _pBudgetView = pView; }
        /** @brief 이번 프레임에 보일 것을 처음부터 적습니다. */
        void begin() { _shownCount = 0; }
        /**
         * @brief 하나를 @p position(절대 자리)에 @p scale(프리팹 크기의 배율) · @p yaw(라디안) · @p tint 로 보입니다. 인스턴스가 모자라면 @p prefab 을 스폰합니다.
         * @return 프리팹을 읽지 못했거나 메시가 없으면 오류를 남기고 false 입니다. 뷰의 이번 프레임 스폰 예산이 닳아 아직 세우지 못한 것도 false 이고, 오류 없이 다음 프레임에 이어 세운다.
         */
        [[nodiscard]] bool show( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw, const SRGBColor& tint );
        /**
         * @brief 사람처럼 제 크기 · 제 색을 가진 모습 하나를 @p position(발 자리) · @p yaw 로 보입니다.
         * @return 그 인스턴스(애니메이터 값을 넣는 쪽이 쓴다). 세우지 못하면 nullptr 입니다.
         */
        [[nodiscard]] GameObject* showBody( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, float32 yaw );
        /**
         * @brief 하나를 바닥 자리 @p foot(절대 자리) 위에 세웁니다 — 한 변 1 m 이고 가운데가 원점인 프리팹을 @p size(m) 로 늘리고 그 높이의 절반만큼 올립니다.
         * @details 세우지 못하는 까닭은 `show` 가 한 번 알린다.
         */
        void showStanding( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& foot, const float3& size, const SRGBColor& tint );
        /** @brief 방 @p area 의 바닥을 땅 평면에 깝니다. 이웃 방과 사이에 틈을 두어 방 경계가 보인다. */
        void showAreaFloor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaDef& area, const SRGBColor& tint );
        /** @brief 문 @p link 를 잇는 두 방 가운데의 중점에 @p size 로 세웁니다. 그래프에 없는 방을 잇는 문은 건너뛴다. */
        void showAreaDoor( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AreaGraph& graph, const AreaLink& link, const float3& size, const SRGBColor& tint );
        /** @brief 적지 않은 나머지 인스턴스를 끕니다. */
        void end( GameObjectManager& manager );
        /** @brief 세운 인스턴스를 모두 지웁니다(플레이 끝). */
        void destroyAll( GameObjectManager& manager );

    private:
        /** @brief 다음 칸의 인스턴스를 켜고 자리를 정해 그 메시를 돌려줍니다. */
        MeshComponent* placeNext( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const AbsolutePosition& position, const float3& scale, float32 yaw );

    private:
        /** @brief 인스턴스 하나입니다. */
        struct Slot
        {
            GameObjectHandle _object{};
            float3           _prefabOffset{};                  ///< 프리팹이 적은 메시 자리(바닥에 앉히는 높이 따위 — 보일 자리에 더한다)
            float3           _prefabScale{ 1.0f, 1.0f, 1.0f }; ///< 프리팹이 적은 메시 크기
        };

        vector<Slot>           _listSlot;
        MaterialTintCache      _tintCache;
        GameModeViewComponent* _pBudgetView; ///< 스폰 시간을 나눠 쓰는 뷰(묶음은 그 뷰의 멤버다). nullptr 이면 곧바로 모두 세운다
        PROPERTY( NoSave )
        uint32 _shownCount;
        uint8  _bRefused; ///< 이 프리팹은 세우지 못했다 — 프레임마다 다시 해 보지 않는다
    };
} // namespace sw
