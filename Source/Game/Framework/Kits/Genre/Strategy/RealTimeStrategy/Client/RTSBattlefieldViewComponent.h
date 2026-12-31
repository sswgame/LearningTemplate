/**
 * @file RTSBattlefieldViewComponent.h
 * @brief RTS 키트의 클라이언트 쪽 전장 — 디렉터(`RTSGameModeComponent`)의 월드에서 보이는 유닛마다 모습 하나(풀)를 세우고, 막힌 지형 칸마다 절벽 프리팹을 놓으며, 팀 · 자원 색 인스턴스를 냅니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_RealTimeStrategy`, 전용 서버는 짓지 않는다). 디렉터의 읽기 API(`getWorld` · `findCatalog` · `getLocalPlayer` · `isLocalPlayerHuman`)만 쓴다.
 *          디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 1 대 1 판과 도시 건설 미니게임의 RTS 가 같은 뷰를 쓴다.
 *          틱 뒤 게임 스레드에서 안개 · 죽음으로 바뀐 슬롯만 지우고 세운다(`SimulationViewSync`). 자리 · 크기 · 색은 유닛 뷰(`RTSUnitViewComponent`)가 저마다 병렬 틱에서 맞춘다.
 *          세운 것은 파생이라 상태에 들지 않는다(`SpawnLifetime::Derived`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/MaterialTintTable.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/RuleViewBinding.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/RuleViewCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Base/GameMode/SimulationViewSync.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/MaterialTintCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class Material;
    class MaterialInstance;
    class RTSGameModeComponent;

    /**
     * @class RTSBattlefieldViewComponent
     * @brief 디렉터와 같은 오브젝트에 붙이는 유닛 · 절벽 모습의 주인입니다.
     * @details 모델 표(`_unitModelPath`)와 유닛 카탈로그는 같은 id 를 가져야 한다 — 어긋나면 오류를 남기고 아무것도 세우지 않는다(모델 없는 유닛이 조용히 보이지 않는 일을 막는다).
     */
    REFLECT( Category = "RealTimeStrategy", DisplayName = "RTS Battlefield View",
             Tooltip = "Client side of an RTS world: spawns the unit views and the cliffs of the RTS game mode on the same object" )
    class SW_KIT_CLIENT_API RTSBattlefieldViewComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 색 인스턴스는 틱 뒤 게임 스레드에서만 바뀝니다 — 유닛 뷰가 병렬 틱에서 읽어도 됩니다. */
        static constexpr bool kTickReadSafe = true;

        explicit RTSBattlefieldViewComponent( GameObject& owner );
        ~RTSBattlefieldViewComponent() override;

        /** @brief 틱 그룹은 뷰의 `PostUpdate` 입니다. */
        void onBeginPlay() override;

        /** @brief 유닛 주인(또는 자원 종류)과 선택 여부의 색 인스턴스입니다. 아직 없으면 비어 있습니다. */
        const shared_ptr<MaterialInstance>& findUnitVisual( const RTSUnit& unit, bool bSelected ) const;
        /** @brief `findUnitVisual` 이 곱하는 색입니다(임포스터 카드의 색 — 머티리얼 인스턴스가 카드 셰이더와 다르다). */
        SRGBColor computeUnitTint( const RTSUnit& unit, bool bSelected ) const;

        /** @brief 슬롯에 보이는 유닛입니다. 다시 연 판은 유닛 번호를 처음부터 다시 쓰므로 종류까지 견줍니다(번호만 보면 앞 판의 모델이 남는다). */
        struct UnitView
        {
            RTSUnitID         _id{};
            const RTSUnitDef* _pDef{ nullptr };

            bool operator==( const UnitView& other ) const { return _id == other._id && _pDef == other._pDef; }
        };

    protected:
        /** @brief 플레이가 끝날 때 세운 모습을 걷고 유닛 모델을 놓습니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 세운 모습을 모두 지웁니다(플레이 끝 · 다시 세울 때). 모습은 파생이라 상태를 실을 때 걷지 않는다(`SpawnLifetime::Derived`). */
        void despawnViews( GameObjectManager& manager );
        /** @brief 틱 뒤 게임 스레드: 보일 유닛과 세운 모습을 비교해 바뀐 슬롯만 다시 세우고, 아직 놓지 않은 절벽 · 물을 놓습니다. 모두 이번 프레임의 스폰 예산 안에서 하고 남은 것은 다음 프레임이 잇는다. */
        void updateViews( GameObjectManager& manager, const RTSGameModeComponent& director );
        /** @brief 모델 표를 받아 유닛 카탈로그와 서로 같은 id 를 가지는지 보고, 모델을 워커로 미리 읽게 합니다. 어긋난 것은 모두 오류로 남기고 false 입니다. */
        [[nodiscard]] bool loadUnitModels( const RTSGameModeComponent& director );
        /** @brief 막힌 지형 칸마다 절벽 프리팹 하나를 놓습니다 — 고르기 · 돌리기는 칸 자리의 해시라 판마다 같습니다. */
        void spawnCliffs( GameObjectManager& manager, const RTSSimulation& world );
        /** @brief 물 칸마다 납작한 상자 하나를 놓고 물 색을 입힙니다. */
        void             spawnWater( GameObjectManager& manager, const RTSSimulation& world );
        GameObjectHandle spawnUnit( GameObjectManager& manager, const RTSSimulation& world, RTSUnitID unitID );
        /** @brief 유닛 모습 인스턴스(팀 또는 자원과 선택 여부 조합)를 만듭니다(유닛 뷰가 워커에서 고릅니다). */
        void prepareUnitLooks( Material* pMaterial );
        /** @brief 모습 종류입니다. 플레이어 번호(색 목록의 차례)이거나 그 뒤의 주인 없음 · 광물 · 가스입니다. */
        int32 computeLookCategory( const RTSUnit& unit ) const;
        /** @brief 모습 종류(플레이어 · 중립 · 광물 · 가스)의 색입니다. 선택하면 흰색 쪽으로 절반 섞습니다. */
        SRGBColor computeCategoryTint( int32 category, bool bSelected ) const;
        /** @brief 플레이어 @p playerCount 명마다 색이 있는지입니다. 모자라면 오류를 남기고 false 이고 뷰는 아무것도 그리지 않습니다(색 없는 플레이어를 중립 색으로 그리지 않는다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool hasColorForEveryPlayer( int32 playerCount ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Unit Models", Tooltip = "Unit model table XML (unit id -> kit model and width); every unit of the unit catalog needs a row" )
        AssetRef<RuleViewCatalog> _unitModelPath;
        PROPERTY( Category = "Prefabs", DisplayName = "Cliff Prefabs", Tooltip = "One is placed on every blocked terrain tile, picked and turned by the tile position; required when the map has blocked terrain" )
        vector<AssetRef<PrefabAsset>> _listCliffPrefab{};
        PROPERTY( Category = "Prefabs", DisplayName = "Water Prefab", Tooltip = "A 1 m box flattened onto every water tile; required when the map has water" )
        AssetRef<PrefabAsset> _waterPrefab;
        PROPERTY( Category = "Look", DisplayName = "Water Color" )
        SRGBColor _waterColor{ 0.12f, 0.35f, 0.75f, 1.0f };
        PROPERTY( Category = "Prefabs", DisplayName = "Unit Prefab", Tooltip = "One unit view (a mesh and an RTS Unit View)" )
        AssetRef<PrefabAsset> _unitPrefab;
        PROPERTY( Category = "Prefabs", DisplayName = "Unit Pool", Tooltip = "Pool of the unit views that come and go with deaths and the fog (0 spawns every time)" )
        PrefabPoolPolicy _unitPool{};
        PROPERTY( NoSave )
        uint8 _bModelsChecked : 1;
        PROPERTY( NoSave )
        uint8                  _bModelsValid : 1;
        [[maybe_unused]] uint8 _reserved     : 6;
        PROPERTY( NoSave )
        int32 _spawnedCliffTileCount; ///< 절벽을 세운 칸 수(y × 너비 + x 차례) — 스폰 예산이 닳은 자리에서 다음 프레임이 잇는다
        PROPERTY( NoSave )
        int32 _spawnedWaterTileCount; ///< 물을 세운 칸 수(같은 차례)
        PROPERTY( Required, Category = "Look", DisplayName = "Player Colors", Tooltip = "Tint of each player's units by player number (multiplies the kit's white body); a match needs one for every player" )
        vector<SRGBColor> _listPlayerColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Neutral Color", Tooltip = "Tint of units no player owns" )
        SRGBColor _neutralColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Mineral Color" )
        SRGBColor _mineralColor{};
        PROPERTY( Required, Category = "Look", DisplayName = "Gas Color" )
        SRGBColor _gasColor{};

        PROPERTY( NoSave )
        RuleViewBinding _unitModels; ///< 세운 모습이 쓴 모델 표와 그 모델 — 표가 다시 읽히면 모습을 새 판으로 다시 세운다
        PROPERTY( NoSave )
        optional<PrefabPool> _unitViewPool;
        PROPERTY( NoSave )
        SimulationViewSync<UnitView> _unitViews; ///< 유닛 슬롯 번호 → 보일 유닛(죽음 · 안개면 없다)
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listCliff;
        PROPERTY( NoSave )
        MaterialTintCache _tintCache; ///< 유닛 색(같은 색은 나눠 쓴다).
        PROPERTY( NoSave )
        MaterialTintTable _listUnitLook; ///< (팀 또는 자원 종류) x 2 + 선택 여부로 만든 유닛 모습 인스턴스.
    };
} // namespace sw
