#include "pch.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Schedule/Model/ScheduleEditModel.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct ScheduleEditModelInternal
        {

            /** @brief 새 칸의 활동입니다 — 장소 · 대상이 필요 없는 집 활동(`ScheduleActivityRegistry` 의 기본 등록)이라 어느 루틴에 더해도 로더가 읽는다. */
            static constexpr const utf8* kNewBlockActivity = "StayHome";
            /** @brief 새 칸의 길이(분)입니다. */
            static constexpr int32 kNewBlockMinutes = constant::time::kMinutesPerHour;

            /** @brief 종류 @p type 의 주인이 하루 칸을 적는 원소 이름입니다. 행사는 칸이 바로 달리고 나머지는 루틴 아래에 달린다. */
            static string getBlockElementName( ScheduleOwnerType type )
            {
                return type == ScheduleOwnerType::Event ? XMLFields::getFieldAttributeName( &ScheduleEventDef::_listBlock ) : XMLFields::getFieldAttributeName( &ScheduleRoutineDef::_listBlock );
            }

            /** @brief 그날의 분을 데이터의 시계 글 `H:MM`(0:00..24:00)으로 씁니다. */
            static CatalogXMLNewAttribute makeClock( string_view name, int32 minute )
            {
                fixed_string<constant::buffer::kMax16> text;
                formatstring( text, "%d:%02d", minute / constant::time::kMinutesPerHour, minute % constant::time::kMinutesPerHour );
                return CatalogXMLNewAttribute{ string( name ), text.toString() };
            }

            /** @brief 원소 속성 @p name 의 시계 글을 분으로 읽습니다. 속성이 없거나 틀린 글이면 비어 있습니다. */
            static optional<int32> findClock( const CatalogXMLElement& element, string_view name )
            {
                const string* pText   = element.findAttributeValue( name );
                int32         minutes = 0;
                if ( pText == nullptr || ScheduleCatalog::parseClockMinutes( *pText, minutes ) == false )
                    return nullopt;
                return minutes;
            }

            /** @brief 칸이 차지하는 시간에 [@p startMinute, @p endMinute) 가 겹치면 true 입니다. 자정을 넘는 칸은 저녁과 새벽 두 구간이다. */
            static bool isOverlapping( const ScheduleEditModel::BlockRow& block, int32 startMinute, int32 endMinute )
            {
                if ( block._bOvernight )
                    return endMinute > block._startMinute || startMinute < block._endMinute;
                return startMinute < block._endMinute && block._startMinute < endMinute;
            }
        };
    } // namespace

    ScheduleEditModel::ScheduleEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<ScheduleCatalog>{ stack, std::move( readInteraction ) }
        , _listOwner{}
        , _listPlace{}
    {
    }

    void ScheduleEditModel::rebuildRows()
    {
        _listOwner.clear();
        _listPlace.clear();
        if ( isRuntimeLoaded() == false )
            return;
        const CatalogXMLText& parsed = getDocument().getParsed();
        vector<int32>         listRoutine;
        const string          rowIDName     = XMLFields::getFieldAttributeName( &SchedulePlaceDef::_id ); // 장소 · 대상 · 행사의 id
        const string          routineIDName = XMLFields::getFieldAttributeName( &ScheduleRoutineDef::_id );
        for ( const int32 element : parsed.getRowIndices() )
        {
            const CatalogXMLElement& row = parsed.getElement( element );
            const string_view        id  = row.getAttributeValue( rowIDName );
            if ( StringUtil::equals( row._name, ScheduleCatalog::kPlaceElement, TextCase::IgnoreCase ) )
            {
                // 값은 런타임이 읽은 것이다(좌표 글을 여기서 다시 풀지 않는다). 로더가 읽은 문서라 id 는 표에 있다.
                const SchedulePlaceDef* pPlace = _runtime.findPlace( hashed_string( id ) );
                if ( pPlace != nullptr )
                    _listPlace.push_back( PlaceRow{ string( id ), pPlace->_position, pPlace->_radius, element } );
                continue;
            }
            for ( const ScheduleOwnerType type : { ScheduleOwnerType::NPC, ScheduleOwnerType::Archetype, ScheduleOwnerType::Event } )
            {
                if ( StringUtil::equals( row._name, EnumNameCache::getEnumName( type ), TextCase::IgnoreCase ) == false )
                    continue;
                OwnerRow owner;
                owner._id   = string( id );
                owner._type = type;
                if ( type == ScheduleOwnerType::Event )
                {
                    // 행사는 칸이 루틴 없이 바로 달린다 — 행사 자신을 한 줄로 둔다
                    owner._listRoutine.emplace_back();
                    owner._listRoutine.back()._id      = owner._id;
                    owner._listRoutine.back()._element = element;
                    collectBlocks( element, type, owner._listRoutine.back()._listBlock );
                }
                else
                {
                    const string routineName = type == ScheduleOwnerType::NPC ? XMLFields::getFieldAttributeName( &NPCScheduleDef::_listRoutine )
                                                                              : XMLFields::getFieldAttributeName( &ScheduleArchetypeDef::_listRoutine );
                    collectChildren( element, routineName, listRoutine );
                    for ( const int32 routineElement : listRoutine )
                    {
                        owner._listRoutine.emplace_back();
                        owner._listRoutine.back()._id      = string( parsed.getElement( routineElement ).getAttributeValue( routineIDName ) );
                        owner._listRoutine.back()._element = routineElement;
                        collectBlocks( routineElement, type, owner._listRoutine.back()._listBlock );
                    }
                }
                _listOwner.push_back( std::move( owner ) );
            }
        }
    }

    void ScheduleEditModel::collectBlocks( int32 parent, ScheduleOwnerType type, vector<BlockRow>& outListBlock ) const
    {
        using Internal = ScheduleEditModelInternal;
        outListBlock.clear();
        vector<int32> listBlock;
        collectChildren( parent, Internal::getBlockElementName( type ), listBlock );
        const CatalogXMLText& parsed        = getDocument().getParsed();
        const string          startName     = XMLFields::getFieldAttributeName( &ScheduleBlockDef::_startText );
        const string          endName       = XMLFields::getFieldAttributeName( &ScheduleBlockDef::_endText );
        const string          overnightName = XMLFields::getFieldAttributeName( &ScheduleBlockDef::_bOvernight );
        const string          activityName  = XMLFields::getFieldAttributeName( &ScheduleBlockDef::_activity );
        const string          placeName     = XMLFields::getFieldAttributeName( &ScheduleBlockDef::_place );
        for ( const int32 element : listBlock )
        {
            const CatalogXMLElement& block = parsed.getElement( element );
            const optional<int32>    start = Internal::findClock( block, startName );
            const optional<int32>    end   = Internal::findClock( block, endName );
            if ( start.has_value() == false || end.has_value() == false )
                continue; // 약속 시간을 따르는 칸 — 시간축에 놓을 자기 시각이 없다
            bool bOvernight = false;
            (void)StringUtil::tryParseBool( block.getAttributeValue( overnightName ), bOvernight ); // 적지 않았거나 틀린 글이면 자정을 넘지 않는 칸이다
            BlockRow row;
            row._activity    = string( block.getAttributeValue( activityName ) );
            row._place       = string( block.getAttributeValue( placeName ) );
            row._element     = element;
            row._startMinute = *start;
            row._endMinute   = *end;
            row._bOvernight  = bOvernight && *end < *start;
            outListBlock.push_back( std::move( row ) );
        }
    }

    const ScheduleEditModel::BlockRow* ScheduleEditModel::findBlock( const BlockRef& block ) const
    {
        if ( block._owner >= _listOwner.size() )
            return nullptr;
        const vector<OwnerRow::RoutineRow>& listRoutine = _listOwner[block._owner]._listRoutine;
        if ( block._routine >= listRoutine.size() || block._block >= listRoutine[block._routine]._listBlock.size() )
            return nullptr;
        return &listRoutine[block._routine]._listBlock[block._block];
    }

    bool ScheduleEditModel::moveBlockEdge( const BlockRef& block, EditorTimelineDragTarget target, int32 deltaMinutes )
    {
        const BlockRow* pBlock = findBlock( block );
        if ( pBlock == nullptr )
            return false;
        const int32 dayEnd = constant::time::kMinutesPerDay;
        int32       start  = pBlock->_startMinute;
        int32       end    = pBlock->_endMinute;
        if ( pBlock->_bOvernight )
        {
            // 자정을 넘는 칸은 시작이 끝보다 늦다(저녁에 시작해 다음 날 새벽에 끝난다). 두 끝만 끌고, 서로를 넘지 않는다.
            if ( target == EditorTimelineDragTarget::SectionBegin )
                start = clampDrag( start, deltaMinutes, end + kSnapMinutes, dayEnd - kSnapMinutes );
            else if ( target == EditorTimelineDragTarget::SectionEnd )
                end = clampDrag( end, deltaMinutes, 0, start - kSnapMinutes );
        }
        else
        {
            dragSpan( start, end, target, deltaMinutes, 0, dayEnd, kSnapMinutes );
        }
        // 바뀐 칸만 적는다 — 끌지 않은 끝의 표기(`09:00`)를 다시 쓰지 않는다
        using Internal = ScheduleEditModelInternal;
        vector<CatalogXMLNewAttribute> listAttribute;
        if ( start != pBlock->_startMinute )
            listAttribute.push_back( Internal::makeClock( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_startText ), start ) );
        if ( end != pBlock->_endMinute )
            listAttribute.push_back( Internal::makeClock( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_endText ), end ) );
        return listAttribute.empty() == false && setAttributes( pBlock->_element, listAttribute );
    }

    bool ScheduleEditModel::setBlockActivity( const BlockRef& block, string_view activity )
    {
        const BlockRow* pBlock = findBlock( block );
        return pBlock != nullptr && setAttributes( pBlock->_element, {
                                                                         CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &ScheduleBlockDef::_activity ), string( activity ) }
        } );
    }

    bool ScheduleEditModel::setBlockPlace( const BlockRef& block, string_view placeID )
    {
        const BlockRow* pBlock = findBlock( block );
        return pBlock != nullptr && setText( pBlock->_element, XMLFields::getFieldAttributeName( &ScheduleBlockDef::_place ), placeID );
    }

    bool ScheduleEditModel::addBlock( uint32 owner, uint32 routine )
    {
        using Internal = ScheduleEditModelInternal;
        if ( owner >= _listOwner.size() || routine >= _listOwner[owner]._listRoutine.size() )
            return false;
        const OwnerRow::RoutineRow& row = _listOwner[owner]._listRoutine[routine];
        // 하루의 처음부터 맞춤 걸음으로 훑어 어느 칸과도 겹치지 않는 첫 한 시간을 고른다(겹치는 칸은 로더가 경고해 넣지 못한다).
        for ( int32 start = 0; start + Internal::kNewBlockMinutes <= constant::time::kMinutesPerDay; start += kSnapMinutes )
        {
            const int32 end   = start + Internal::kNewBlockMinutes;
            const bool  bFree = ContainerUtil::containsIf( row._listBlock, [start, end]( const BlockRow& block )
            { return Internal::isOverlapping( block, start, end ); } ) == false;
            if ( bFree )
            {
                return addElement( row._element, Internal::getBlockElementName( _listOwner[owner]._type ),
                                   {
                                       Internal::makeClock( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_startText ), start ),
                                       Internal::makeClock( XMLFields::getFieldAttributeName( &ScheduleBlockDef::_endText ), end ),
                                       CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &ScheduleBlockDef::_activity ), Internal::kNewBlockActivity }
                } );
            }
        }
        return false;
    }

    bool ScheduleEditModel::removeBlock( const BlockRef& block )
    {
        const BlockRow* pBlock = findBlock( block );
        return pBlock != nullptr && removeElement( pBlock->_element );
    }

    bool ScheduleEditModel::setPlacePosition( uint32 place, float32 x, float32 z )
    {
        if ( place >= _listPlace.size() )
            return false;
        const PlaceRow& row = _listPlace[place];
        // 좌표 글은 이 형식의 데이터가 쓰는 대로 빈칸으로 가른 x y z 다. 높이는 그대로 둔다.
        StringBuilder<constant::buffer::kMax128> text;
        text.appendFormat( "%# %# %#", makeNumber( {}, x )._value, makeNumber( {}, row._position._y )._value, makeNumber( {}, z )._value );
        return setAttributes( row._element, {
                                                CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &SchedulePlaceDef::_position ), text.toString() }
        } );
    }

    bool ScheduleEditModel::setPlaceRadius( uint32 place, float32 radius )
    {
        if ( place >= _listPlace.size() )
            return false;
        return setAttributes( _listPlace[place]._element, { makeNumber( XMLFields::getFieldAttributeName( &SchedulePlaceDef::_radius ), MathUtil::max( radius, 0.0f ) ) } );
    }
} // namespace sw::editor
