#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct ScheduleEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`ScheduleCatalog`, `ScheduleBlockDef` · `SchedulePlaceDef` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kPlaceElement       = "Place";
            static constexpr const utf8* kRoutineElement     = "Routine";
            static constexpr const utf8* kBlockElement       = "Block";
            static constexpr const utf8* kIDAttribute        = "id";
            static constexpr const utf8* kStartAttribute     = "start";
            static constexpr const utf8* kEndAttribute       = "end";
            static constexpr const utf8* kActivityAttribute  = "activity";
            static constexpr const utf8* kPlaceAttribute     = "place";
            static constexpr const utf8* kOvernightAttribute = "overnight";
            static constexpr const utf8* kPositionAttribute  = "position";
            static constexpr const utf8* kRadiusAttribute    = "radius";

            /** @brief 새 칸의 활동입니다 — 장소 · 대상이 필요 없는 집 활동(`ScheduleActivityRegistry` 의 기본 등록)이라 어느 루틴에 더해도 로더가 읽는다. */
            static constexpr const utf8* kNewBlockActivity = "StayHome";
            /** @brief 새 칸의 길이(분)입니다. */
            static constexpr int32 kNewBlockMinutes = constant::time::kMinutesPerHour;

            /** @brief 그날의 분을 데이터의 시계 글 `H:MM`(0:00..24:00)으로 씁니다. */
            static CatalogXMLNewAttribute makeClock( const utf8* pName, int32 minute )
            {
                fixed_string<constant::buffer::kMax16> text;
                formatstring( text, "%d:%02d", minute / constant::time::kMinutesPerHour, minute % constant::time::kMinutesPerHour );
                return CatalogXMLNewAttribute{ pName, string( text.c_str() ) };
            }

            /** @brief 원소 속성 @p pName 의 시계 글을 분으로 읽습니다. 속성이 없거나 틀린 글이면 비어 있습니다. */
            static optional<int32> findClock( const CatalogXMLElement& element, const utf8* pName )
            {
                const string* pText   = element.findAttributeValue( pName );
                int32         minutes = 0;
                if ( pText == nullptr || ScheduleCatalog::parseClockMinutes( *pText, minutes ) == false )
                    return nullopt;
                return minutes;
            }

            /** @brief 칸이 차지하는 시간에 [@p startMinute, @p endMinute) 가 겹치면 true 입니다. 자정을 넘는 칸은 저녁과 새벽 두 구간이다. */
            static bool isOverlapping( const ScheduleBlockRow& block, int32 startMinute, int32 endMinute )
            {
                if ( block._bOvernight )
                    return endMinute > block._startMinute || startMinute < block._endMinute;
                return startMinute < block._endMinute && block._startMinute < endMinute;
            }
        };
    } // namespace

    ScheduleEditModel::ScheduleEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogDomainEditModel{ stack, ScheduleCatalog::kAssetType, std::move( readInteraction ) }
        , _catalog{}
        , _listOwner{}
        , _listPlace{}
    {
    }

    bool ScheduleEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void ScheduleEditModel::rebuildRows()
    {
        using Internal = ScheduleEditModelInternal;
        _listOwner.clear();
        _listPlace.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listRoutine;
        for ( const int32 element : parsed.getRowIndices() )
        {
            const CatalogXMLElement& row = parsed.getElement( element );
            const string_view        id  = row.getAttributeValue( Internal::kIDAttribute );
            if ( StringUtil::equals( row._name, Internal::kPlaceElement, TextCase::IgnoreCase ) )
            {
                // 값은 런타임이 읽은 것이다(좌표 글을 여기서 다시 풀지 않는다). 로더가 읽은 문서라 id 는 표에 있다.
                const SchedulePlaceDef* pPlace = _catalog.findPlace( hashed_string( id ) );
                if ( pPlace != nullptr )
                    _listPlace.push_back( SchedulePlaceRow{ string( id ), pPlace->_position, pPlace->_radius, element } );
                continue;
            }
            for ( const ScheduleOwnerKind kind : { ScheduleOwnerKind::NPC, ScheduleOwnerKind::Archetype, ScheduleOwnerKind::Event } )
            {
                if ( StringUtil::equals( row._name, getEnumName( kind ), TextCase::IgnoreCase ) == false )
                    continue;
                ScheduleOwnerRow owner;
                owner._id   = string( id );
                owner._kind = kind;
                if ( kind == ScheduleOwnerKind::Event )
                {
                    // 행사는 칸이 루틴 없이 바로 달린다 — 행사 자신을 한 줄로 둔다
                    owner._listRoutine.emplace_back();
                    owner._listRoutine.back()._id      = owner._id;
                    owner._listRoutine.back()._element = element;
                    collectBlocks( element, owner._listRoutine.back()._listBlock );
                }
                else
                {
                    collectChildren( element, Internal::kRoutineElement, listRoutine );
                    for ( const int32 routineElement : listRoutine )
                    {
                        owner._listRoutine.emplace_back();
                        owner._listRoutine.back()._id      = string( parsed.getElement( routineElement ).getAttributeValue( Internal::kIDAttribute ) );
                        owner._listRoutine.back()._element = routineElement;
                        collectBlocks( routineElement, owner._listRoutine.back()._listBlock );
                    }
                }
                _listOwner.push_back( std::move( owner ) );
            }
        }
    }

    void ScheduleEditModel::collectBlocks( int32 parent, vector<ScheduleBlockRow>& outListBlock ) const
    {
        using Internal = ScheduleEditModelInternal;
        outListBlock.clear();
        vector<int32> listBlock;
        collectChildren( parent, Internal::kBlockElement, listBlock );
        const CatalogXMLText& parsed = getDocument().getParsed();
        for ( const int32 element : listBlock )
        {
            const CatalogXMLElement& block = parsed.getElement( element );
            const optional<int32>    start = Internal::findClock( block, Internal::kStartAttribute );
            const optional<int32>    end   = Internal::findClock( block, Internal::kEndAttribute );
            if ( start.has_value() == false || end.has_value() == false )
                continue; // 약속 시간을 따르는 칸 — 시간축에 놓을 자기 시각이 없다
            bool bOvernight = false;
            (void)StringUtil::tryParseBool( block.getAttributeValue( Internal::kOvernightAttribute ), bOvernight ); // 적지 않았거나 틀린 글이면 자정을 넘지 않는 칸이다
            ScheduleBlockRow row;
            row._activity    = string( block.getAttributeValue( Internal::kActivityAttribute ) );
            row._place       = string( block.getAttributeValue( Internal::kPlaceAttribute ) );
            row._element     = element;
            row._startMinute = *start;
            row._endMinute   = *end;
            row._bOvernight  = bOvernight && *end < *start;
            outListBlock.push_back( std::move( row ) );
        }
    }

    const ScheduleBlockRow* ScheduleEditModel::findBlock( const ScheduleBlockRef& block ) const
    {
        if ( block._owner >= _listOwner.size() )
            return nullptr;
        const vector<ScheduleRoutineRow>& listRoutine = _listOwner[block._owner]._listRoutine;
        if ( block._routine >= listRoutine.size() || block._block >= listRoutine[block._routine]._listBlock.size() )
            return nullptr;
        return &listRoutine[block._routine]._listBlock[block._block];
    }

    bool ScheduleEditModel::moveBlockEdge( const ScheduleBlockRef& block, ScheduleBlockEdge edge, int32 deltaMinutes )
    {
        const ScheduleBlockRow* pBlock = findBlock( block );
        if ( pBlock == nullptr )
            return false;
        const int32 dayEnd = constant::time::kMinutesPerDay;
        int32       start  = pBlock->_startMinute;
        int32       end    = pBlock->_endMinute;
        if ( pBlock->_bOvernight )
        {
            // 자정을 넘는 칸은 시작이 끝보다 늦다(저녁에 시작해 다음 날 새벽에 끝난다). 두 끝만 끌고, 서로를 넘지 않는다.
            if ( edge == ScheduleBlockEdge::Start )
                start = clampDrag( start, deltaMinutes, end + kSnapMinutes, dayEnd - kSnapMinutes );
            else if ( edge == ScheduleBlockEdge::End )
                end = clampDrag( end, deltaMinutes, 0, start - kSnapMinutes );
        }
        else
        {
            switch ( edge )
            {
                case ScheduleBlockEdge::Start:
                {
                    start = clampDrag( start, deltaMinutes, 0, end - kSnapMinutes );
                    break;
                }
                case ScheduleBlockEdge::End:
                {
                    end = clampDrag( end, deltaMinutes, start + kSnapMinutes, dayEnd );
                    break;
                }
                case ScheduleBlockEdge::Span:
                {
                    const int32 shift = MathUtil::clamp( deltaMinutes, -start, dayEnd - end );
                    start += shift;
                    end += shift;
                    break;
                }
            }
        }
        // 바뀐 칸만 적는다 — 끌지 않은 끝의 표기(`09:00`)를 다시 쓰지 않는다
        using Internal = ScheduleEditModelInternal;
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( start != pBlock->_startMinute )
            listAttribute.push_back( Internal::makeClock( Internal::kStartAttribute, start ) );
        if ( end != pBlock->_endMinute )
            listAttribute.push_back( Internal::makeClock( Internal::kEndAttribute, end ) );
        return listAttribute.empty() == false && setAttributes( pBlock->_element, listAttribute );
    }

    bool ScheduleEditModel::setBlockActivity( const ScheduleBlockRef& block, string_view activity )
    {
        const ScheduleBlockRow* pBlock = findBlock( block );
        return pBlock != nullptr && setAttributes( pBlock->_element, {
                                                                         CatalogXMLNewAttribute{ ScheduleEditModelInternal::kActivityAttribute, string( activity ) }
        } );
    }

    bool ScheduleEditModel::setBlockPlace( const ScheduleBlockRef& block, string_view placeID )
    {
        using Internal                 = ScheduleEditModelInternal;
        const ScheduleBlockRow* pBlock = findBlock( block );
        if ( pBlock == nullptr || string_view( pBlock->_place ) == placeID )
            return false;
        if ( placeID.empty() )
            return removeAttribute( pBlock->_element, Internal::kPlaceAttribute );
        return setAttributes( pBlock->_element, {
                                                    CatalogXMLNewAttribute{ Internal::kPlaceAttribute, string( placeID ) }
        } );
    }

    bool ScheduleEditModel::addBlock( uint32 owner, uint32 routine )
    {
        using Internal = ScheduleEditModelInternal;
        if ( owner >= _listOwner.size() || routine >= _listOwner[owner]._listRoutine.size() )
            return false;
        const ScheduleRoutineRow& row = _listOwner[owner]._listRoutine[routine];
        // 하루의 처음부터 맞춤 걸음으로 훑어 어느 칸과도 겹치지 않는 첫 한 시간을 고른다(겹치는 칸은 로더가 경고해 넣지 못한다).
        for ( int32 start = 0; start + Internal::kNewBlockMinutes <= constant::time::kMinutesPerDay; start += kSnapMinutes )
        {
            const int32 end   = start + Internal::kNewBlockMinutes;
            const bool  bFree = ContainerUtil::containsIf( row._listBlock, [start, end]( const ScheduleBlockRow& block )
            { return Internal::isOverlapping( block, start, end ); } ) == false;
            if ( bFree )
            {
                return addElement( row._element, Internal::kBlockElement,
                                   {
                                       Internal::makeClock( Internal::kStartAttribute, start ), Internal::makeClock( Internal::kEndAttribute, end ),
                                       CatalogXMLNewAttribute{ Internal::kActivityAttribute, Internal::kNewBlockActivity }
                } );
            }
        }
        return false;
    }

    bool ScheduleEditModel::removeBlock( const ScheduleBlockRef& block )
    {
        const ScheduleBlockRow* pBlock = findBlock( block );
        return pBlock != nullptr && removeElement( pBlock->_element );
    }

    bool ScheduleEditModel::setPlacePosition( uint32 place, float32 x, float32 z )
    {
        using Internal = ScheduleEditModelInternal;
        if ( place >= _listPlace.size() )
            return false;
        const SchedulePlaceRow& row = _listPlace[place];
        // 좌표 글은 이 형식의 데이터가 쓰는 대로 빈칸으로 가른 x y z 다. 높이는 그대로 둔다.
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%# %# %#", makeNumber( {}, x )._value, makeNumber( {}, row._position._y )._value, makeNumber( {}, z )._value );
        return setAttributes( row._element, {
                                                CatalogXMLNewAttribute{ Internal::kPositionAttribute, text.toString() }
        } );
    }

    bool ScheduleEditModel::setPlaceRadius( uint32 place, float32 radius )
    {
        if ( place >= _listPlace.size() )
            return false;
        return setAttributes( _listPlace[place]._element, { makeNumber( ScheduleEditModelInternal::kRadiusAttribute, MathUtil::max( radius, 0.0f ) ) } );
    }
} // namespace sw::editor
