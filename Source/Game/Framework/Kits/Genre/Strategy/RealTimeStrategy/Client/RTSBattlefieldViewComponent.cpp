#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSBattlefieldViewComponent.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Client/RTSUnitViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/RTSGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"

namespace sw
{
    namespace
    {

        struct RTSBattlefieldViewComponentInternal
        {
            /** @name 모습 종류는 플레이어 번호(색 목록의 차례)이고, 그 뒤에 이 셋이 이 차례로 온다. */
            ///@{
            static constexpr int32 kNeutralLook    = 0; ///< 주인 없음
            static constexpr int32 kMineralLook    = 1;
            static constexpr int32 kGasLook        = 2;
            static constexpr int32 kFixedLookCount = 3;
            ///@}

            /**
             * @brief 해당 모습의 모델에 곱할 색입니다. 키트의 흰색과 회색 몸체가 팀 색(파랑, 빨강)으로, 자원은 광물이 하늘색, 가스가 초록색으로 보입니다. 선택하면 흰색 쪽으로 절반 섞습니다.
             * @details 건물과 일꾼을 어둡게, 밝게 나누던 일은 모델이 대신하므로 팀 색을 그대로 곱한다(곱하면 이미 어두워진다).
             */
            static SRGBColor computeLookColor( const SRGBColor& categoryColor, bool bSelected )
            {
                if ( bSelected == false )
                    return categoryColor;
                return SRGBColor{ 0.5f + categoryColor._r * 0.5f, 0.5f + categoryColor._g * 0.5f, 0.5f + categoryColor._b * 0.5f, 1.0f };
            }
        };
    } // namespace

