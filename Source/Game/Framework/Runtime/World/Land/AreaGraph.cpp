#include "pch.h"

#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct AreaGraphInternal
        {
            static constexpr float32 kWallGap = 0.01f; ///< 막힌 걸음이 서는 자리와 벽 사이(m) — 오른쪽 · 위 변 위는 이웃 방이라 안쪽에 세운다
        };
    } // namespace

    float2 AreaDef::clamp( const float2& position, float32 margin ) const
    {
        return float2{ MathUtil::clamp( position._x, _x + margin, MathUtil::max( _x + margin, _x + _width - margin ) ),
                       MathUtil::clamp( position._y, _y + margin, MathUtil::max( _y + margin, _y + _height - margin ) ) };
    }

    AreaGraph::AreaGraph()
        : _catalog{}
        , _listLink{}
        , _listAdjacency{}
        , _listVisited{}
        , _listDiscovered{}
        , _visitedCount{ 0 }
    {
    }

    XMLElementReadResult AreaGraph::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 빈 그래프에 읽는다(`XMLCatalog` 가 새 값에 읽고 통과해야 옮긴다). 연결은 지역을 가리키므로 지역을 먼저 다 읽는다.
        using Element                          = XMLCatalogElement<AreaGraph>;
        static constexpr Element kArrElement[] = {
            Element::of<&AreaGraph::loadArea>( "Area" ),
            Element::of<&AreaGraph::loadLink>( "Link" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, kArrElement );
        resetState();
        // 컴파일하지 못한 연결 조건(선언하지 않은 이름 포함)은 그래프 읽기 실패다. 잠긴 연결로 남기면 오타가 영영 열리지 않는 문이 된다.
        const bool bConditionInvalid = ContainerUtil::containsIf( _listLink, []( const AreaLink& link )
        { return link._bInvalidCondition == SW_TRUE; } );
        return bConditionInvalid ? XMLElementReadResult::makeFailed() : result;
    }

    bool AreaGraph::loadArea( const XMLNode& node, ValidationContext& context )
    {
        // 적지 않은 칸은 AreaDef 의 초기값이다. 깨진 값 · 음수 크기는 그 지역을 넣지 않는 오류다(자르지 않는다).
        auto [area, bValid] = XMLFields::readProperties<AreaDef>( node, context );
        if ( area._id.empty() )
            return false;
        const utf8* const pID = area._id.c_str();
        if ( bValid == false )
        {
            context.addError( "AreaGraph.AreaInvalidFieldsSkipped", "area '%#' has invalid fields - skipped", pID );
            return false;
        }
        if ( addArea( area ) == false )
        {
            context.addWarning( "AreaGraph.DuplicateAreaSkipped", "duplicate area '%#' - skipped", pID );
            return false;
        }
        return true;
    }

    bool AreaGraph::loadLink( const XMLNode& node, ValidationContext& context )
    {
        auto [link, bLinkRead] = XMLFields::readProperties<AreaLinkParams>( node, context );
        if ( bLinkRead == false )
            return false; // 끝점이 없거나 깨진 연결은 오류로 알리고 넣지 않는다(위 읽기가 알렸다)
        const hashed_string& from  = link._from;
        const hashed_string& to    = link._to;
        const expected<void> added = addLink( from, to, link._kind, link._requires, link._bOneWay );
        if ( added.has_value() )
            return true;
        if ( added.error().kind() == ErrorKind::NotFound )
        {
            context.addWarning( "AreaGraph.LinkNeedsTwoDifferent", "link '%#' -> '%#' needs two different known areas - skipped", from.c_str(), to.c_str() );
            return false;
        }
        context.addError( "AreaGraph.LinkConditionInvalid", "link '%#' -> '%#' has an invalid condition '%#': %# (flags must be declared in the pack's *.flags.xml)", from.c_str(), to.c_str(),
                          link._requires.c_str(), added.error().detail() );
        return false;
    }

    void AreaGraph::clear()
    {
        _catalog.clear();
        _listLink.clear();
        _listAdjacency.clear();
        resetState();
    }

    bool AreaGraph::addArea( const AreaDef& area )
    {
        if ( area._id.empty() || _catalog.findIndex( area._id ).has_value() )
            return false;
        AreaDef added = area;
        if ( added._name.empty() )
            added._name = added._id;
        if ( _catalog.tryAdd( added ).has_value() == false )
            return false;
        _listAdjacency.resize( _catalog.getCount() );
        _listVisited.resize( _catalog.getCount(), SW_FALSE );
        _listDiscovered.resize( _catalog.getCount(), SW_FALSE );
        return true;
    }

    expected<void> AreaGraph::addLink( const hashed_string& from, const hashed_string& to, const hashed_string& kind, string_view condition, bool bOneWay )
    {
        const optional<int32> fromIndex    = _catalog.findIndex( from );
        const optional<int32> toIndex      = _catalog.findIndex( to );
        const bool            bInvalidLink = fromIndex.has_value() == false || toIndex.has_value() == false || *fromIndex == *toIndex;
        if ( bInvalidLink )
            return unexpected( Error{ ErrorKind::NotFound, "a link needs two different known areas" } );
        AreaLink link;
        link._from      = from;
        link._to        = to;
        link._kind      = kind;
        link._fromIndex = *fromIndex;
        link._toIndex   = *toIndex;
        link._bOneWay   = bOneWay ? SW_TRUE : SW_FALSE;
        // 틀린 조건은 부르는 쪽이 어느 연결인지 함께 알린다
        const expected<void> compiled = ConditionExpr::tryCompile( condition, link._requires, GameFlags::makeNameResolver() );
        link._bInvalidCondition       = compiled.has_value() ? SW_FALSE : SW_TRUE;
        const int32 linkIndex         = static_cast<int32>( _listLink.size() );
        _listAdjacency[static_cast<size_t>( link._fromIndex )].push_back( linkIndex );
        _listAdjacency[static_cast<size_t>( link._toIndex )].push_back( linkIndex );
        _listLink.push_back( link );
        return compiled;
    }

    void AreaGraph::resetState()
    {
        _listVisited.assign( _catalog.getCount(), SW_FALSE );
        _listDiscovered.assign( _catalog.getCount(), SW_FALSE );
        _visitedCount = 0;
    }

    optional<int32> AreaGraph::findOtherSide( const AreaLink& link, int32 fromIndex ) const
    {
        if ( link._fromIndex == fromIndex )
            return link._toIndex;
        if ( link._toIndex == fromIndex && link._bOneWay == SW_FALSE )
            return link._fromIndex;
        return nullopt;
    }

    bool AreaGraph::isUnlocked( const AreaLink& link, const GameFlags& flags ) const
    {
        if ( link._bInvalidCondition == SW_TRUE )
            return false;
        return flags.evaluate( link._requires );
    }

    void AreaGraph::markVisited( int32 areaIndex )
    {
        const size_t index = static_cast<size_t>( areaIndex );
        if ( _listVisited[index] == SW_FALSE )
        {
            _listVisited[index] = SW_TRUE;
            ++_visitedCount;
        }
        _listDiscovered[index] = SW_TRUE;
    }

    bool AreaGraph::enterArea( const hashed_string& areaID )
    {
        const optional<int32> foundIndex = _catalog.findIndex( areaID );
        if ( foundIndex.has_value() == false )
            return false;
        const int32 areaIndex   = *foundIndex;
        const bool  bFirstVisit = _listVisited[static_cast<size_t>( areaIndex )] == SW_FALSE;
        markVisited( areaIndex );
        for ( const int32 linkIndex : _listAdjacency[static_cast<size_t>( areaIndex )] )
        {
            const optional<int32> otherIndex = findOtherSide( _listLink[static_cast<size_t>( linkIndex )], areaIndex );
            if ( otherIndex.has_value() )
                _listDiscovered[static_cast<size_t>( *otherIndex )] = SW_TRUE;
        }
        return bFirstVisit;
    }

    bool AreaGraph::discoverArea( const hashed_string& areaID )
    {
        const optional<int32> areaIndex = _catalog.findIndex( areaID );
        if ( areaIndex.has_value() == false || _listDiscovered[static_cast<size_t>( *areaIndex )] == SW_TRUE )
            return false;
        _listDiscovered[static_cast<size_t>( *areaIndex )] = SW_TRUE;
        return true;
    }

    int32 AreaGraph::discoverRegion( const hashed_string& region )
    {
        int32 discoveredCount = 0;
        for ( size_t index = 0; index < _catalog.getCount(); ++index )
        {
            if ( _catalog.getAt( index )._region == region && _listDiscovered[index] == SW_FALSE )
            {
                _listDiscovered[index] = SW_TRUE;
                ++discoveredCount;
            }
        }
        return discoveredCount;
    }

    const AreaDef* AreaGraph::findAreaAt( const float2& position ) const
    {
        return VectorUtil::findIf( _catalog.getAll(), [&position]( const AreaDef& area )
        { return area.contains( position ); } );
    }

    const AreaLink* AreaGraph::findLinkBetween( const hashed_string& firstID, const hashed_string& secondID ) const
    {
        return VectorUtil::findIf( _listLink, [&firstID, &secondID]( const AreaLink& link )
        {
            const bool bForward  = link._from == firstID && link._to == secondID;
            const bool bBackward = link._from == secondID && link._to == firstID;
            return bForward || bBackward;
        } );
    }

    AreaWalkResult AreaGraph::walk( const hashed_string& areaID, const float2& from, const float2& delta, const GameFlags& flags ) const
    {
        AreaWalkResult       result;
        const AreaDef* const pArea = findArea( areaID );
        result._position           = from;
        if ( pArea == nullptr )
            return result;
        const float2 target = from + delta;
        if ( pArea->contains( target ) )
        {
            result._position = target;
            return result;
        }
        const AreaDef* const pNext = findAreaAt( target );
        if ( pNext != nullptr && canTraverse( areaID, pNext->_id, flags ) )
        {
            result._position = target;
            result._pEntered = pNext;
            return result;
        }
        result._position = pArea->clamp( target, AreaGraphInternal::kWallGap );
        result._pBlocked = pNext != nullptr ? findLinkBetween( areaID, pNext->_id ) : nullptr;
        return result;
    }

    bool AreaGraph::canTraverse( const hashed_string& fromID, const hashed_string& toID, const GameFlags& flags ) const
    {
        const optional<int32> foundFrom = _catalog.findIndex( fromID );
        const optional<int32> foundTo   = _catalog.findIndex( toID );
        if ( foundFrom.has_value() == false || foundTo.has_value() == false )
            return false;
        const int32 fromIndex = *foundFrom;
        const int32 toIndex   = *foundTo;
        for ( const int32 linkIndex : _listAdjacency[static_cast<size_t>( fromIndex )] )
        {
            const AreaLink& link = _listLink[static_cast<size_t>( linkIndex )];
            if ( findOtherSide( link, fromIndex ) == toIndex && isUnlocked( link, flags ) )
                return true;
        }
        return false;
    }

    bool AreaGraph::tryGetPath( const hashed_string& fromID, const hashed_string& toID, const GameFlags& flags, vector<hashed_string>& outListArea ) const
    {
        outListArea.clear();
        const AreaRoutes      routes  = computeRoutes( fromID, flags );
        const optional<int32> toIndex = routes.findReachedIndex( toID );
        if ( toIndex.has_value() == false )
            return false;
        for ( int32 areaIndex = *toIndex; areaIndex >= 0; areaIndex = routes._listParent[static_cast<size_t>( areaIndex )] )
        {
            outListArea.push_back( _catalog.getAt( static_cast<size_t>( areaIndex ) )._id );
        }
        VectorUtil::reverse( outListArea );
        return true;
    }

    AreaRoutes AreaGraph::computeRoutes( const hashed_string& fromID, const GameFlags& flags ) const
    {
        AreaRoutes routes{ *this };
        routes._listStep.resize( _catalog.getCount(), constant::invalid_index::kInt32 );
        routes._listParent.resize( _catalog.getCount(), constant::invalid_index::kInt32 );
        const optional<int32> fromIndex = _catalog.findIndex( fromID );
        if ( fromIndex.has_value() == false )
            return routes;
        vector<int32> listQueue;
        listQueue.reserve( _catalog.getCount() );
        routes._listStep[static_cast<size_t>( *fromIndex )] = 0;
        listQueue.push_back( *fromIndex );
        for ( size_t head = 0; head < listQueue.size(); ++head )
        {
            const int32 areaIndex = listQueue[head];
            for ( const int32 linkIndex : _listAdjacency[static_cast<size_t>( areaIndex )] )
            {
                const AreaLink&       link       = _listLink[static_cast<size_t>( linkIndex )];
                const optional<int32> otherIndex = findOtherSide( link, areaIndex );
                if ( otherIndex.has_value() == false || routes._listStep[static_cast<size_t>( *otherIndex )] >= 0 )
                    continue;
                // 조건식은 새 방으로 가는 연결만 평가한다. 반대편이 이미 닿은 연결은 위에서 걸러져 두 번 평가하지 않는다.
                if ( isUnlocked( link, flags ) == false )
                    continue;
                routes._listStep[static_cast<size_t>( *otherIndex )]   = routes._listStep[static_cast<size_t>( areaIndex )] + 1;
                routes._listParent[static_cast<size_t>( *otherIndex )] = areaIndex;
                listQueue.push_back( *otherIndex );
            }
        }
        return routes;
    }

    optional<int32> AreaRoutes::findReachedIndex( const hashed_string& toID ) const
    {
        const optional<int32> toIndex = _pGraph->_catalog.findIndex( toID );
        if ( toIndex.has_value() == false || _listStep[static_cast<size_t>( *toIndex )] < 0 )
            return nullopt;
        return toIndex;
    }

    optional<int32> AreaRoutes::findStepCount( const hashed_string& toID ) const
    {
        const optional<int32> toIndex = findReachedIndex( toID );
        if ( toIndex.has_value() == false )
            return nullopt;
        return _listStep[static_cast<size_t>( *toIndex )];
    }

    hashed_string AreaRoutes::findNextArea( const hashed_string& toID ) const
    {
        const optional<int32> toIndex = findReachedIndex( toID );
        if ( toIndex.has_value() == false || _listStep[static_cast<size_t>( *toIndex )] == 0 )
            return hashed_string{};
        int32 areaIndex = *toIndex;
        while ( _listStep[static_cast<size_t>( areaIndex )] > 1 )
        {
            areaIndex = _listParent[static_cast<size_t>( areaIndex )];
        }
        return _pGraph->_catalog.getAt( static_cast<size_t>( areaIndex ) )._id;
    }

    float32 AreaGraph::computeExplorationRatio() const
    {
        return _catalog.isEmpty() ? 0.0f : static_cast<float32>( _visitedCount ) / static_cast<float32>( _catalog.getCount() );
    }

    void AreaGraph::fillMarkedAreas( const vector<uint8>& listMark, vector<hashed_string>& outListArea ) const
    {
        outListArea.clear();
        for ( size_t index = 0; index < listMark.size(); ++index )
        {
            if ( listMark[index] == SW_TRUE )
                outListArea.push_back( _catalog.getAt( index )._id );
        }
        VectorUtil::sort( outListArea, HashedStringLexicalLess{} );
    }

    AreaGraphProgress AreaGraph::captureProgress() const
    {
        AreaGraphProgress progress;
        fillMarkedAreas( _listVisited, progress._listVisited );
        fillMarkedAreas( _listDiscovered, progress._listDiscovered );
        return progress;
    }

    void AreaGraph::restoreProgress( const AreaGraphProgress& progress )
    {
        resetState();
        for ( const hashed_string& areaID : progress._listDiscovered )
        {
            (void)discoverArea( areaID );
        }
        for ( const hashed_string& areaID : progress._listVisited )
        {
            const optional<int32> areaIndex = _catalog.findIndex( areaID );
            if ( areaIndex.has_value() )
                markVisited( *areaIndex );
        }
    }

    bool AreaGraph::isVisited( const hashed_string& areaID ) const
    {
        const optional<int32> areaIndex = _catalog.findIndex( areaID );
        return areaIndex.has_value() && _listVisited[static_cast<size_t>( *areaIndex )] == SW_TRUE;
    }

    bool AreaGraph::isDiscovered( const hashed_string& areaID ) const
    {
        const optional<int32> areaIndex = _catalog.findIndex( areaID );
        return areaIndex.has_value() && _listDiscovered[static_cast<size_t>( *areaIndex )] == SW_TRUE;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AreaGraph>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( AreaGraph, AreaGraph, SW_GAME_API, AreaGraph::kAssetType.withLoader( AssetTypeLoader::of<AreaGraph>( MemoryTag::Game ) ) );
} // namespace sw
