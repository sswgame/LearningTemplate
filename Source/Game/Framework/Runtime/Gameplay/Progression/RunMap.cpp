#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct RunMapInternal
        {
            /** @brief @p rule 이 @p floor 에 나올 수 있으면 true 입니다(층 범위 안, 무게 0 초과, 연속 금지면 @p blockedType 와 다른 종류). */
            static bool allowsType( const RunNodeRule& rule, int32 floor, const hashed_string& blockedType )
            {
                const bool bOnFloor = rule._minFloor <= floor && floor <= rule._maxFloor && rule._weight > 0.0f;
                return bOnFloor && ( rule._bNoRepeat == SW_FALSE || rule._type != blockedType );
            }

            /** @brief `<RunMap>` 루트의 설정 · 노드 규칙 · 고정 층을 @p outSettings 에 읽습니다. 틀린 원소가 하나라도 있으면 false 입니다(`RunMap::loadSettings` 의 읽기). */
            static bool readRules( const XMLDocument& document, const XMLNode& root, ValidationContext& context, RunMapRules& outSettings );
        };
    } // namespace

    bool RunMapRules::canAppear( const hashed_string& type ) const
    {
        for ( int32 floor = 0; floor < _floorCount; ++floor )
        {
            const hashed_string forcedType = getForcedType( floor );
            const bool          bAllowed   = ContainerUtil::containsIf( _listRule, [&type, floor]( const RunNodeRule& rule )
            { return rule._type == type && RunMapInternal::allowsType( rule, floor, hashed_string{} ); } );
            if ( forcedType.empty() ? bAllowed : forcedType == type )
                return true;
        }
        return false;
    }

    bool RunMap::loadSettings( string_view xmlText, string_view sourceName, RunMapRules& outSettings )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 틀린 원소가 하나라도 있으면 설정 전체를 읽지 못한 것으로 본다(반쪽 지도를 만들지 않는다).
        return StagedRead::into( outSettings, [&]( RunMapRules& staged )
        {
            return DataDocumentUtil::loadDetachedDocument( xmlText, sourceName, "RunMap", [&staged]( const XMLDocument& document, const XMLNode& root, ValidationContext& context )
            { return RunMapInternal::readRules( document, root, context, staged ); } );
        } );
    }

    bool RunMapInternal::readRules( const XMLDocument& document, const XMLNode& root, ValidationContext& context, RunMapRules& outSettings )
    {
        auto [settings, bValid] = XMLFields::readProperties<RunMapRules>( root, context, nullptr, &XMLFields::isChildReadByCaller );
        if ( bValid == false )
            return false; // 범위 밖 층 수(음수)로 아래 표를 만들면 터무니없는 크기를 할당한다
        /** 설정은 끝까지 읽혀야 바깥으로 나가므로 지역 값을 든 읽는 쪽을 둔다. */
        struct RunMapElementReader
        {
            RunMapRules& _settings;

            bool loadNode( const XMLNode& node, ValidationContext& context ) { return GameDataXML::readInto( node, context, _settings._listRule ); }
            bool loadFloor( const XMLNode& node, ValidationContext& context )
            {
                auto [forced, bForcedRead] = XMLFields::readProperties<RunForcedFloorDef>( node, context );
                if ( bForcedRead == false )
                    return false;
                if ( _settings.forceFloor( forced ) == false )
                {
                    context.addError( "RunMap.FloorIndexOutsideFloors", "<Floor index=\"%#\"> is outside the %# floors", forced._index, _settings._floorCount );
                    return false;
                }
                return true;
            }
        };
        using Element                          = XMLCatalogElement<RunMapElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RunMapElementReader::loadNode>( "Node" ).uncounted(),
            Element::of<&RunMapElementReader::loadFloor>( "Floor" ).uncounted(),
        };
        RunMapElementReader reader{ settings };
        bValid = XMLCatalogLoader::readInDocumentOrder( reader, XMLCatalogRoot{ document, root }, context, kArrElement ).isClean();
        if ( settings._listRule.empty() )
        {
            context.addError( "RunMap.RunMapNeedsLeastOne", "<RunMap> needs at least one <Node type=\"...\"/>" );
            bValid = false;
        }
        outSettings = std::move( settings );
        return bValid;
    }

    int32 RunMap::getOrCreateNode( int32 floor, int32 column )
    {
        int32& cell = _listCell[MathUtil::multiplySize( floor, _columnCount ) + static_cast<size_t>( column )];
        if ( cell < 0 )
        {
            RunNode node;
            node._floor  = floor;
            node._column = column;
            cell         = static_cast<int32>( _listNode.size() );
            _listNode.push_back( node );
        }
        return cell;
    }

    bool RunMap::intersectsExisting( int32 floor, int32 fromColumn, int32 toColumn ) const
    {
        if ( fromColumn == toColumn )
            return false;
        // 옆 열에서 거꾸로 이어진 선이 있으면 X 자로 엇갈린다.
        const int32 neighborIndex = _listCell[MathUtil::multiplySize( floor, _columnCount ) + static_cast<size_t>( toColumn )];
        if ( neighborIndex < 0 )
            return false;
        const int32 targetIndex = _listCell[MathUtil::multiplySize( floor + 1, _columnCount ) + static_cast<size_t>( fromColumn )];
        if ( targetIndex < 0 )
            return false;
        const vector<int32>& listNext = _listNode[static_cast<size_t>( neighborIndex )]._listNext;
        return VectorUtil::contains( listNext, targetIndex );
    }

    hashed_string RunMap::pickType( const RunMapRules& settings, int32 floor, const hashed_string& previousType, DeterministicRandom32& random ) const
    {
        const hashed_string forcedType = settings.getForcedType( floor );
        if ( forcedType.empty() == false )
            return forcedType;
        // 연속 금지는 이 층에 다른 종류가 없으면 풀린다. 층을 덮는 종류가 있는지는 `generate` 가 미리 보았다.
        hashed_string blockedType = previousType;
        float32       total       = 0.0f;
        for ( int32 attempt = 0; attempt < 2 && total <= 0.0f; ++attempt )
        {
            blockedType = attempt == 0 ? previousType : hashed_string{};
            for ( const RunNodeRule& rule : settings._listRule )
            {
                total += RunMapInternal::allowsType( rule, floor, blockedType ) ? rule._weight : 0.0f;
            }
        }
        SW_ASSERT( total > 0.0f );
        float32       pick = random.nextFloat() * total;
        hashed_string lastAllowed;
        for ( const RunNodeRule& rule : settings._listRule )
        {
            if ( RunMapInternal::allowsType( rule, floor, blockedType ) == false )
                continue;
            if ( pick < rule._weight )
                return rule._type;
            pick -= rule._weight;
            lastAllowed = rule._type;
        }
        return lastAllowed; // 빼기의 반올림으로 pick 이 끝까지 남은 경우 — 허락된 마지막 종류다(목록 끝 종류는 이 층에 허락되지 않았을 수 있다)
    }

    bool RunMap::generate( const RunMapRules& settings, uint32 seed )
    {
        if ( ConfigRangeUtil::validateRanges( settings, "RunMap" ) == false )
            return false;
        if ( seed == 0u )
        {
            // 0 은 난수의 고정점이다(`DeterministicRandom32::setSeed` 가 단언한다).
            SW_LOG_ERROR_ID( "RunMap.RunMapRefusedSeedZero", "RunMap: refused seed 0 - give a non-zero seed" );
            return false;
        }
        for ( int32 floor = 0; floor < settings._floorCount; ++floor )
        {
            const bool bForced  = settings.getForcedType( floor ).empty() == false;
            const bool bCovered = ContainerUtil::containsIf( settings._listRule, [floor]( const RunNodeRule& rule )
            { return RunMapInternal::allowsType( rule, floor, hashed_string{} ); } );
            if ( bForced || bCovered )
                continue;
            SW_LOG_ERROR_ID( "RunMap.FloorWithoutType", "RunMap: 층 %# 에 나올 수 있는 노드 종류가 없다 - 그 층을 minFloor · maxFloor 로 덮고 무게가 0 보다 큰 <Node> 를 두거나 <Floor> 로 고정한다", floor );
            return false;
        }
        DeterministicRandom32 random( seed );
        _floorCount  = settings._floorCount;
        _columnCount = settings._columnCount;
        _current     = kStart;
        _listNode.clear();
        _listCell.assign( MathUtil::multiplySize( _floorCount, _columnCount ), constant::InvalidIndex::kInt32 );

        // 길을 아래에서 위로 긋는다. 마지막 층 바로 아래까지 긋는다. 첫 두 길은 서로 다른 열에서 시작한다.
        const int32 lastFloor  = _floorCount - 1;
        int32       firstStart = constant::InvalidIndex::kInt32;
        for ( int32 pathIndex = 0; pathIndex < settings._pathCount; ++pathIndex )
        {
            int32      column               = random.nextInt( 0, _columnCount - 1 );
            const bool bAvoidDuplicateStart = pathIndex == 1 && column == firstStart && _columnCount > 1;
            if ( bAvoidDuplicateStart )
                column = ( column + 1 ) % _columnCount;
            if ( pathIndex == 0 )
                firstStart = column;
            int32 nodeIndex = getOrCreateNode( 0, column );
            for ( int32 floor = 0; floor + 1 < lastFloor; ++floor )
            {
                int32 nextColumn = MathUtil::clamp( column + random.nextInt( -1, 1 ), 0, _columnCount - 1 );
                if ( intersectsExisting( floor, column, nextColumn ) )
                    nextColumn = column; // 엇갈리면 곧게 편다
                const int32    nextIndex = getOrCreateNode( floor + 1, nextColumn );
                vector<int32>& listNext  = _listNode[static_cast<size_t>( nodeIndex )]._listNext;
                VectorUtil::addUnique( listNext, nextIndex );
                nodeIndex = nextIndex;
                column    = nextColumn;
            }
        }
        // 마지막 층은 가운데 노드 하나로 모은다.
        const int32 bossIndex = getOrCreateNode( lastFloor, _columnCount / 2 );
        for ( RunNode& node : _listNode )
        {
            if ( node._floor == lastFloor - 1 )
                node._listNext.push_back( bossIndex );
        }
        // 종류는 층 순서대로 정한다. 들어오는 노드 중 하나의 종류를 "바로 앞" 으로 본다.
        vector<int32> listOrder;
        for ( size_t index = 0; index < _listNode.size(); ++index )
        {
            listOrder.push_back( static_cast<int32>( index ) );
        }
        VectorUtil::sort<SortStability::Stable>( listOrder, [this]( int32 lhs, int32 rhs )
        {
            const RunNode& lhsNode = _listNode[static_cast<size_t>( lhs )];
            const RunNode& rhsNode = _listNode[static_cast<size_t>( rhs )];
            return lhsNode._floor != rhsNode._floor ? lhsNode._floor < rhsNode._floor : lhsNode._column < rhsNode._column;
        } );
        vector<hashed_string> listPreviousType( _listNode.size(), hashed_string{} );
        for ( const int32 index : listOrder )
        {
            RunNode& node = _listNode[static_cast<size_t>( index )];
            node._type    = pickType( settings, node._floor, listPreviousType[static_cast<size_t>( index )], random );
            for ( const int32 nextIndex : node._listNext )
            {
                listPreviousType[static_cast<size_t>( nextIndex )] = node._type;
            }
        }
        for ( RunNode& node : _listNode )
        {
            VectorUtil::sort( node._listNext, [this]( int32 lhs, int32 rhs )
            {
                return _listNode[static_cast<size_t>( lhs )]._column < _listNode[static_cast<size_t>( rhs )]._column;
            } );
        }
        return true;
    }

    void RunMap::collectChoices( vector<int32>& outListNode ) const
    {
        outListNode.clear();
        if ( _current == kStart )
        {
            for ( int32 column = 0; column < _columnCount; ++column )
            {
                const int32 index = _listCell.empty() ? constant::InvalidIndex::kInt32 : _listCell[static_cast<size_t>( column )];
                if ( index >= 0 )
                    outListNode.push_back( index );
            }
            return;
        }
        outListNode = _listNode[static_cast<size_t>( _current )]._listNext;
    }

    bool RunMap::moveTo( int32 nodeIndex )
    {
        vector<int32> listChoice;
        collectChoices( listChoice );
        if ( VectorUtil::contains( listChoice, nodeIndex ) == false )
            return false;
        _current = nodeIndex;
        return true;
    }

    const RunNode* RunMap::findNode( int32 nodeIndex ) const
    {
        return VectorUtil::isValidIndex( _listNode, nodeIndex ) ? &_listNode[static_cast<size_t>( nodeIndex )] : nullptr;
    }

    bool RunMap::isFinished() const
    {
        return _current >= 0 && _listNode[static_cast<size_t>( _current )]._floor == _floorCount - 1;
    }

    void RunMap::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 칸마다의 범위는 `PROPERTY( Min )` 이, 칸 사이는 읽기 검사(`validateRead`)가 지킨다
    }

    void RunMap::validateRead( ValidationContext& context ) const
    {
        // 칸의 번호는 고를 수 있는 노드가 되어 `_current` 로 들어간다. 노드 밖이면 다음 조회가 범위 밖을 읽는다.
        const int32 nodeCount = static_cast<int32>( _listNode.size() );
        bool        bValid    = static_cast<int64>( _floorCount ) * _columnCount == static_cast<int64>( _listCell.size() ) && _current < nodeCount;
        for ( const int32 cell : _listCell )
        {
            bValid = bValid && cell < nodeCount;
        }
        for ( const RunNode& node : _listNode )
        {
            bValid = bValid && node._floor < _floorCount && node._column < _columnCount;
            for ( const int32 next : node._listNext )
            {
                bValid = bValid && next < nodeCount;
            }
        }
        if ( bValid == false )
            context.addError( "run map cell table, node or current index is outside the map" );
    }

} // namespace sw