    RTSBattlefieldViewComponent::RTSBattlefieldViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&RTSBattlefieldViewComponent::updateViews>() )
        , _pUnitModelCatalog{}
        , _shownUnitModels{}
        , _unitModels{}
        , _unitViewPool{}
        , _unitViews{}
        , _listCliff{}
        , _tintCache{}
        , _listUnitLook{}
        , _bModelsChecked{ SW_FALSE }
        , _bModelsValid{ SW_FALSE }
        , _bCliffsSpawned{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RTSBattlefieldViewComponent::~RTSBattlefieldViewComponent() = default;

    void RTSBattlefieldViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _bModelsChecked = SW_FALSE;
    }

    void RTSBattlefieldViewComponent::destroyViews( GameObjectManager& manager )
    {
        despawnViews( manager );
        _unitModels.clear();
    }

    void RTSBattlefieldViewComponent::despawnViews( GameObjectManager& manager )
    {
        if ( _unitViewPool.has_value() )
            _unitViewPool->destroyAll( manager );
        manager.destroyGameObjects( _listCliff );
        _unitViewPool.reset();
        _unitViews.clear();
        _listCliff.clear();
        _bCliffsSpawned = SW_FALSE;
    }

    const shared_ptr<MaterialInstance>& RTSBattlefieldViewComponent::findUnitVisual( const RTSUnit& unit, bool bSelected ) const
    {
        static const shared_ptr<MaterialInstance> kNoLook{};
        const int32                               lookIndex = computeLookCategory( unit ) * 2 + ( bSelected ? 1 : 0 );
        if ( lookIndex >= static_cast<int32>( _listUnitLook.size() ) )
            return kNoLook;
        // 유닛 뷰가 워커에서 부른다. 컨테이너 인덱스 대신 포인터로 읽는다.
        return _listUnitLook.data()[lookIndex];
    }

    SRGBColor RTSBattlefieldViewComponent::computeUnitTint( const RTSUnit& unit, bool bSelected ) const
    {
        return computeCategoryTint( computeLookCategory( unit ), bSelected );
    }

    int32 RTSBattlefieldViewComponent::computeLookCategory( const RTSUnit& unit ) const
    {
        using Internal          = RTSBattlefieldViewComponentInternal;
        const int32 playerCount = static_cast<int32>( _listPlayerColor.size() );
        if ( unit.isResource() )
            return playerCount + ( unit._pDef->_bNeedsExtractor ? Internal::kGasLook : Internal::kMineralLook );
        // 판의 플레이어마다 색이 있음은 처음에 보았다(`hasColorForEveryPlayer`). 그 밖의 주인은 주인 없음뿐이다.
        const bool bPlayer = 0 <= unit._owner && unit._owner < playerCount;
        return bPlayer ? unit._owner : playerCount + Internal::kNeutralLook;
    }

    SRGBColor RTSBattlefieldViewComponent::computeCategoryTint( int32 category, bool bSelected ) const
    {
        using Internal          = RTSBattlefieldViewComponentInternal;
        const int32 playerCount = static_cast<int32>( _listPlayerColor.size() );
        if ( category < playerCount )
            return Internal::computeLookColor( _listPlayerColor.data()[category], bSelected ); // 유닛 뷰가 워커에서 부른다
        const SRGBColor* const arrFixedColor[Internal::kFixedLookCount] = { &_neutralColor, &_mineralColor, &_gasColor };
        return Internal::computeLookColor( *arrFixedColor[category - playerCount], bSelected );
    }

    bool RTSBattlefieldViewComponent::hasColorForEveryPlayer( const RTSSimulation& world ) const
    {
        if ( world.getPlayerCount() <= static_cast<int32>( _listPlayerColor.size() ) )
            return true;
        SW_LOG_ERROR_ID( "RTSBattlefieldView.PlayerColorMissing", "RTSBattlefieldViewComponent: 판의 플레이어는 %# 명인데 플레이어 색(_listPlayerColor)은 %# 개다 - 아무것도 그리지 않는다", world.getPlayerCount(),
                         _listPlayerColor.size() );
        return false;
    }

    void RTSBattlefieldViewComponent::updateViews( GameObjectManager& manager, const RTSGameModeComponent& director )
    {
        if ( _bModelsChecked == SW_FALSE )
        {
            _bModelsChecked = SW_TRUE;
            _bModelsValid   = acquireUnitModels( director ) && hasColorForEveryPlayer( director.getWorld() ) ? SW_TRUE : SW_FALSE;
        }
        if ( _bModelsValid == SW_FALSE )
            return;
        if ( _pUnitModelCatalog.get() != _shownUnitModels.get() )
        {
            despawnViews( manager );
            _shownUnitModels = _pUnitModelCatalog.snapshot();
        }
        const RTSSimulation& world = director.getWorld();
        if ( _bCliffsSpawned == SW_FALSE )
        {
            spawnCliffs( manager, world );
            spawnWater( manager, world );
        }

        // 보일 유닛은 사람 쪽 화면이 안 보이는 적을 그리지 않게 정한다(자원은 항상 보인다). 슬롯의 유닛이 바뀌었거나 이번에 못 본 슬롯(죽음, 안개)만 쌓인다.
        const bool  bFog        = director.isLocalPlayerHuman();
        const int32 localPlayer = director.getLocalPlayer();
        _unitViews.beginCollect();
        world.forEachUnit( [this, &world, bFog, localPlayer]( const RTSUnit& unit )
        {
            const bool bHiddenByFog = bFog && unit._owner != localPlayer && unit._owner != RTSSimulation::kNoOwner && world.isVisibleTo( localPlayer, unit ) == false;
            const bool bNotShown    = bHiddenByFog || unit.isContained();            // 탄 유닛은 판 위에 없다
            if ( bNotShown || _shownUnitModels->find( unit._pDef->_id ) == nullptr ) // 모든 유닛에 모델 줄이 있음은 처음에 보았다 — 없는 것은 다시 읽힌 카탈로그의 새 유닛이다
                return;
            _unitViews.show( static_cast<size_t>( unit._id.index() ), UnitView{ unit._id, unit._pDef } );
        } );
        _unitViews.endCollect();
        _unitViews.flush( [this, &manager]( GameObjectHandle& inoutHandle )
        {
            if ( _unitViewPool.has_value() )
                _unitViewPool->release( manager, inoutHandle ); // 죽음 · 안개로 빠진 유닛 뷰는 풀에 돌려준다
            inoutHandle = GameObjectHandle{};
        }, [this, &manager, &world]( size_t, const UnitView& view )
        { return spawnUnit( manager, world, view._id ); } );
    }

    bool RTSBattlefieldViewComponent::acquireUnitModels( const RTSGameModeComponent& director )
    {
        static constexpr const utf8* kOwner = "RTSBattlefieldViewComponent";
        _pUnitModelCatalog                  = _unitModelPath.acquire();
        if ( _pUnitModelCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "RTSBattlefieldView.UnitModelsMissing", "%#: the unit model table '%#' is not set or could not be read - nothing is drawn", kOwner, _unitModelPath.c_str() );
            return false;
        }
        bool bValid = true;
        // 모델 표와 유닛 카탈로그는 서로 같은 id 를 가져야 한다. 모델이 없는 유닛은 조용히 그려지지 않으므로 처음에 막는다.
        for ( const RTSUnitDef& def : director.findCatalog()->getAll() ) // 열린 판은 카탈로그를 쥐고 있다
        {
            const bool bNeverShown = def._type == RTSUnitType::Research; // 연구는 판에 놓이지 않는다
            if ( bNeverShown || _pUnitModelCatalog->find( def._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "RTSBattlefieldView.UnitNoRow", "%#: unit '%#' of the game mode's unit catalog has no row in %#", kOwner, def._id.c_str(), _unitModelPath.c_str() );
            bValid = false;
        }
        for ( const RuleViewDef& model : _pUnitModelCatalog->getAll() )
        {
            if ( director.findCatalog()->find( model._id ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "RTSBattlefieldView.ModelRowNot", "%#: model row '%#' of %# is not in the game mode's unit catalog", kOwner, model._id.c_str(), _unitModelPath.c_str() );
            bValid = false;
        }
        if ( bValid == false )
            return false;
        // 처음 짓는 건물 · 유닛의 모델을 게임 스레드가 플레이 중에 디스크에서 읽지 않게 워커로 미리 읽는다(느린 디스크의 히치).
        _unitModels.clear();
        for ( const string& path : _pUnitModelCatalog->makeAllMeshPaths() )
        {
            _unitModels.add( MeshCache::request( path, MeshCPUAccess::ReleaseAfterUpload ) );
        }
        return true;
    }

    void RTSBattlefieldViewComponent::spawnCliffs( GameObjectManager& manager, const RTSSimulation& world )
    {
        _bCliffsSpawned = SW_TRUE;
        // 절벽은 타일마다 바위 하나다(바위는 늘이면 모양이 망가져 줄을 상자 하나로 잇지 않는다). 고르기 · 요는 타일 자리의 해시다.
        const int32 width  = world.getGrid().getWidth();
        const int32 height = world.getGrid().getHeight();
        for ( int32 y = 0; y < height; ++y )
        {
            for ( int32 x = 0; x < width; ++x )
            {
                if ( world.isTerrainBlocked( x, y ) == false )
                    continue;
                if ( _listCliffPrefab.empty() )
                {
                    SW_LOG_ERROR_ID( "RTSBattlefieldView.CliffPrefabsEmpty", "RTSBattlefieldViewComponent: the map has blocked terrain but _listCliffPrefab is empty - the scene must give at least one cliff prefab" );
                    return;
                }
                const uint32      hash   = DeterministicRandom32::step( DeterministicRandom32::step( static_cast<uint32>( y * width + x ) + 1u ) );
                const string&     prefab = _listCliffPrefab[hash % static_cast<uint32>( _listCliffPrefab.size() )].path();
                GameObject* const pCliff = PrefabCache::spawnInScene( manager, prefab, SpawnLifetime::Derived, "RTSCliff" );
                SceneComponent*   pRoot  = pCliff != nullptr ? pCliff->getComponent<SceneComponent>() : nullptr;
                if ( pCliff != nullptr )
                    _listCliff.push_back( pCliff->getHandle() );
                if ( pRoot == nullptr )
                    continue;
                pRoot->setZeroOriginPosition( float3{ static_cast<float32>( x ) + 0.5f, 0.0f, static_cast<float32>( y ) + 0.5f } ); // RTS 월드는 절대 자리다
                pRoot->setLocalRotation( float3{ 0.0f, DeterministicRandom32::toUnit24( hash ) * MathUtil::kTwoPi, 0.0f } );
            }
        }
    }

    void RTSBattlefieldViewComponent::spawnWater( GameObjectManager& manager, const RTSSimulation& world )
    {
        // 상자 높이의 절반만큼 내려 윗면이 땅 바로 위에 오게 한다.
        static constexpr float32 kWaterHeight  = 0.1f;
        static constexpr float32 kWaterCenterY = -0.04f;
        const int32              width         = world.getGrid().getWidth();
        const int32              height        = world.getGrid().getHeight();
        for ( int32 y = 0; y < height; ++y )
        {
            for ( int32 x = 0; x < width; ++x )
            {
                if ( world.isWater( x, y ) == false )
                    continue;
                if ( _waterPrefab.empty() )
                {
                    SW_LOG_ERROR_ID( "RTSBattlefieldView.WaterPrefabEmpty", "RTSBattlefieldViewComponent: the map has water but _waterPrefab is empty" );
                    return;
                }
                GameObject* const pWater = PrefabCache::spawnInScene( manager, _waterPrefab.path(), SpawnLifetime::Derived, "RTSWater" );
                if ( pWater == nullptr )
                    continue;
                _listCliff.push_back( pWater->getHandle() );
                MeshComponent* const pMesh = pWater->getComponent<MeshComponent>();
                if ( pMesh != nullptr && pMesh->getMaterial() != nullptr )
                    pMesh->setMaterialInstance( _tintCache.acquire( pMesh->getMaterial(), _waterColor ) );
                SceneComponent* const pRoot = pWater->getComponent<SceneComponent>();
                if ( pRoot == nullptr )
                    continue;
                pRoot->setZeroOriginPosition( float3{ static_cast<float32>( x ) + 0.5f, kWaterCenterY, static_cast<float32>( y ) + 0.5f } );
                pRoot->setLocalScale( float3{ 1.0f, kWaterHeight, 1.0f } );
            }
        }
    }

    GameObjectHandle RTSBattlefieldViewComponent::spawnUnit( GameObjectManager& manager, const RTSSimulation& world, RTSUnitID unitID )
    {
        const RTSUnit* const     pUnit  = world.findUnit( unitID );
        const RuleViewDef* const pModel = pUnit != nullptr ? _shownUnitModels->find( pUnit->_pDef->_id ) : nullptr;
        if ( pModel == nullptr )
            return GameObjectHandle{};
        if ( _unitViewPool.has_value() == false )
            _unitViewPool.emplace( string( _unitPrefab.path() ), _unitPool._maxIdleCount, SpawnLifetime::Derived );
        GameObject* const pObject = _unitViewPool->acquire( manager, "RTSUnit" );
        if ( pObject == nullptr )
            return GameObjectHandle{};
        MeshComponent* const pMesh = pObject->getComponent<MeshComponent>();
        if ( pMesh != nullptr )
        {
            // 모델은 유닛 종류마다 정해져 바뀌지 않는다. 그래서 여기(게임 스레드)에서 지정한다. 색, 위치, 크기, 방향은 유닛 뷰가 맞춘다.
            if ( _listUnitLook.empty() && pMesh->getMaterial() != nullptr ) // 머티리얼 없이 만들면 빈 모습이 남아 다시 만들지 않는다
                prepareUnitLooks( pMesh->getMaterial() );
            pMesh->setMeshID( pModel->_mesh.path() );
        }
        RTSUnitViewComponent* const pView = pObject->getComponent<RTSUnitViewComponent>();
        if ( pView != nullptr )
            pView->assignUnit( getOwner().getHandle(), unitID, pModel->_width );
        return pObject->getHandle();
    }

    void RTSBattlefieldViewComponent::prepareUnitLooks( Material* pMaterial )
    {
        const int32 categoryCount = static_cast<int32>( _listPlayerColor.size() ) + RTSBattlefieldViewComponentInternal::kFixedLookCount;
        _listUnitLook.assign( static_cast<size_t>( categoryCount ) * 2, nullptr );
        for ( int32 category = 0; category < categoryCount; ++category )
        {
            for ( int32 selected = 0; selected < 2; ++selected )
            {
                _listUnitLook[static_cast<size_t>( category ) * 2 + static_cast<size_t>( selected )] = _tintCache.acquire( pMaterial, computeCategoryTint( category, selected == 1 ) );
            }
        }
    }
} // namespace sw
