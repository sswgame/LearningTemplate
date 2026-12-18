#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaMapState.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    MetroidvaniaMapState::MetroidvaniaMapState()
        : _pCatalog{ nullptr }
        , _pGraph{ nullptr }
    {
    }

    void MetroidvaniaMapState::initialize( const MetroidvaniaCatalog& catalog, AreaGraph& graph )
    {
        _pCatalog = &catalog;
        _pGraph   = &graph;
        _listRegionMap.clear();
        _listSite.clear();
        _listPickup.clear();
    }

    bool MetroidvaniaMapState::enterArea( const hashed_string& areaID )
    {
        return _pCatalog != nullptr && _pGraph->enterArea( areaID );
    }

    MetroidvaniaMapPurchase MetroidvaniaMapState::buyRegionMap( const hashed_string& region, Wallet& inoutWallet, const hashed_string& currency )
    {
        if ( _pCatalog == nullptr )
            return MetroidvaniaMapPurchase::UnknownRegion;
        const MetroidvaniaRegionMapDef* pMap = _pCatalog->findRegionMap( region );
        if ( pMap == nullptr )
            return MetroidvaniaMapPurchase::UnknownRegion;
        if ( hasRegionMap( region ) )
            return MetroidvaniaMapPurchase::AlreadyOwned;
        if ( inoutWallet.trySpend( currency, pMap->_price ) == false )
            return MetroidvaniaMapPurchase::NotEnoughCurrency;
        _listRegionMap.push_back( pMap->_id );
        (void)_pGraph->discoverRegion( pMap->_id );
        return MetroidvaniaMapPurchase::Bought;
    }

    bool MetroidvaniaMapState::hasRegionMap( const hashed_string& region ) const
    {
        return VectorUtil::contains( _listRegionMap, region );
    }

    bool MetroidvaniaMapState::isShownOnMap( const hashed_string& areaID ) const
    {
        if ( _pCatalog == nullptr )
            return false;
        const AreaDef* pArea = _pGraph->findArea( areaID );
        return pArea != nullptr && hasRegionMap( pArea->_region ) && _pGraph->isDiscovered( areaID );
    }

    const MetroidvaniaPickupDef* MetroidvaniaMapState::collectPickup( const hashed_string& pickupID )
    {
        if ( _pCatalog == nullptr || isCollected( pickupID ) )
            return nullptr;
        const MetroidvaniaPickupDef* pPickup = _pCatalog->findPickup( pickupID );
        if ( pPickup == nullptr )
            return nullptr;
        _listPickup.push_back( pPickup->_id );
        return pPickup;
    }

    bool MetroidvaniaMapState::isCollected( const hashed_string& pickupID ) const
    {
        return VectorUtil::contains( _listPickup, pickupID );
    }

    void MetroidvaniaMapState::collectItemMarkers( vector<const MetroidvaniaPickupDef*>& outListPickup ) const
    {
        outListPickup.clear();
        if ( _pCatalog == nullptr )
            return;
        for ( const MetroidvaniaPickupDef& pickup : _pCatalog->getPickups() )
        {
            const bool bPickupHidden = isCollected( pickup._id ) || _pGraph->isVisited( pickup._area ) || isShownOnMap( pickup._area ) == false;
            if ( bPickupHidden )
                continue;
            outListPickup.push_back( &pickup );
        }
    }

    bool MetroidvaniaMapState::activateSite( const hashed_string& siteID )
    {
        const bool bCannotActivateSite = _pCatalog == nullptr || isSiteActive( siteID );
        if ( bCannotActivateSite )
            return false;
        const MetroidvaniaSiteDef* pSite = _pCatalog->findSite( siteID );
        if ( pSite == nullptr || _pGraph->isVisited( pSite->_area ) == false )
            return false;
        _listSite.push_back( pSite->_id );
        return true;
    }

    bool MetroidvaniaMapState::isSiteActive( const hashed_string& siteID ) const
    {
        return VectorUtil::contains( _listSite, siteID );
    }

    bool MetroidvaniaMapState::canFastTravel( const hashed_string& fromSiteID, const hashed_string& toSiteID ) const
    {
        if ( _pCatalog == nullptr || fromSiteID == toSiteID )
            return false;
        const MetroidvaniaSiteDef* pFrom                  = _pCatalog->findSite( fromSiteID );
        const MetroidvaniaSiteDef* pTo                    = _pCatalog->findSite( toSiteID );
        const bool                 bFastTravelUnavailable = pFrom == nullptr || pTo == nullptr || pFrom->_bFastTravel == false || pTo->_bFastTravel == false;
        if ( bFastTravelUnavailable )
            return false;
        return isSiteActive( fromSiteID ) && isSiteActive( toSiteID );
    }

    float32 MetroidvaniaMapState::computeExplorationRatio() const
    {
        return _pCatalog != nullptr ? _pGraph->computeExplorationRatio() : 0.0f;
    }

    float32 MetroidvaniaMapState::computeCollectionRatio() const
    {
        if ( _pCatalog == nullptr || _pCatalog->getPickups().empty() )
            return 1.0f;
        return static_cast<float32>( _listPickup.size() ) / static_cast<float32>( _pCatalog->getPickups().size() );
    }

    float32 MetroidvaniaMapState::computeCompletionPercent() const
    {
        if ( _pCatalog == nullptr )
            return 0.0f;
        const size_t total = _pGraph->getAreas().size() + _pCatalog->getPickups().size();
        if ( total == 0 )
            return constant::ratio::kPercent<float32>;
        const size_t done = static_cast<size_t>( _pGraph->getVisitedCount() ) + _listPickup.size();
        return constant::ratio::kPercent<float32> * static_cast<float32>( done ) / static_cast<float32>( total );
    }

    void MetroidvaniaMapState::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        // 산 지도, 연 지점, 주운 것 순서로 놓는다. 모두 카탈로그에 있고 겹치지 않아야 한다. 읽은 뒤 산 지역을 그래프에 다시 드러낸다.
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& id : _listRegionMap )
        {
            io.check( _pCatalog->findRegionMap( id ) != nullptr );
        }
        for ( const hashed_string& id : _listSite )
        {
            io.check( _pCatalog->findSite( id ) != nullptr );
        }
        for ( const hashed_string& id : _listPickup )
        {
            io.check( _pCatalog->findPickup( id ) != nullptr );
        }
        const bool bAllUnique = VectorUtil::findDuplicate( _listRegionMap ) == nullptr && VectorUtil::findDuplicate( _listSite ) == nullptr && VectorUtil::findDuplicate( _listPickup ) == nullptr;
        if ( io.check( bAllUnique ) == false )
            return;
        for ( const hashed_string& region : _listRegionMap )
        {
            (void)_pGraph->discoverRegion( region );
        }
    }

} // namespace sw
