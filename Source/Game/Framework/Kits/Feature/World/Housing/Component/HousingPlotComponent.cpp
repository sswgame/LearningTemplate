#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingPlotComponent.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Kits/Feature/World/Housing/Component/HousingNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Reputation/ReputationComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 배치 · 지갑을 모든 게임의 상태 스냅샷에 싣고, 저장 전에 부품 뷰 · 고스트를 걷는다(게임마다 올리지 않는다). */
        const StatefulComponentAutoRegister<HousingPlotComponent> s_housingPlotComponentStateRegistration{ "HousingPlotComponent" };
    } // namespace

    HousingPlotComponent::HousingPlotComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pCatalog{}
        , _pRecipes{}
        , _furnitureState{}
        , _lastUse{ HousingUseResult::Ok }
        , _layout{}
        , _partViews{}
        , _ghostCandidate{}
        , _ghostCheck{}
        , _ghost{}
        , _outgoingEditBuffer{}
        , _viewRevision{ 0 }
        , _pendingRequestCount{ 0 }
        , _lastResult{ HousingPlaceResult::Ok }
        , _ownerID{ HousingOwnerID::kNone }
        , _replicatedOwner{ HousingPlotOwner::None }
        , _netRole{ HousingNetRole::Standalone }
        , _bGhostShown{ SW_FALSE }
        , _bGhostDirty{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    HousingPlotComponent::~HousingPlotComponent() = default;

    bool HousingPlotComponent::startGame()
    {
        const GameObject& owner = getOwner();
        if ( owner.getPrimarySceneComponent() == nullptr )
        {
            SW_LOG_ERROR_ID( "HousingPlot.PlotNeedsSceneComponent", "Housing plot '%#': the plot object needs a scene component - its position is the plot origin", _settings._plotID.c_str() );
            return false;
        }
        if ( _ghostPlaceablePrefab.empty() || _ghostBlockedPrefab.empty() )
        {
            SW_LOG_ERROR_ID( "HousingPlot.GhostPrefabMissing", "Housing plot '%#': both ghost prefabs are required - the plot cannot open", _settings._plotID.c_str() );
            return false;
        }
        if ( _settings.isExpansionOrdered() == false )
        {
            SW_LOG_ERROR_ID( "HousingPlot.ExpansionNotGrowing", "Housing plot '%#': every expansion step must be larger than the one before it", _settings._plotID.c_str() );
            return false;
        }
        if ( acquireRequired( _partCatalog.path(), _pCatalog ) == false )
            return false;
        // 네트워크 월드면 같은 씬의 세션이 요청 · 방송을 맡는다 — 없으면 클라이언트 편집이 어디에도 가지 않고 서버 편집이 방송되지 않는다(조용히 혼자 돌지 않는다).
        const SceneNetContext* pLink = SceneNetContextSubsystem::findBoundFor( *this );
        _netRole                     = HousingNetRole::Standalone;
        if ( pLink != nullptr )
        {
            const GameObjectManager* pManager = findManager();
            if ( pManager == nullptr || pManager->getComponentRegistry().getAll<HousingNetSessionComponent>().empty() )
            {
                SW_LOG_ERROR_ID( "HousingPlot.NetSessionMissing", "Housing plot '%#': this world is networked but the scene has no HousingNetSessionComponent - the plot cannot open",
                                 _settings._plotID.c_str() );
                return false;
            }
            _netRole = pLink->_role == NetPeerRole::Server ? HousingNetRole::Server : HousingNetRole::Client;
        }
        _outgoingEditBuffer.clear();
        _pendingRequestCount = 0;
        _replicatedOwner     = HousingPlotOwner::None;
        if ( _recipeCatalog.empty() == false && acquireRequired( _recipeCatalog.path(), _pRecipes ) == false )
            return false;
        _layout.initialize( _settings, *_pCatalog, _wallet );
        _furnitureState.clear();
        _lastUse = HousingUseResult::Ok;
        // 판 상태(같은 오브젝트의 GameStateComponent)가 있으면 그 공유 땅에서 부지를 차지한다 — 밭 · 도시 · 전장 키트와 한 맵의 칸을 나눈다.
        // 판 상태가 없는 씬은 단독 부지다(땅이 없는 게임 — 선택 연동이지 빠진 필수 값이 아니다).
        GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState != nullptr && pState->isInitialized() == false )
        {
            SW_LOG_ERROR_ID( "HousingPlot.SessionStateNotOpen", "Housing plot '%#': the session state on this object is not open yet - put the plot after it so the plot can claim the shared land",
                             _settings._plotID.c_str() );
            return false;
        }
        if ( pState != nullptr && pState->getLand().isInitialized() )
        {
            LandRegistry& land = pState->getLand();
            if ( MathUtil::isNearlyEqual( land.getCellSize(), _pCatalog->getRoot()._cellSize ) == false )
            {
                SW_LOG_ERROR_ID( "HousingPlot.LandCellSizeMismatch", "Housing plot '%#': the shared land cell (%#) and the catalog cell (%#) differ - the plot cannot claim land", _settings._plotID.c_str(),
                                 land.getCellSize(), _pCatalog->getRoot()._cellSize );
                return false;
            }
            if ( _layout.claimLand( land, land.computeCell( AbsolutePosition{ getOwner().getManager()->getWorldOrigin().toAbsolute( getPlotOrigin() ) } ) ) == false )
                return false;
        }
        _wallet.clear();
        _wallet.setBalance( _pCatalog->getRoot()._currency, _startingFunds );
        _idleProgress = PeriodicProgress{};
        _lastResult   = HousingPlaceResult::Ok;
        return true;
    }

    void HousingPlotComponent::onEndPlay()
    {
        _layout.releaseLand(); // 판 상태가 같은 오브젝트에서 먼저 닫혀도 땅 칸만 비운다(땅 리비전은 다음 판이 다시 칠한다)
        GameModeComponent::onEndPlay();
    }

    void HousingPlotComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isReading() && _pCatalog != nullptr )
            _layout.relinkCatalog( *_pCatalog ); // 다시 읽힌 카탈로그면 새 판으로 읽는다
        uint64 owner = _ownerID;
        io.value( owner );
        io.value( _layout ); // 지갑은 상태 칸이라 `reflectedAs` 가 먼저 읽었다
        if ( io.isOk() == false )
            return;
        _furnitureState.serializeFurniture( io, _layout, game::findSubsystem<const ItemCatalog>() );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 세션 주체(계정 없는 연결)는 그 세션에만 뜻이 있다 — 지금 주인이 아니면 잇지 않는다(불러온 판에서 아무도 열지 못하는 부지가 된다).
        _ownerID = HousingOwnerID::isPersistent( owner ) || owner == _ownerID ? owner : HousingOwnerID::kNone;
    }

    int64 HousingPlotComponent::getFunds() const
    {
        return _pCatalog != nullptr ? _wallet.getBalance( _pCatalog->getRoot()._currency ) : 0;
    }

    uint32 HousingPlotComponent::getViewCount() const
    {
        const GameObjectManager* pManager = findManager();
        uint32                   count    = 0;
        for ( const SimulationViewSync<PartVisualSettings>::Slot& slot : _partViews.getSlots() )
        {
            if ( pManager != nullptr && pManager->resolveGameObject( slot._object ) != nullptr )
                ++count;
        }
        return count;
    }

    uint32 HousingPlotComponent::getRoomCount() const
    {
        vector<HousingRoom> listRoom;
        _layout.computeRooms( listRoom );
        return static_cast<uint32>( listRoom.size() );
    }

    uint32 HousingPlotComponent::getBedroomCount() const
    {
        vector<HousingRoom> listRoom;
        _layout.computeRooms( listRoom );
        return static_cast<uint32>( ContainerUtil::countIf( listRoom, []( const HousingRoom& room )
        { return room.hasFunction( HousingFurnitureFunction::Bed ); } ) );
    }

    int32 HousingPlotComponent::getBestRoomDecor() const
    {
        vector<HousingRoom> listRoom;
        _layout.computeRooms( listRoom );
        int32 best = 0;
        for ( const HousingRoom& room : listRoom )
        {
            best = MathUtil::max( best, room._decor );
        }
        return best;
    }

    // ------------------------------------------------------------------------------
    // 가구
    // ------------------------------------------------------------------------------
    optional<int32> HousingPlotComponent::findToday() const
    {
        const GameStateComponent* pState = GameStateComponent::findOnOwner( *this );
        if ( pState == nullptr || pState->isInitialized() == false )
            return nullopt;
        return pState->getClock().getDay();
    }

    HousingUseResult HousingPlotComponent::finishUse( HousingUseResult result )
    {
        _lastUse = result;
        scheduleFlush();
        return result;
    }

    HousingUseResult HousingPlotComponent::use( uint32 placementID )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishUse( HousingUseResult::ServerOnly );
        const optional<int32> today = findToday();
        if ( today.has_value() == false )
        {
            SW_LOG_ERROR_ID( "HousingPlot.UseNeedsSessionState", "Housing plot '%#': using furniture needs an open session state on this object - its clock dates the rest bonus",
                             _settings._plotID.c_str() );
            return finishUse( HousingUseResult::Refused );
        }
        const HousingUseResult result = _furnitureState.use( _layout, placementID, *today );
        // 보관함을 열면 그동안 쌓인 방치 보상을 지갑에 받는다(처음 열면 시각만 적는다).
        const HousingPlacement* pPlacement = result == HousingUseResult::Ok ? _layout.findPlacement( placementID ) : nullptr;
        const HousingPartDef*   pPart      = pPlacement != nullptr ? _pCatalog->findPart( pPlacement->_partID ) : nullptr;
        if ( pPart != nullptr && pPart->_function == HousingFurnitureFunction::Storage )
            (void)claimIdleReward( DeterministicRunUtil::nowUnixMilliseconds().toSeconds() ); // 받은 양은 지갑에 남는다
        return finishUse( result );
    }

    int32 HousingPlotComponent::claimIdleReward( int64 unixSeconds )
    {
        if ( _netRole == HousingNetRole::Client || _pCatalog == nullptr )
            return 0;
        const HousingPartCatalogRootDef& root = _pCatalog->getRoot();
        PeriodicProgressRules            rules;
        rules._idlePerHour  = root._idlePerHour;
        rules._idleCapHours = root._idleCapHours;
        const int32 amount  = _idleProgress.claimIdle( rules, unixSeconds );
        if ( amount > 0 )
            _wallet.add( root._currency, amount );
        return amount;
    }

    void HousingPlotComponent::computeResidents( vector<const HousingResidentDef*>& outListResident ) const
    {
        vector<hashed_string> listPetID;
        const PartyComponent* pParty = findOnPlayerState<PartyComponent>();
        if ( pParty != nullptr )
        {
            for ( const PartyMember& member : pParty->getMembers() )
            {
                listPetID.push_back( member._id );
            }
        }
        _layout.computeResidents( listPetID, outListResident );
    }

    HousingUseResult HousingPlotComponent::visitResident( const hashed_string& residentID, const hashed_string& activityID, const hashed_string& giftItemID )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishUse( HousingUseResult::ServerOnly );
        vector<const HousingResidentDef*> listResident;
        computeResidents( listResident );
        const HousingResidentDef* pResident = nullptr;
        for ( const HousingResidentDef* pLiving : listResident )
        {
            if ( pLiving->_id == residentID )
                pResident = pLiving;
        }
        if ( pResident == nullptr )
            return finishUse( HousingUseResult::NotResident );
        ReputationComponent*  pReputation = findOnPlayerState<ReputationComponent>();
        const optional<int32> today       = findToday();
        const bool            bOpen       = pReputation != nullptr && pReputation->isOpen();
        if ( bOpen == false || today.has_value() == false )
            return finishUse( HousingUseResult::Refused );
        ReputationState& reputation = pReputation->requireReputation();
        if ( reputation.canPerform( residentID, activityID, *today ) != BondResult::Ok )
            return finishUse( HousingUseResult::Refused );
        const ItemDef* pGift       = nullptr;
        int32          giftQuality = 0;
        if ( giftItemID.empty() == false )
        {
            Inventory* const      pBag     = findMaterialBag();
            const optional<int32> giftSlot = pBag != nullptr ? reputation.findGiftSlot( residentID, activityID, *today, *pBag, giftItemID ) : nullopt; // 취향 점수를 가장 많이 받는 묶음 가운데 품질이 가장 낮은 것
            if ( giftSlot.has_value() == false )
                return finishUse( HousingUseResult::Refused );
            pGift       = pBag->getCatalog().find( giftItemID );
            giftQuality = pBag->takeFromSlot( *giftSlot, 1 )._quality;
        }
        (void)reputation.perform( residentID, activityID, *today, pGift, giftQuality ); // 위에서 Ok 를 확인했다
        const int32 restBonus = getRestedDays() > 0 ? _pCatalog->getRoot()._restAffinity : 0;
        if ( restBonus != 0 )
            (void)reputation.changeValue( residentID, restBonus ); // 범위에 잘린 양은 쓰지 않는다
        PartyComponent* pParty    = findOnPlayerState<PartyComponent>();
        const bool      bJoinable = pResident->_bCompanion && pParty != nullptr;
        if ( bJoinable && pParty->findMember( residentID ) == nullptr )
            (void)pParty->recruit( residentID ); // 호감이 모자라면 거절이 정상이다
        return finishUse( HousingUseResult::Ok );
    }

    uint32 HousingPlotComponent::getResidentCount() const
    {
        vector<const HousingResidentDef*> listResident;
        computeResidents( listResident );
        return static_cast<uint32>( listResident.size() );
    }

    HousingUseResult HousingPlotComponent::deposit( uint32 placementID, const hashed_string& itemID, int32 count )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishUse( HousingUseResult::ServerOnly );
        Inventory* const         pBag   = findMaterialBag();
        const ItemCatalog* const pItems = game::findSubsystem<const ItemCatalog>();
        if ( pBag == nullptr || pItems == nullptr )
            return finishUse( HousingUseResult::Refused );
        return finishUse( _furnitureState.deposit( _layout, *pItems, placementID, *pBag, itemID, count ) );
    }

    HousingUseResult HousingPlotComponent::withdraw( uint32 placementID, const hashed_string& itemID, int32 count )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishUse( HousingUseResult::ServerOnly );
        Inventory* const pBag = findMaterialBag();
        if ( pBag == nullptr )
            return finishUse( HousingUseResult::Refused );
        return finishUse( _furnitureState.withdraw( _layout, placementID, *pBag, itemID, count ) );
    }

    HousingUseResult HousingPlotComponent::craft( uint32 placementID, const hashed_string& recipeID )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishUse( HousingUseResult::ServerOnly );
        const HousingPlacement* pPlacement = _layout.findPlacement( placementID );
        if ( pPlacement == nullptr )
            return finishUse( HousingUseResult::UnknownPlacement );
        const HousingPartDef* pPart = _pCatalog->findPart( pPlacement->_partID );
        if ( pPart == nullptr || pPart->_function != HousingFurnitureFunction::Workbench )
            return finishUse( HousingUseResult::NotFurniture );
        Inventory* const pBag = findMaterialBag();
        if ( pBag == nullptr || _pRecipes == nullptr )
            return finishUse( HousingUseResult::Refused );
        // 작업대에는 제작 숙련이 없다 — 숙련을 요구하는 레시피는 여기서 만들지 못한다.
        const CraftResult result = Crafter{ *_pRecipes }.craft( recipeID, *pBag, pPart->_station, 0, 1 );
        return finishUse( result == CraftResult::Ok ? HousingUseResult::Ok : HousingUseResult::Refused );
    }

    uint32 HousingPlotComponent::getLitCount() const
    {
        return static_cast<uint32>( ContainerUtil::countIf( _layout.getPlacements(), []( const HousingPlacement& placement )
        { return placement._bSwitchedOn; } ) );
    }

    int32 HousingPlotComponent::getRestedDays() const
    {
        const optional<int32> today = findToday();
        return today.has_value() ? _furnitureState.getRestedDays( *today ) : 0;
    }

    float3 HousingPlotComponent::getPlotOrigin() const
    {
        const SceneComponent* pRoot = findOwnerScene();
        return pRoot != nullptr ? pRoot->getWorldPosition() : float3{ 0.0f, 0.0f, 0.0f }; // 열린 부지는 startGame 이 루트를 확인했다
    }

    bool HousingPlotComponent::tryGetPlotGrid( float3& outOrigin, float32& outCellSize ) const
    {
        const GameObject& owner = getOwner();
        if ( owner.getPrimarySceneComponent() == nullptr )
            return false;
        // 열기 전(에디터 그리기)에는 파일의 판이다.
        const shared_ptr<const HousingPartCatalog> pCatalog = _pCatalog != nullptr || _partCatalog.empty() ? _pCatalog.snapshot() : _partCatalog.acquire().snapshot();
        if ( pCatalog == nullptr )
            return false;
        outOrigin   = getPlotOrigin();
        outCellSize = pCatalog->getRoot()._cellSize;
        return true;
    }

    float2 HousingPlotComponent::computeLocalPosition( const float3& worldPosition ) const
    {
        const float3 origin = getPlotOrigin();
        return float2{ worldPosition._x - origin._x, worldPosition._z - origin._z };
    }

    // ------------------------------------------------------------------------------
    // 편집
    // ------------------------------------------------------------------------------
    HousingPlacementValidation HousingPlotComponent::previewPlacement( const HousingCandidate& candidate )
    {
        _layout.bindMaterialBag( findMaterialBag() );
        const HousingPlacementValidation check = _layout.evaluate( candidate );
        // 고스트 뷰는 부품 · 스냅한 변환 · 놓을 수 있는지만 쓴다. 조준이 같은 칸에 머무는 프레임마다 지우고 다시 세우지 않는다.
        const bool bSameView = _bGhostShown == SW_TRUE && _ghostCandidate._partID == candidate._partID && _ghostCheck._transform == check._transform && ( _ghostCheck._result == HousingPlaceResult::Ok ) == ( check._result == HousingPlaceResult::Ok );
        _ghostCandidate      = candidate;
        _ghostCheck          = check;
        _lastResult          = check._result;
        _bGhostShown         = SW_TRUE;
        if ( bSameView == false )
        {
            _bGhostDirty = SW_TRUE;
            scheduleFlush();
        }
        return _ghostCheck;
    }

    void HousingPlotComponent::clearPreview()
    {
        _bGhostShown = SW_FALSE;
        _bGhostDirty = SW_TRUE;
        scheduleFlush();
    }

    HousingPlaceResult HousingPlotComponent::finishEdit( HousingPlaceResult result )
    {
        _lastResult = result;
        if ( _bGhostShown == SW_TRUE )
        {
            _ghostCheck  = _layout.evaluate( _ghostCandidate ); // 놓은 뒤 같은 자리는 이제 겹친다 — 고스트도 새 까닭을 보인다
            _bGhostDirty = SW_TRUE;
        }
        scheduleFlush();
        return result;
    }

    HousingPlaceResult HousingPlotComponent::applyEdit( const HousingEditRequest& request, uint32& outPlacementID )
    {
        outPlacementID = 0;
        if ( _netRole == HousingNetRole::Client )
        {
            _outgoingEditBuffer.push( request ); // 새 id 는 서버가 정한다 — 방송된 상태로 온다
            ++_pendingRequestCount;
            _lastResult = HousingPlaceResult::Pending;
            return _lastResult;
        }
        _layout.bindMaterialBag( findMaterialBag() );
        if ( request._op == HousingEditOp::Visit )
            return finishEdit( HousingPlaceResult::NotOwner ); // 남의 부지를 찾아가는 것은 네트워크 클라이언트뿐이다
        if ( request._op != HousingEditOp::Claim )
        {
            const bool bNotBought = _netRole == HousingNetRole::Standalone && isOwnedLocally() == false;
            return finishEdit( bNotBought ? HousingPlaceResult::NotOwner : request.applyTo( _layout, outPlacementID ) );
        }
        if ( _netRole != HousingNetRole::Standalone )
            return finishEdit( HousingPlaceResult::NotOwner );
        const HousingPlaceResult result = _ownerID == HousingOwnerID::kNone ? _layout.buyPlot() : HousingPlaceResult::Ok;
        if ( result == HousingPlaceResult::Ok )
            _ownerID = HousingOwnerID::kLocal; // 로컬 주체 — 세이브에 실린다
        return finishEdit( result );
    }

    HousingPlaceResult HousingPlotComponent::openVisit()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::OpenVisit, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::closeVisit()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::CloseVisit, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::visit()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::Visit, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::receiveGuest( uint64 guestID )
    {
        if ( _netRole == HousingNetRole::Client )
            return finishEdit( HousingPlaceResult::NotOwner ); // 방문은 서버가 센다
        return finishEdit( guestID == _ownerID ? HousingPlaceResult::Ok : _layout.visit( guestID ) );
    }

    HousingPlaceResult HousingPlotComponent::expand()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::Expand, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::place( const HousingCandidate& candidate, uint32& outPlacementID )
    {
        HousingEditRequest request;
        request._op        = HousingEditOp::Place;
        request._candidate = candidate;
        return applyEdit( request, outPlacementID );
    }

    HousingPlaceResult HousingPlotComponent::remove( uint32 placementID )
    {
        HousingEditRequest request;
        request._op          = HousingEditOp::Remove;
        request._placementID = placementID;
        uint32 unusedID      = 0;
        return applyEdit( request, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::move( uint32 placementID, const HousingTransform& rawTransform, HousingPlacementMode mode )
    {
        HousingEditRequest request;
        request._op                   = HousingEditOp::Move;
        request._placementID          = placementID;
        request._candidate._transform = rawTransform;
        request._candidate._mode      = mode;
        uint32 unusedID               = 0;
        return applyEdit( request, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::undo()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::Undo, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::redo()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::Redo, {}, 0 }, unusedID );
    }

    HousingPlaceResult HousingPlotComponent::claim()
    {
        uint32 unusedID = 0;
        return applyEdit( HousingEditRequest{ HousingEditOp::Claim, {}, 0 }, unusedID );
    }

    bool HousingPlotComponent::isOwnedLocally() const
    {
        switch ( _netRole )
        {
            case HousingNetRole::Standalone:
                return _settings._price == 0 || _ownerID != HousingOwnerID::kNone; // 값이 있는 부지는 산 뒤에 짓는다
            case HousingNetRole::Client:
                return _replicatedOwner == HousingPlotOwner::Self;
            case HousingNetRole::Server:
                return false; // 서버 월드에는 플레이어가 없다 — 주인은 연결이다
        }
        return false;
    }

    // ------------------------------------------------------------------------------
    // 네트워크 세션(틱 뒤 게임 스레드)
    // ------------------------------------------------------------------------------
    HousingNetPlotRef HousingPlotComponent::makeNetPlot()
    {
        _layout.bindMaterialBag( findMaterialBag() ); // 서버의 판정 · 방송은 이 월드의 가방을 쓴다
        HousingNetPlotRef plot;
        plot._pLayout = &_layout;
        plot._pWallet = &_wallet;
        plot._pOwner  = &_ownerID;
        plot._origin  = AbsolutePosition{ getOwner().getManager()->getWorldOrigin().toAbsolute( getPlotOrigin() ) };
        return plot;
    }

    Inventory* HousingPlotComponent::findMaterialBag()
    {
        InventoryComponent* pInventory = findOnPlayerState<InventoryComponent>();
        return pInventory != nullptr && pInventory->isOpen() ? &pInventory->requireInventory() : nullptr;
    }

    void HousingPlotComponent::takeOutgoingEdits( vector<HousingEditRequest>& outListRequest )
    {
        _outgoingEditBuffer.takeAll( outListRequest );
    }

    void HousingPlotComponent::receiveNetReply( HousingPlaceResult result )
    {
        _pendingRequestCount = _pendingRequestCount > 0 ? _pendingRequestCount - 1 : 0;
        (void)finishEdit( result );
    }

    void HousingPlotComponent::abandonNetRequest()
    {
        _pendingRequestCount = _pendingRequestCount > 0 ? _pendingRequestCount - 1 : 0;
    }

    void HousingPlotComponent::abandonNetRequests()
    {
        _outgoingEditBuffer.clear();
        _pendingRequestCount = 0;
    }

    // ------------------------------------------------------------------------------
    // 뷰(틱 뒤 게임 스레드)
    // ------------------------------------------------------------------------------
    bool HousingPlotComponent::hasPendingSpawn() const
    {
        return _viewRevision != _layout.getRevision() || _bGhostDirty == SW_TRUE;
    }

    void HousingPlotComponent::onViewsDespawned()
    {
        // 베이스가 세운 것을 모두 지웠다 — 핸들만 비우고, 다음 플러시가 지금 배치와 미리보기대로 다시 세운다.
        _partViews.clear();
        _listViewPlacementID.clear();
        _ghost       = GameObjectHandle{};
        _bGhostDirty = _bGhostShown;
    }

    void HousingPlotComponent::onFlush( GameObjectManager& manager, bool bRespawnViews )
    {
        if ( bRespawnViews )
            onViewsDespawned();
        // 다시 맞출 때마다 사라졌거나 세우지 못한 뷰도 다시 세운다.
        _viewRevision = _layout.getRevision();
        _partViews.respawnMissing( manager );
        assignViewSlots();
        _partViews.beginCollect();
        const vector<HousingPlacement>& listPlacement = _layout.getPlacements();
        for ( size_t index = 0; index < listPlacement.size(); ++index )
        {
            const HousingPlacement& placement = listPlacement[index];
            _partViews.show( _listPlacementViewSlot[index], PartVisualSettings{ placement._partID, placement._transform, placement._placementID, placement._bSwitchedOn } );
        }
        _partViews.endCollect();
        _partViews.flush( [&manager]( GameObjectHandle& inoutHandle )
        { destroySpawned( manager, inoutHandle ); }, [this, &manager]( size_t /*slot*/, const PartVisualSettings& look )
        { return spawnPart( manager, look._placementID, look ); } );
        syncGhost( manager );
    }

    void HousingPlotComponent::assignViewSlots()
    {
        // 1. 사라진 배치의 슬롯을 놓고, 남은 슬롯을 배치 id 순으로 줄 세운다
        _listViewOrder.clear();
        for ( uint32 slot = 0; slot < static_cast<uint32>( _listViewPlacementID.size() ); ++slot )
        {
            uint32& placementID = _listViewPlacementID[slot];
            if ( placementID != 0 && _layout.findPlacement( placementID ) == nullptr )
                placementID = 0;
            if ( placementID != 0 )
                _listViewOrder.push_back( slot );
        }
        VectorUtil::sort( _listViewOrder, [this]( uint32 left, uint32 right )
        { return _listViewPlacementID[left] < _listViewPlacementID[right]; } );
        // 2. 배치(id 순)마다 쓰던 슬롯을 잇고, 새 배치는 빈 슬롯(없으면 끝에 하나 더)을 받는다. 남은 슬롯은 모두 선 배치의 것이라 같은 순서로 만난다.
        _listPlacementViewSlot.clear();
        size_t orderCursor = 0;
        uint32 freeSlot    = 0;
        for ( const HousingPlacement& placement : _layout.getPlacements() )
        {
            const bool bKept = orderCursor < _listViewOrder.size() && _listViewPlacementID[_listViewOrder[orderCursor]] == placement._placementID;
            if ( bKept )
            {
                _listPlacementViewSlot.push_back( _listViewOrder[orderCursor] );
                ++orderCursor;
                continue;
            }
            while ( freeSlot < _listViewPlacementID.size() && _listViewPlacementID[freeSlot] != 0 )
            {
                ++freeSlot;
            }
            if ( freeSlot == _listViewPlacementID.size() )
                _listViewPlacementID.push_back( 0 );
            _listViewPlacementID[freeSlot] = placement._placementID;
            _listPlacementViewSlot.push_back( freeSlot );
        }
    }

    void HousingPlotComponent::placeObject( GameObject& object, const HousingTransform& transform ) const
    {
        SceneComponent* pRoot = object.getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return;
        pRoot->setWorldPosition( getPlotOrigin() + _layout.computeLocalPosition( transform ) );
        pRoot->setLocalRotation( float3{ 0.0f, transform._yaw, 0.0f } );
    }

    GameObjectHandle HousingPlotComponent::spawnPart( GameObjectManager& manager, uint32 placementID, const PartVisualSettings& look )
    {
        const HousingPartDef*                    pPart = _pCatalog->findPart( look._partID );
        StringBuilder<constant::buffer::kMax256> nameBuilder;
        nameBuilder.appendFormat( "%#_Part%#", getOwner().getName().c_str(), placementID );
        const string          name     = nameBuilder.toString();
        const SpawnedChildKey orderKey = SpawnedChildKey::make( 0, placementID ); // 배치 id 는 다시 쓰지 않는 안정 정체다
        GameObject*           pObject  = nullptr;
        if ( pPart != nullptr )
        {
            const bool                   bLit   = look._bSwitchedOn && pPart->_switchedOnPrefabPath.empty() == false;
            const AssetRef<PrefabAsset>& prefab = bLit ? pPart->_switchedOnPrefabPath : pPart->_prefabPath;
            pObject                             = spawnPrefab( manager, prefab.path(), orderKey, name.c_str() );
        }
        if ( pObject == nullptr )
        {
            SW_LOG_ERROR_ID( "HousingPlot.PartPrefabNotSpawned", "Housing plot '%#': placement %# of part '%#' could not spawn its prefab", _settings._plotID.c_str(), placementID, look._partID.c_str() );
            return GameObjectHandle{};
        }
        placeObject( *pObject, look._transform );
        return pObject->getHandle();
    }

    void HousingPlotComponent::syncGhost( GameObjectManager& manager )
    {
        if ( _bGhostDirty == SW_FALSE )
            return;
        _bGhostDirty = SW_FALSE;
        destroySpawned( manager, _ghost );
        if ( _bGhostShown == SW_FALSE )
            return;
        const bool                               bPlaceable = _ghostCheck._result == HousingPlaceResult::Ok;
        StringBuilder<constant::buffer::kMax256> nameBuilder;
        nameBuilder.appendFormat( "%#_Ghost", getOwner().getName().c_str() );
        const string    name   = nameBuilder.toString();
        GameObject*     pGhost = spawnPrefab( manager, bPlaceable ? _ghostPlaceablePrefab.path() : _ghostBlockedPrefab.path(), SpawnedChildKey::make( 1, 0 ), name.c_str() );
        SceneComponent* pRoot  = pGhost != nullptr ? pGhost->getPrimarySceneComponent() : nullptr;
        if ( pRoot == nullptr )
        {
            SW_LOG_ERROR_ID( "HousingPlot.GhostPrefabNotSpawned", "Housing plot '%#': the ghost prefab could not spawn or has no scene component", _settings._plotID.c_str() );
            return;
        }
        _ghost = pGhost->getHandle();
        placeObject( *pGhost, _ghostCheck._transform );
        // 고스트 상자는 부품의 점유 상자 크기다(모르는 부품이면 한 칸). 요는 루트에 들어가 상자도 함께 돈다.
        const HousingPartDef* pPart    = _pCatalog->findPart( _ghostCandidate._partID );
        const float32         cellSize = _pCatalog->getRoot()._cellSize;
        const float3          size     = pPart != nullptr ? float3{ static_cast<float32>( pPart->_sizeX ) * cellSize, pPart->_height, static_cast<float32>( pPart->_sizeZ ) * cellSize }
                                                          : float3{ cellSize, cellSize, cellSize };
        pRoot->setLocalScale( size );
    }
} // namespace sw
