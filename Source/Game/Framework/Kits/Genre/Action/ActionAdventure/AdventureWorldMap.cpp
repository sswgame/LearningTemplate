#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureWorldMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    AdventureWorldMap::AdventureWorldMap()
        : _catalog{}
        , _listActivated{}
        , _listCompleted{}
        , _orbCount{ 0 }
        , _rootDef{}
    {
    }

    bool AdventureWorldMap::loadLandmark( const XMLNode& node, AdventureLandmarkKind kind, ValidationContext& context )
    {
        auto [landmark, bLandmarkRead] = XMLFields::readProperties<AdventureLandmarkDef>( node, context );
        if ( bLandmarkRead == false )
            return false;
        landmark._kind = kind; // 종류는 원소 이름이 정한다(칸이 아니다)
        if ( kind == AdventureLandmarkKind::Tower && landmark._region.empty() )
        {
            context.addError( "AdventureWorldMap.TowerNeedsRegionRegion", "tower '%#' needs region=\"...\" (the region it reveals)", landmark._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( landmark, context, _catalog ); // 탑과 사당이 같은 id 를 쓰면 여기서 거절한다
    }

    bool AdventureWorldMap::loadTower( const XMLNode& node, ValidationContext& context )
    {
        return loadLandmark( node, AdventureLandmarkKind::Tower, context );
    }

    bool AdventureWorldMap::loadShrine( const XMLNode& node, ValidationContext& context )
    {
        return loadLandmark( node, AdventureLandmarkKind::Shrine, context );
    }

    XMLElementReadResult AdventureWorldMap::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<AdventureWorldRootDef>( context );
        if ( bRootDefRead == false )
            return XMLElementReadResult::makeFailed();
        _catalog.clear();
        _rootDef = rootDef;
        // 카탈로그 순서가 저장 번호이므로 탑을 먼저 다 읽고 사당을 읽는다.
        using Element                          = XMLCatalogElement<AdventureWorldMap>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureWorldMap::loadTower>( "Tower" ),
            Element::of<&AdventureWorldMap::loadShrine>( "Shrine" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
        resetState();
        return result;
    }

    void AdventureWorldMap::resetState()
    {
        _listActivated.assign( _catalog.getCount(), SW_FALSE );
        _listCompleted.assign( _catalog.getCount(), SW_FALSE );
        _orbCount = 0;
    }

    void AdventureWorldMap::serializeState( StateIO& io )
    {
        io.value( _orbCount );
        io.check( 0 <= _orbCount );
        // 탑 · 사당은 지도 데이터가 정한다 — 저장한 상태는 표지 id 로 짝짓는다(감사 A-6: 표지를 더하거나 순서를 바꾼 데이터 뒤에도 깨운 탑 · 마친 사당이 남는다).
        // 데이터에서 빠진 표지의 상태는 버리고, 새 표지는 깨우지 않은 채다. 표지마다 이름(4) + 깨움(1) + 마침(1)
        uint32 landmarkCount = static_cast<uint32>( _listActivated.size() );
        io.count( kLandmarkStateMinBytes, landmarkCount );
        if ( io.isOk() == false )
            return;
        vector<uint8> listActivated( _listActivated.size(), SW_FALSE );
        vector<uint8> listCompleted( _listCompleted.size(), SW_FALSE );
        vector<uint8> listSeen( _listActivated.size(), SW_FALSE ); // 표지마다 이미 실렸는지(칸 수가 늘어도 선형 탐색이 없다)
        for ( uint32 savedIndex = 0; savedIndex < landmarkCount; ++savedIndex )
        {
            hashed_string landmarkID = io.isWriting() ? _catalog.getAt( savedIndex )._id : hashed_string{};
            uint8         bActivated = io.isWriting() ? _listActivated[savedIndex] : SW_FALSE;
            uint8         bCompleted = io.isWriting() ? _listCompleted[savedIndex] : SW_FALSE;
            io.value( landmarkID );
            io.flag( bActivated );
            io.flag( bCompleted );
            if ( io.isWriting() )
                continue;
            if ( io.isOk() == false )
                return;
            const optional<int32> found = _catalog.findIndex( landmarkID );
            if ( found.has_value() == false )
                continue; // 데이터에서 빠진 표지
            const size_t index = static_cast<size_t>( *found );
            // 마친 사당은 찾은 것이고, 사당만 마칠 수 있다. 같은 표지가 두 번 실리지 않는다.
            const bool bShrine          = _catalog.getAt( index )._kind == AdventureLandmarkKind::Shrine;
            const bool bFirstSeen       = listSeen[index] == SW_FALSE;
            const bool bActivatedShrine = bShrine && bActivated == SW_TRUE;
            const bool bCompletionValid = bCompleted == SW_FALSE || bActivatedShrine;
            if ( io.check( bFirstSeen && bCompletionValid ) == false )
                return;
            listSeen[index]      = SW_TRUE;
            listActivated[index] = bActivated;
            listCompleted[index] = bCompleted;
        }
        if ( io.isReading() )
        {
            _listActivated = std::move( listActivated );
            _listCompleted = std::move( listCompleted );
        }
    }

    optional<size_t> AdventureWorldMap::findLandmarkIndex( const hashed_string& id, AdventureLandmarkKind kind ) const
    {
        const optional<int32> found = _catalog.findIndex( id );
        if ( found.has_value() == false )
            return nullopt;
        const size_t index = static_cast<size_t>( *found );
        if ( _catalog.getAt( index )._kind != kind )
            return nullopt;
        return index;
    }

    optional<int32> AdventureWorldMap::activateTower( const hashed_string& towerID, AreaGraph& areaGraph )
    {
        const optional<size_t> index = findLandmarkIndex( towerID, AdventureLandmarkKind::Tower );
        if ( index.has_value() == false || _listActivated[*index] == SW_TRUE )
            return nullopt;
        _listActivated[*index] = SW_TRUE;
        return areaGraph.discoverRegion( _catalog.getAt( *index )._region );
    }

    bool AdventureWorldMap::discoverShrine( const hashed_string& shrineID )
    {
        const optional<size_t> index = findLandmarkIndex( shrineID, AdventureLandmarkKind::Shrine );
        if ( index.has_value() == false || _listActivated[*index] == SW_TRUE )
            return false;
        _listActivated[*index] = SW_TRUE;
        return true;
    }

    bool AdventureWorldMap::completeShrine( const hashed_string& shrineID )
    {
        const optional<size_t> index = findLandmarkIndex( shrineID, AdventureLandmarkKind::Shrine );
        if ( index.has_value() == false || _listCompleted[*index] == SW_TRUE )
            return false;
        _listActivated[*index] = SW_TRUE;
        _listCompleted[*index] = SW_TRUE;
        ++_orbCount;
        return true;
    }

    AdventureExchangeResult AdventureWorldMap::exchangeOrbs( AdventureOrbReward reward, AdventureVitals& vitals )
    {
        if ( _orbCount < _rootDef._orbsPerExchange )
            return AdventureExchangeResult::NotEnoughOrbs;
        const bool bGiven = reward == AdventureOrbReward::HeartContainer ? vitals.addHeartContainer() : vitals.addStaminaVessel();
        if ( bGiven == false )
            return AdventureExchangeResult::AtLimit;
        _orbCount -= _rootDef._orbsPerExchange;
        return AdventureExchangeResult::Ok;
    }

    int32 AdventureWorldMap::getCompletedShrineCount() const
    {
        return static_cast<int32>( std::count( _listCompleted.begin(), _listCompleted.end(), static_cast<uint8>( SW_TRUE ) ) );
    }

    bool AdventureWorldMap::isActivated( const hashed_string& landmarkID ) const
    {
        const optional<int32> index = _catalog.findIndex( landmarkID );
        return index.has_value() && _listActivated[static_cast<size_t>( *index )] == SW_TRUE;
    }

    bool AdventureWorldMap::isCompleted( const hashed_string& landmarkID ) const
    {
        const optional<int32> index = _catalog.findIndex( landmarkID );
        return index.has_value() && _listCompleted[static_cast<size_t>( *index )] == SW_TRUE;
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AdventureWorldMap>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureWorldMap, AdventureWorldMap, SW_KIT_API, AdventureWorldMap::kAssetType.withLoader( AssetTypeLoader::of<AdventureWorldMap>( MemoryTag::Game ) ) );
} // namespace sw
