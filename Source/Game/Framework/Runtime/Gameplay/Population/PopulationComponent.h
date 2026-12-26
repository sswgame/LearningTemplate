/**
 * @file PopulationComponent.h
 * @brief 플레이어 둘레의 보행자 · 통행 차 수를 데이터가 정한 만큼 유지합니다. 보이지 않는 곳에 세우고, 멀어지면 거둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Population/PopulationCatalog.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;
    struct PopulationViewer;

    /**
     * @class PopulationComponent
     * @brief 씬에 하나 두는 인구 관리자입니다. 목표 수는 플레이어가 든 구역과 판 시계의 시각이 정합니다(`PopulationCatalog`).
     * @details 수는 서버(단독 실행 포함)만 맞춘다. 세운 것은 파생 오브젝트라 세이브 · 상태 해시에 들지 않고, 난수 · 타이머도 싣지 않는다 — 불러온 판은 둘레를 새로 채운다.
     *          언리얼 City Sample 의 Mass Crowd · Mass Traffic 이 뷰어 둘레의 밀도로 하는 일을 오브젝트 수십 개 규모에서 한다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Population", Tooltip = "Keeps pedestrians and traffic cars around the players by hour and zone, spawning and removing them out of sight" )
    class SW_GAME_API PopulationComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit PopulationComponent( GameObject& owner );
        ~PopulationComponent() override = default;

        /** @brief 카탈로그를 받습니다. 읽지 못하면 오류를 남기고 아무도 세우지 않습니다. */
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 세운 것을 지웁니다. */
        void onEndPlay() override;

        FUNCTION( Watch = "Population.Crowd", Tooltip = "Pedestrians the Population component on target keeps now" )
        int32 getCrowdCount() const { return static_cast<int32>( _listCrowd.size() ); }
        FUNCTION( Watch = "Population.Traffic", Tooltip = "Traffic cars the Population component on target keeps now" )
        int32 getTrafficCount() const { return static_cast<int32>( _listTraffic.size() ); }

    private:
        /** @brief 한 주기의 일입니다(틱 뒤). 사라진 것을 빼고, 거두고, 모자라면 세우고, 멈춘 보행자를 다시 걷게 합니다. */
        void update( GameObjectManager& manager );
        /** @brief 종류 @p kind 의 수를 맞춥니다. */
        void updateKind( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, PopulationKind kind, float32 hour );
        /** @brief 멀어졌거나, 둘레의 모든 플레이어에게 남는 것을 거둡니다. @p inoutListExtraCount 는 플레이어마다 목표를 넘은 수이고, 거둔 만큼 줄입니다. */
        void removeExtra( GameObjectManager& manager, const PopulationCatalogRootParams& params, const vector<PopulationViewer>& listViewer, vector<int32>& inoutListExtraCount,
                          vector<GameObjectHandle>& inoutListMember );
        /** @brief @p viewer 의 구역에서 후보를 골라 스폰합니다. 자리는 부른 쪽이 정합니다. */
        GameObject* spawnMember( GameObjectManager& manager, const PopulationCatalog& catalog, const PopulationViewer& viewer, PopulationKind kind );
        /** @brief @p viewer 둘레의 보이지 않는 곳에 보행자 하나를 세웁니다. 자리를 찾지 못하면 다음 주기에 다시 봅니다. */
        void spawnCrowd( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer );
        /** @brief @p viewer 둘레의 보이지 않는 차로에 통행 차 하나를 올립니다. 자리를 찾지 못하면 다음 주기에 다시 봅니다. */
        void spawnTraffic( GameObjectManager& manager, const PopulationCatalog& catalog, const vector<PopulationViewer>& listViewer, const PopulationViewer& viewer );
        /** @brief 걷고 있지 않은 보행자에게 둘레의 다음 목적지를 줍니다. */
        void updateWander( GameObjectManager& manager, const PopulationCatalogRootParams& params );

    private:
        PROPERTY( Category = "Population", DisplayName = "Population Data", Tooltip = "Population catalog (*.population.xml)" )
        AssetRef<PopulationCatalog> _populationDataPath{};
        PROPERTY( Category = "Population", DisplayName = "Seed", Min = 1, Tooltip = "Seed of the spots, prefabs and walks" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };

        PROPERTY( Transient )
        vector<GameObjectHandle> _listCrowd{};
        PROPERTY( Transient )
        vector<GameObjectHandle> _listTraffic{};
        PROPERTY( Transient )
        DeterministicRandom32 _random{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Transient )
        float32 _elapsed{ 0.0f }; ///< 지난 주기 뒤로 흐른 시간(초)
        PROPERTY( Transient, ReadOnly, Watch = "Population.Removed", Tooltip = "Pedestrians and cars the Population component on target has removed so far" )
        int32 _removedCount{ 0 };

        SharedAssetRef<PopulationCatalog> _pCatalog;
    };
} // namespace sw
