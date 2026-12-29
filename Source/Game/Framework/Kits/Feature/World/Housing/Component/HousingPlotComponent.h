/**
 * @file HousingPlotComponent.h
 * @brief 부지 하나를 씬에 둡니다 — 배치 규칙(`HousingLayout`)과 지갑을 들고, 배치마다 부품 프리팹을, 미리보기마다 고스트 상자를 세웁니다.
 * @details 부지 원점은 이 오브젝트의 월드 자리(축 정렬)이고 칸은 +X · +Z 로 뻗는다. 상태(배치 · 지갑)는 `GameModeComponent` 의 상태 바이트로 세이브 · 핫 리로드를 넘고,
 *          세운 프리팹은 상태에서 다시 세우는 뷰라 저장 전에 걷는다(`StatefulComponentAutoRegister` — 게임마다 등록하지 않는다).
 *          인게임 건축 모드(입력 · 카메라)는 게임이 이 API(`previewPlacement` · `place` · `undo` …)를 부르는 쪽이다.
 *          네트워크 월드(씬 넷 링크가 올라 있다)에서는 같은 씬의 `HousingNetSessionComponent` 가 필요하다 — 클라이언트의 편집은 요청으로 줄에 쌓이고(`Pending`)
 *          세션이 서버에 보내 판정을 받으며, 레이아웃 · 지갑은 서버가 방송한 상태로만 바뀐다(`NetHousingMessage.h`). 서버 월드의 편집은 그대로 적용되고 방송된다. 에디터 저작은 맵 검사(데이터 검증 등록 `DataValidator`)로 부지 경계와
 *          카탈로그의 스냅 지점을 본다 — 언리얼 Map Check · 유니티 `OnValidate` 자리.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Feature/World/Housing/HousingFurnitureState.h"
#include "Game/Framework/Kits/Feature/World/Housing/HousingLayout.h"
#include "Game/Framework/Kits/Feature/World/Housing/NetHousingMessage.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/SimulationViewSync.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PeriodicProgress.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class HousingNetSessionComponent;
    class PrefabAsset;

    /** @brief 부지가 놓인 월드의 역할입니다. 시작할 때 씬 넷 링크로 정한다. */
    ENUM()
    enum class HousingNetRole : uint8
    {
        Standalone = 0, ///< 네트워크 없음 — 편집을 바로 적용한다
        Server,         ///< 권위 — 편집을 바로 적용하고 세션이 방송한다
        Client,         ///< 편집은 요청이고 상태는 서버가 보낸다
    };

    /**
     * @class HousingPlotComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "Housing", DisplayName = "Housing Plot", Tooltip = "A buildable plot: places catalog parts with ghost preview, snap, cost, refund and undo, and saves the layout" )
    class SW_KIT_API HousingPlotComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HousingPlotComponent );
        friend class HousingNetSessionComponent; ///< 세션이 틱 뒤에 요청을 꺼내 보내고 판정 · 주인을 돌려준다

        static constexpr StateFormatDesc kStateFormat{ "HPLT" };

        explicit HousingPlotComponent( GameObject& owner );
        ~HousingPlotComponent() override;

        /** @brief 날 후보를 검증하고 고스트를 그 결과(스냅한 자리 · 초록 / 빨강)로 세웁니다. */
        HousingPlacementValidation previewPlacement( const HousingCandidate& candidate );
        /** @brief 고스트를 걷습니다. */
        void               clearPreview();
        HousingPlaceResult place( const HousingCandidate& candidate, uint32& outPlacementID );
        HousingPlaceResult remove( uint32 placementID );
        HousingPlaceResult move( uint32 placementID, const HousingTransform& rawTransform, HousingPlacementMode mode );
        FUNCTION( Category = "Edit", Exec )
        HousingPlaceResult undo();
        FUNCTION( Category = "Edit", Exec )
        HousingPlaceResult redo();
        /** @brief 부지를 차지합니다(값이 있으면 냅니다). 클라이언트는 서버에 요청하고 `Pending`, 서버 월드는 사람이 없어 `NotOwner` 입니다. */
        FUNCTION( Category = "Edit", Exec )
        HousingPlaceResult claim();
        /** @brief 다음 확장 단계를 사서 부지를 넓힙니다. */
        FUNCTION( Category = "Edit", Exec )
        HousingPlaceResult expand();
        /** @brief 방문을 받습니다. */
        FUNCTION( Category = "Visit", Exec )
        HousingPlaceResult openVisit();
        FUNCTION( Category = "Visit", Exec )
        HousingPlaceResult closeVisit();
        /** @brief 남의 부지를 방문합니다. 네트워크 클라이언트만 뜻이 있고(`Pending`) 그 밖에는 `NotOwner` 입니다. */
        HousingPlaceResult visit();
        /** @brief 혼자 하는 게임 · 서버에서 손님 @p guestID 의 방문을 받습니다. */
        HousingPlaceResult receiveGuest( uint64 guestID );
        FUNCTION( Watch = "Housing.OpenToVisitors", Tooltip = "1 when the target housing plot accepts visitors" )
        bool isOpenToVisitors() const { return _layout.isOpenToVisitors(); }
        FUNCTION( Watch = "Housing.VisitCount", Tooltip = "Visits counted on the target housing plot" )
        int32 getVisitCount() const { return _layout.getVisitCount(); }
        FUNCTION( Watch = "Housing.PlotSizeX", Tooltip = "Cells of the target housing plot along X, expansions included" )
        int32 getPlotSizeX() const { return _layout.getSizeX(); }
        FUNCTION( Watch = "Housing.PlotSizeZ", Tooltip = "Cells of the target housing plot along Z, expansions included" )
        int32 getPlotSizeZ() const { return _layout.getSizeZ(); }
        /** @brief 주인 주체입니다(`HousingOwnerID` — 서버 · 혼자 하는 게임). 클라이언트는 주체를 받지 않는다(`isOwnedLocally`). */
        uint64 getOwnerID() const { return _ownerID; }
        /** @brief 이 월드의 플레이어가 편집할 수 있는 부지면 true 입니다(네트워크 없음, 또는 서버가 내 것이라고 보낸 부지). */
        bool isOwnedLocally() const;
        /** @brief 답을 기다리는 요청 수입니다(클라이언트). */
        uint32         getPendingRequestCount() const { return _pendingRequestCount; }
        HousingNetRole getNetRole() const { return _netRole; }
        /** @brief 월드 자리를 부지 기준 XZ 로 바꿉니다. */
        float2 computeLocalPosition( const float3& worldPosition ) const;
        /** @brief 부지 원점(이 오브젝트 루트의 월드 자리)입니다. 루트가 없으면 0 입니다. */
        float3 getPlotOrigin() const;

        /** @brief 가구를 씁니다(`HousingFurnitureState::use`). 조명 상태 외에는 네트워크로 가지 않는다 — 클라이언트는 `ServerOnly` 다. */
        HousingUseResult use( uint32 placementID );
        /** @brief @p unixSeconds 까지 쌓인 방치 보상을 지갑에 받고 받은 양을 돌려줍니다(처음은 시각만 적고 0). 보관함을 `use` 하면 지금 시각으로 부른다. 클라이언트는 0 입니다. */
        int32 claimIdleReward( int64 unixSeconds );
        /** @brief 조종자 가방과 보관함 사이로 아이템을 옮깁니다. */
        HousingUseResult deposit( uint32 placementID, const hashed_string& itemID, int32 count );
        HousingUseResult withdraw( uint32 placementID, const hashed_string& itemID, int32 count );
        /** @brief 작업대 배치에서 그 작업대 이름의 레시피를 조종자 가방으로 만듭니다. */
        HousingUseResult craft( uint32 placementID, const hashed_string& recipeID );
        /**
         * @brief 여기 사는 입주 NPC 와 평판 활동 @p activityID 를 합니다(`talk` · `gift`). @p giftItemID 가 있으면 조종자 가방에서 하나를 씁니다.
         * @details 동료가 될 수 있는 NPC 는 활동 뒤에 파티 영입을 시도한다 — 호감 문턱은 파티 일원 데이터가 정한다.
         */
        HousingUseResult visitResident( const hashed_string& residentID, const hashed_string& activityID, const hashed_string& giftItemID );
        /** @brief 지금 사는 입주 NPC 수입니다. */
        FUNCTION( Watch = "Housing.ResidentCount", Tooltip = "Residents living on the target housing plot" )
        uint32 getResidentCount() const;
        /** @brief 켜 둔 조명 수입니다. */
        FUNCTION( Watch = "Housing.LitCount", Tooltip = "Lights switched on on the target housing plot" )
        uint32 getLitCount() const;
        FUNCTION( Watch = "Housing.SeatPlacement", Tooltip = "Placement id of the seat in use on the target housing plot (0 none)" )
        uint32 getSeatPlacement() const { return _furnitureState.getSeatPlacement(); }
        FUNCTION( Watch = "Housing.RestedDays", Tooltip = "Days left of the rest bonus from a bed on the target housing plot" )
        int32 getRestedDays() const;
        FUNCTION( Watch = "Housing.StoredItemCount", Tooltip = "Items held by the storage furniture of the target housing plot" )
        int32 getStoredItemCount() const { return _furnitureState.getStoredItemCount(); }
        FUNCTION( Watch = "Housing.LastUse", Tooltip = "Result of the target housing plot's last furniture use" )
        HousingUseResult getLastUse() const { return _lastUse; }

        const HousingLayout& getLayout() const { return _layout; }
        FUNCTION( Watch = "Housing.Funds", Tooltip = "Balance of the target housing plot's wallet" )
        int64 getFunds() const;
        FUNCTION( Watch = "Housing.PlacementCount", Tooltip = "Placements on the target housing plot" )
        uint32 getPlacementCount() const { return static_cast<uint32>( _layout.getPlacements().size() ); }
        /** @brief 지금 서 있는 부품 뷰 수입니다(고스트 제외). 배치 수와 같아야 한다 — 다시 세우기의 중복 · 누락을 시나리오가 본다. */
        FUNCTION( Watch = "Housing.ViewCount", Tooltip = "Part objects standing for the target housing plot" )
        uint32 getViewCount() const;
        FUNCTION( Watch = "Housing.DecorScore", Tooltip = "Sum of the decor values of the parts placed on the target housing plot" )
        int32 getDecorScore() const { return _layout.computeDecorScore(); }
        FUNCTION( Watch = "Housing.RoomCount", Tooltip = "Rooms closed by walls on the target housing plot" )
        uint32 getRoomCount() const;
        FUNCTION( Watch = "Housing.BedroomCount", Tooltip = "Closed rooms with a bed on the target housing plot" )
        uint32 getBedroomCount() const;
        FUNCTION( Watch = "Housing.BestRoomDecor", Tooltip = "Highest decor score of a closed room on the target housing plot" )
        int32 getBestRoomDecor() const;
        FUNCTION( Watch = "Housing.LastResult", Tooltip = "Result of the target housing plot's last preview or edit" )
        HousingPlaceResult getLastResult() const { return _lastResult; }
        /** @brief 고스트가 서 있고 놓을 수 있는 자리면 true 입니다. */
        FUNCTION( Watch = "Housing.GhostPlaceable", Tooltip = "1 when the target housing plot's ghost stands where the part can go" )
        bool isGhostPlaceable() const { return _bGhostShown == SW_TRUE && _ghostCheck._result == HousingPlaceResult::Ok; }
        FUNCTION( Watch = "Housing.LandBound", Tooltip = "1 when the target housing plot claimed its cells on the shared land" )
        bool hasClaimedLand() const { return _layout.hasClaimedLand(); }

        const HousingPlotDesc& getSettings() const { return _settings; }
        /**
         * @brief 부지의 월드 틀(원점 · 칸 한 변)을 읽습니다 — 에디터 뷰포트의 부지 경계 그리기가 씁니다(플레이 전에도).
         * @details 연 부지는 들고 있는 카탈로그, 열지 않은 부지는 카탈로그 에셋을 얻어 칸 크기를 읽는다. 루트 장면 컴포넌트나 카탈로그가 없으면 false 다(맵 검사가 까닭을 알린다).
         */
        [[nodiscard]] bool tryGetPlotGrid( float3& outOrigin, float32& outCellSize ) const;
        // ---- 저작 값 읽기(맵 검사 — 개발 기능 DLL 의 데이터 검증 등록이 읽는다) ----
        const AssetRef<HousingPartCatalog>& getPartCatalogRef() const { return _partCatalog; }
        /** @brief 고스트 프리팹 둘(놓을 수 있음 · 없음)이 모두 정해졌으면 true 입니다. */
        bool hasGhostPrefabs() const { return _ghostPlaceablePrefab.empty() == false && _ghostBlockedPrefab.empty() == false; }
        void onEndPlay() override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateGame( GameSeconds /*frameTime*/ ) override {}
        void               onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        void               onViewsDespawned() override;
        bool               hasPendingSpawn() const override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 배치 하나가 지금 보이는 것(부품 · 변환 · 켬)입니다. 하나라도 바뀌면 다시 세운다. 놓인 배치는 부품 id 가 비지 않아 빈 값(`PartVisualSettings{}`)이 "없음" 이다. */
        struct PartVisualSettings
        {
            hashed_string    _partID{};
            HousingTransform _transform{};
            uint32           _placementID{ 0 }; ///< 슬롯은 다시 쓰이므로 모습에 배치 id 를 둔다 — 같은 부품을 같은 자리에 다시 놓아도 새 배치의 오브젝트(이름 · 스폰 열쇠)로 바뀐다
            bool             _bSwitchedOn{ false };

            bool operator==( const PartVisualSettings& other ) const
            {
                const bool bSamePlacement = _placementID == other._placementID && _partID == other._partID;
                return bSamePlacement && _transform == other._transform && _bSwitchedOn == other._bSwitchedOn;
            }
        };

        /**
         * @brief 지금 선 배치마다 뷰 슬롯을 정합니다(`_listPlacementViewSlot`). 쓰던 슬롯은 잇고, 사라진 배치의 슬롯은 새 배치가 다시 씁니다.
         * @details 배치 id 를 슬롯 번호로 쓰면 슬롯 배열이 지금까지 놓은 총 수만큼 자라고, 저장본 · 서버가 적은 큰 id 하나가 그만큼을 한 번에 잡게 한다.
         */
        void assignViewSlots();

        /** @brief 판의 날짜입니다. 판 상태가 없으면 값이 없습니다. */
        optional<int32> findToday() const;
        /** @brief 조종자 파티의 일원을 보고 지금 사는 입주 NPC 를 셈합니다. */
        void computeResidents( vector<const HousingResidentDef*>& outListResident ) const;

        /** @brief 가구 일의 결과를 남기고 뷰 맞추기를 잡습니다. */
        HousingUseResult finishUse( HousingUseResult result );

        /** @brief 결과를 남기고 뷰 맞추기를 잡습니다. */
        HousingPlaceResult finishEdit( HousingPlaceResult result );
        /** @brief 편집 하나를 냅니다. 클라이언트면 요청을 줄에 쌓고 `Pending` 이고, 아니면 바로 적용합니다(차지는 주인만 정한다). 새 배치 id 는 바로 놓았을 때만 @p outPlacementID 에 담긴다. */
        HousingPlaceResult applyEdit( const HousingEditRequest& request, uint32& outPlacementID );
        // ---- 세션(`HousingNetSessionComponent`)이 틱 뒤 게임 스레드에서 부른다 ----
        HousingNetPlotRef makeNetPlot();
        /** @brief 조종자(`_playerState`)의 열린 가방입니다. 없으면 nullptr — 재료가 드는 부품은 놓지 못합니다. */
        Inventory* findMaterialBag();
        /** @brief 쌓인 요청을 @p outListRequest 로 옮깁니다. */
        void takeOutgoingEdits( vector<HousingEditRequest>& outListRequest );
        /** @brief 서버의 판정 하나를 받습니다(마지막 결과 · 고스트를 맞춘다). */
        void receiveNetReply( HousingPlaceResult result );
        /** @brief 보내지 못한 요청 하나를 잊습니다. */
        void abandonNetRequest();
        /** @brief 쌓였거나 답을 기다리는 요청을 모두 버립니다(서버와 끊겼거나 세션이 닫혔다 — 답이 오지 않는다). */
        void abandonNetRequests();
        void setReplicatedOwner( HousingPlotOwner owner ) { _replicatedOwner = owner; }
        /** @brief 오브젝트 루트를 부지 변환(자리 · 요)에 둡니다. */
        void placeObject( GameObject& object, const HousingTransform& transform ) const;
        /** @brief 배치 하나의 부품 프리팹을 세웁니다. 세우지 못하면 오류를 남기고 빈 핸들이다(다음에 다시 맞출 때 `respawnMissing` 이 다시 세운다). */
        GameObjectHandle spawnPart( GameObjectManager& manager, uint32 placementID, const PartVisualSettings& look );
        void             syncGhost( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Housing", DisplayName = "Plot", Tooltip = "Plot id, size in cells, levels, history and free placement" )
        HousingPlotDesc _settings{};

        PROPERTY( Category = "Housing", DisplayName = "Part Catalog", Tooltip = "*.housingparts.xml with the parts this plot can place" )
        AssetRef<HousingPartCatalog> _partCatalog;

        PROPERTY( Category = "Housing", DisplayName = "Starting Funds", Min = 0, Tooltip = "Balance of the catalog currency when the plot opens" )
        int32 _startingFunds{ 0 };

        PROPERTY( Category = "Housing", DisplayName = "Ghost Placeable Prefab", Tooltip = "Unit box (1 m, base at y 0) shown where a part can go" )
        AssetRef<PrefabAsset> _ghostPlaceablePrefab;

        PROPERTY( Category = "Housing", DisplayName = "Ghost Blocked Prefab", Tooltip = "Unit box (1 m, base at y 0) shown where a part cannot go" )
        AssetRef<PrefabAsset> _ghostBlockedPrefab;

        PROPERTY( Category = "Housing", DisplayName = "Recipes", Tooltip = "*.recipes.xml the plot's workbenches craft from (needed once a workbench is used)" )
        AssetRef<RecipeCatalog> _recipeCatalog{};

        BoundAssetRef<HousingPartCatalog> _pCatalog;
        BoundAssetRef<RecipeCatalog>      _pRecipes;
        PROPERTY( CustomState )
        HousingFurnitureState _furnitureState;
        PROPERTY( Transient )
        HousingUseResult _lastUse;
        PROPERTY( CustomState )
        HousingLayout _layout;
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 레이아웃이 주소를 빌린다 — 읽기는 제자리에 대입해 주소가 그대로다
        PROPERTY( RuntimeState )
        PeriodicProgress _idleProgress{}; ///< 방치 보상을 마지막으로 받은 시각(서버 · 혼자 하는 게임의 시계)
        PROPERTY( Transient )
        SimulationViewSync<PartVisualSettings> _partViews; ///< 뷰 슬롯 → 부품 뷰. 슬롯 수는 함께 선 배치의 최대 수다
        PROPERTY( Transient )
        vector<uint32> _listViewPlacementID{}; ///< 뷰 슬롯 → 그 슬롯을 쓰는 배치 id(0 이면 빈 슬롯)
        PROPERTY( Transient )
        vector<uint32> _listViewOrder{}; ///< 쓰는 슬롯을 배치 id 순으로 줄 세운 것(플러시 그릇)
        PROPERTY( Transient )
        vector<uint32> _listPlacementViewSlot{}; ///< 레이아웃의 배치 순서 → 뷰 슬롯(플러시 그릇)
        PROPERTY( Transient )
        HousingCandidate _ghostCandidate;
        PROPERTY( Transient )
        HousingPlacementValidation _ghostCheck;
        PROPERTY( Transient )
        GameObjectHandle _ghost;
        PROPERTY( Transient )
        EventBuffer<HousingEditRequest> _outgoingEditBuffer; ///< 클라이언트 — 세션이 다음 틱 뒤에 보낼 요청
        PROPERTY( Transient )
        uint32 _viewRevision; ///< 뷰가 맞춘 레이아웃 판
        PROPERTY( Transient )
        uint32 _pendingRequestCount; ///< 클라이언트 — 보냈거나 쌓였고 아직 답이 없는 요청
        PROPERTY( Transient )
        HousingPlaceResult _lastResult;
        PROPERTY( CustomState )
        uint64 _ownerID; ///< 주인 주체(`HousingOwnerID`) — 서버 · 혼자 하는 게임이 쓰고 세이브에 싣는다
        PROPERTY( Transient )
        HousingPlotOwner _replicatedOwner; ///< 클라이언트 — 서버가 마지막으로 보낸 주인
        PROPERTY( Transient )
        HousingNetRole _netRole;
        PROPERTY( Transient )
        uint8 _bGhostShown : 1; ///< 미리보기를 켰다
        PROPERTY( Transient )
        uint8                  _bGhostDirty : 1; ///< 고스트를 다시 세울 차례다
        [[maybe_unused]] uint8 _reserved    : 6;
    };
} // namespace sw
