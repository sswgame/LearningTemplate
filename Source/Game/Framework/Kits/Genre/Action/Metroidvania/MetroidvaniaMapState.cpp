#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaMapState.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    MetroidvaniaMapState::MetroidvaniaMapState( const MetroidvaniaCatalog& catalog, AreaGraph& graph )
        : _pCatalog{ &catalog }
        , _pGraph{ &graph }
    {
    }

    bool MetroidvaniaMapState::enterArea( const hashed_string& areaID )
    {
        return _pGraph->enterArea( areaID );
    }

    MetroidvaniaMapPurchase MetroidvaniaMapState::buyRegionMap( const hashed_string& region, Wallet& inoutWallet, const hashed_string& currency )
    {
        const MetroidvaniaRegionMapDef* pMap = _pCatalog->findRegionMap( region );
        if ( pMap == nullptr )
            return MetroidvaniaMapPurchase::UnknownRegion;
        if ( hasRegionMap( region ) )
            return MetroidvaniaMapPurchase::AlreadyOwned;
        if ( inoutWallet.trySpend( currency, pMap->_price ) == false )
            return MetroidvaniaMapPurchase::NotEnoughCurrency;
        _listRegionMap.push_back( pMap->_id );
        if ( _pCatalog->getRules()._bMapVisitedOnRest == false )
            (void)_pGraph->discoverRegion( pMap->_id );
        return MetroidvaniaMapPurchase::Bought;
    }

    bool MetroidvaniaMapState::hasRegionMap( const hashed_string& region ) const
    {
        return VectorUtil::contains( _listRegionMap, region );
    }

    void MetroidvaniaMapState::recordVisitedAreas()
    {
        if ( _pCatalog->getRules()._bMapVisitedOnRest == false )
            return;
        for ( const AreaDef& area : _pGraph->getAreas() )
        {
            if ( _pGraph->isVisited( area._id ) && VectorUtil::contains( _listMapArea, area._id ) == false )
                _listMapArea.push_back( area._id );
        }
    }

    bool MetroidvaniaMapState::isShownOnMap( const hashed_string& areaID ) const
    {
        const AreaDef* pArea = _pGraph->findArea( areaID );
        if ( pArea == nullptr || hasRegionMap( pArea->_region ) == false )
            return false;
        return _pCatalog->getRules()._bMapVisitedOnRest ? VectorUtil::contains( _listMapArea, areaID ) : _pGraph->isDiscovered( areaID );
    }

    int32 MetroidvaniaMapState::computeShownAreaCount() const
    {
        int32 count = 0;
        for ( const AreaDef& area : _pGraph->getAreas() )
        {
            count += isShownOnMap( area._id ) ? 1 : 0;
        }
        return count;
    }

    const MetroidvaniaPickupDef* MetroidvaniaMapState::collectPickup( const hashed_string& pickupID )
    {
        if ( isCollected( pickupID ) )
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
        if ( isSiteActive( siteID ) )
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
        if ( fromSiteID == toSiteID )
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
        return _pGraph->computeExplorationRatio();
    }

    float32 MetroidvaniaMapState::computeCollectionRatio() const
    {
        if ( _pCatalog->getPickups().empty() )
            return 1.0f;
        return static_cast<float32>( _listPickup.size() ) / static_cast<float32>( _pCatalog->getPickups().size() );
    }

    float32 MetroidvaniaMapState::computeCompletionPercent() const
    {
        const size_t total = _pGraph->getAreas().size() + _pCatalog->getPickups().size();
        if ( total == 0 )
            return constant::ratio::kPercent<float32>;
        const size_t done = static_cast<size_t>( _pGraph->getVisitedCount() ) + _listPickup.size();
        return constant::ratio::kPercent<float32> * static_cast<float32>( done ) / static_cast<float32>( total );
    }

    void MetroidvaniaMapState::serializeState( StateIO& io )
    {
        // 산 지도, 연 지점, 주운 것, 지도에 적은 방 순서로 놓는다. 모두 카탈로그에 있고 겹치지 않아야 한다. 읽은 뒤 산 지역을 그래프에 다시 드러낸다.
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& id : _listRegionMap )
        {
            io.validate( _pCatalog->findRegionMap( id ) != nullptr );
        }
        for ( const hashed_string& id : _listSite )
        {
            io.validate( _pCatalog->findSite( id ) != nullptr );
        }
        for ( const hashed_string& id : _listPickup )
        {
            io.validate( _pCatalog->findPickup( id ) != nullptr );
        }
        for ( const hashed_string& id : _listMapArea )
        {
            io.validate( _pGraph->findArea( id ) != nullptr );
        }
        const bool bAllUnique = VectorUtil::findDuplicate( _listRegionMap ) == nullptr && VectorUtil::findDuplicate( _listSite ) == nullptr && VectorUtil::findDuplicate( _listPickup ) == nullptr &&
                                VectorUtil::findDuplicate( _listMapArea ) == nullptr;
        if ( io.validate( bAllUnique ) == false || _pCatalog->getRules()._bMapVisitedOnRest )
            return;
        for ( const hashed_string& region : _listRegionMap )
        {
            (void)_pGraph->discoverRegion( region );
        }
    }

} // namespace sw
