#include "pch.h"

#include "GameFramework/Kits/Feature/World/Overworld/OverworldZoneTracker.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    ZoneDef::ZoneDef()
        : _id{}
        , _bounds{}
        , _listTag{}
        , _bClearGateLocked{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    OverworldZoneTracker::OverworldZoneTracker()
        : _listZone{}
        , _activeIndex{}
    {
    }

    const hashed_string& OverworldZoneTracker::getClearGateTag()
    {
        static const hashed_string s_tag( "clear_gate" );
        return s_tag;
    }

    bool ZoneDef::hasTag( const hashed_string& tag ) const
    {
        return VectorUtil::contains( _listTag, tag );
    }

    void ZoneDef::addTag( const hashed_string& tag )
    {
        if ( tag.empty() || hasTag( tag ) )
            return;
        _listTag.push_back( tag );
    }

    void OverworldZoneTracker::clear()
    {
        _listZone.clear();
        _activeIndex.reset();
    }

    void OverworldZoneTracker::setFromMap( string_view mapPath, string_view mapName, int32 width, int32 height, string_view tagText )
    {
        clear();
        ZoneDef zone{};
        zone._id             = mapName.empty() ? mapPath : mapName;
        zone._bounds._min._x = 0;
        zone._bounds._min._y = 0;
        zone._bounds._max._x = width > 0 ? width - 1 : 0;
        zone._bounds._max._y = height > 0 ? height - 1 : 0;

        // 태그는 맵 데이터가 붙인다. 경로 이름에서 역할을 짐작하지 않는다.
        StringUtil::forEachToken( tagText, XMLReadUtil::kListSeparators, [&]( string_view tag )
        { zone.addTag( hashed_string( tag ) ); } );
        zone._bClearGateLocked = zone.hasTag( getClearGateTag() ) ? SW_TRUE : SW_FALSE;

        _listZone.push_back( std::move( zone ) );
        _activeIndex = 0u;
    }

    void OverworldZoneTracker::activate( string_view zoneID )
    {
        for ( size_t zoneIndex = 0; zoneIndex < _listZone.size(); ++zoneIndex )
        {
            if ( _listZone[zoneIndex]._id == zoneID )
            {
                _activeIndex = static_cast<uint32>( zoneIndex );
                return;
            }
        }
    }

    void OverworldZoneTracker::setClearGateLocked( bool bLocked )
    {
        if ( _activeIndex.has_value() == false || *_activeIndex >= _listZone.size() )
            return;
        _listZone[*_activeIndex]._bClearGateLocked = bLocked ? SW_TRUE : SW_FALSE;
    }

    bool OverworldZoneTracker::isClearGateLocked() const
    {
        const ZoneDef* pZone = getActiveZone();
        return pZone != nullptr && pZone->_bClearGateLocked != SW_FALSE;
    }

    bool OverworldZoneTracker::hasActiveZoneTag( const hashed_string& tag ) const
    {
        const ZoneDef* pZone = getActiveZone();
        return pZone != nullptr && pZone->hasTag( tag );
    }

    const ZoneDef* OverworldZoneTracker::getActiveZone() const
    {
        if ( _activeIndex.has_value() == false || *_activeIndex >= _listZone.size() )
            return nullptr;
        return &_listZone[*_activeIndex];
    }

    string OverworldZoneTracker::getActiveZoneID() const
    {
        const ZoneDef* pZone = getActiveZone();
        return pZone != nullptr ? pZone->_id : string{};
    }

    const ZoneBounds& OverworldZoneTracker::getCameraBounds() const
    {
        static const ZoneBounds s_empty{};
        const ZoneDef*          pZone = getActiveZone();
        return pZone != nullptr ? pZone->_bounds : s_empty;
    }
} // namespace sw
