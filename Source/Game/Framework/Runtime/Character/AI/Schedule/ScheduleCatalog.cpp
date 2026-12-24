#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ISchedulePathing.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleActivityRegistry.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct ScheduleCatalogInternal
        {
            /** @brief 다른 칸 구조체가 검사한 원소를 다시 읽을 때 넘기는 이름입니다. */
            static bool acceptAnyName( const utf8* ) { return true; }

            /**
             * @brief 시각 칸 @p text(@p def 의 PROPERTY)를 분으로 읽는다. 속성이 없거나 깨졌으면(깨진 경우 @p inoutbValid 를 내린다) 값이 없다.
             *        없을 때의 값은 호출부가 정한다.
             */
            template <typename TDef>
            [[nodiscard]] static optional<int32> readClock( const XMLNode& node, const TDef& def, const string& text, ValidationContext& context, string_view ownerName,
                                                            bool& inoutbValid )
            {
                const string name = XMLFields::getFieldAttributeName( def, text );
                if ( node.hasAttribute( name.c_str() ) == false )
                    return nullopt;
                int32 minutes = 0;
                if ( ScheduleCatalog::parseClockMinutes( text, minutes ) )
                    return minutes;
                context.addWarning( "Schedule.TimeInvalid", "'%#' has an invalid %# time '%#' (expected H:MM in 0:00..24:00)", ownerName, name.c_str(), text.c_str() );
                inoutbValid = false;
                return nullopt;
            }

            /** @brief 시작 순으로 놓은 칸 번호 — 겹침 검사가 쓴다. */
            struct BlockStartLess
            {
                const vector<ScheduleBlockDef>* _pListBlock;

                bool operator()( int32 lhs, int32 rhs ) const
                {
                    return ( *_pListBlock )[static_cast<size_t>( lhs )]._startMinute < ( *_pListBlock )[static_cast<size_t>( rhs )]._startMinute;
                }
            };

            /** @brief @p node 아래 모든 깊이의 `Block` 원소마다 @p visit 를 부릅니다(NPC · 아키타입의 루틴, 행사). */
            template <typename TVisit>
            static void visitBlocks( const XMLNode& node, const TVisit& visit )
            {
                for ( const XMLNode child : node.children() )
                {
                    if ( child.isNamed( "Block" ) )
                        visit( child );
                    else
                        visitBlocks( child, visit );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ScheduleLocation SchedulePlaceDef::getLocation() const
    {
        return ScheduleLocation{ _position, _area };
    }

    ScheduleLocation ScheduleSpotDef::getLocation() const
    {
        return ScheduleLocation{ _position, _area };
    }

    ScheduleCatalog::ScheduleCatalog()
        : _placeCatalog{}
        , _spotCatalog{}
        , _interruptCatalog{}
        , _appointmentCatalog{}
        , _archetypeCatalog{}
        , _npcCatalog{}
        , _eventCatalog{}
        , _conditionSchema{}
        , _pActivityRegistry{ nullptr }
        , _bUnknownIdleActivity{ SW_FALSE }
    {
    }

    void ScheduleCatalog::clear()
    {
        _placeCatalog.clear();
        _spotCatalog.clear();
        _interruptCatalog.clear();
        _appointmentCatalog.clear();
        _archetypeCatalog.clear();
        _npcCatalog.clear();
        _eventCatalog.clear();
        _conditionSchema      = ScheduleConditionSchema{};
        _bUnknownIdleActivity = SW_FALSE;
    }

    bool ScheduleCatalog::parseClockMinutes( string_view text, int32& outMinutes )
    {
        const string_view trimmed = StringUtil::trim( text );
        const size_t      colon   = trimmed.find( ':' );
        int32             hours   = 0;
        int32             minutes = 0;
        if ( colon == string_view::npos )
        {
            if ( StringUtil::parseInt( trimmed, hours ) == false )
                return false;
        }
        else
        {
            const string_view minuteText      = trimmed.substr( colon + 1 );
            const bool        bMalformedClock = minuteText.size() != 2 || StringUtil::parseInt( trimmed.substr( 0, colon ), hours ) == false || StringUtil::parseInt( minuteText, minutes ) == false;
            if ( bMalformedClock )
                return false;
        }
        const bool  bMinuteValid      = 0 <= minutes && minutes < 60;
        const int32 total             = hours * constant::time::kMinutesPerHour + minutes;
        const bool  bInvalidClockTime = bMinuteValid == false || hours < 0 || total > constant::time::kMinutesPerDay;
        if ( bInvalidClockTime )
            return false;
        outMinutes = total;
        return true;
    }

    const ScheduleActivityRegistry& ScheduleCatalog::getActivityRegistry() const
    {
        return _pActivityRegistry != nullptr ? *_pActivityRegistry : ScheduleActivityRegistry::getBuiltin();
    }

    bool ScheduleCatalog::isNPCOfArchetype( const NPCScheduleDef& npc, const hashed_string& archetypeID ) const
    {
        hashed_string current = npc._archetype;
        // 순환은 읽을 때 끊었지만 묶음 수만큼만 걷는다.
        for ( size_t step = 0; step <= _archetypeCatalog.getCount() && current.empty() == false; ++step )
        {
            if ( current == archetypeID )
                return true;
            const ScheduleArchetypeDef* pArchetype = findArchetype( current );
            current                                = pArchetype != nullptr ? pArchetype->_parent : hashed_string{};
        }
        return false;
    }

    bool ScheduleCatalog::isEventAttendee( const NPCScheduleDef& npc, const ScheduleEventDef& event ) const
    {
        if ( event._listNPC.empty() && event._listArchetype.empty() )
            return true;
        if ( VectorUtil::contains( event._listNPC, npc._id ) )
            return true;
        for ( const hashed_string& archetypeID : event._listArchetype )
        {
            if ( isNPCOfArchetype( npc, archetypeID ) )
                return true;
        }
        return false;
    }

    XMLElementReadResult ScheduleCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        /** 원소를 읽는 쪽은 id 글을 받고 알림은 스스로 남기므로 줄 모양으로 잇는다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. id 는 원소마다의 칸 구조체가 필수로 읽는다 — 여기서는 오류 문장에 쓸 글만 꺼낸다. */
        struct ScheduleElementReader
        {
            ScheduleCatalog&     _catalog;
            const XMLSourceText& _source; ///< 루틴 · 블록 아래 표가 루트의 원문으로 줄을 센다

            static string findID( const XMLNode& node )
            {
                ValidationContext discarded;
                return XMLFields::readProperties<ScheduleElementIDParams>( node, discarded, &ScheduleCatalogInternal::acceptAnyName )._value._id;
            }

            bool loadCalendar( const XMLNode& node, ValidationContext& context ) { return _catalog.loadCalendar( node, context ); }
            bool loadPlace( const XMLNode& node, ValidationContext& context ) { return _catalog.loadPlace( node, context, findID( node ).c_str() ); }
            bool loadSpot( const XMLNode& node, ValidationContext& context ) { return _catalog.loadSpot( node, context, findID( node ).c_str() ); }
            bool loadInterrupt( const XMLNode& node, ValidationContext& context ) { return _catalog.loadInterrupt( node, context, findID( node ).c_str() ); }
            bool loadAppointment( const XMLNode& node, ValidationContext& context ) { return _catalog.loadAppointment( node, context, findID( node ).c_str() ); }
            bool loadArchetype( const XMLNode& node, ValidationContext& context ) { return _catalog.loadArchetype( node, _source, context, findID( node ).c_str() ); }
            bool loadNPC( const XMLNode& node, ValidationContext& context ) { return _catalog.loadNPC( node, _source, context, findID( node ).c_str() ); }
            bool loadEvent( const XMLNode& node, ValidationContext& context ) { return _catalog.loadEvent( node, _source, context, findID( node ).c_str() ); }
        };
        // 가리켜지는 것을 먼저 읽어 파일 안 순서와 상관없이 이름을 검사한다 — 달력 · 장소 · 자리 · 끼어들기 → 약속 → 묶음 → NPC · 행사.
        using Element                          = XMLCatalogElement<ScheduleElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&ScheduleElementReader::loadCalendar>( "Calendar" ).uncounted(),
            Element::of<&ScheduleElementReader::loadPlace>( "Place" ).uncounted(),
            Element::of<&ScheduleElementReader::loadSpot>( "Spot" ).uncounted(),
            Element::of<&ScheduleElementReader::loadInterrupt>( "Interrupt" ).uncounted(),
            Element::of<&ScheduleElementReader::loadAppointment>( "Appointment" ).uncounted(),
            Element::of<&ScheduleElementReader::loadArchetype>( "Archetype" ).uncounted(),
            Element::of<&ScheduleElementReader::loadNPC>( "NPC" ),
            Element::of<&ScheduleElementReader::loadEvent>( "Event" ).uncounted(),
        };
        _bUnknownIdleActivity = SW_FALSE;
        ScheduleElementReader      reader{ *this, root.getSource() };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( reader, root, context, kArrElement );
        resolveReferences( context );
        // 같은 파일의 id 연결은 참조 표가 본다(로드 실패). 코드 등록 이름(활동)은 여기서 보고 같은 정책(로드 실패)으로 맞춘다.
        const bool bActivitiesKnown = validateActivityNames( root.getRawNode(), context ) && _bUnknownIdleActivity == SW_FALSE; // 손 읽기: 표가 읽은 뒤 깊은 <Block> 의 활동 이름만 다시 본다
        return bActivitiesKnown ? result : XMLElementReadResult::makeFailed();
    }

    bool ScheduleCatalog::loadCalendar( const XMLNode& node, ValidationContext& context )
    {
        auto [schema, bSchemaRead] = XMLFields::readProperties<ScheduleConditionSchema>( node, context );
        _conditionSchema           = std::move( schema );
        return bSchemaRead;
    }

    bool ScheduleCatalog::loadPlace( const XMLNode& node, ValidationContext& context, const utf8* pID )
    {
        // 위치 없는 장소를 원점에 두지 않는다.
        auto [place, bPlaceRead] = XMLFields::readProperties<SchedulePlaceDef>( node, context );
        if ( bPlaceRead )
            return GameDataXML::addUnique( place, context, _placeCatalog );
        context.addError( "ScheduleCatalog.PlaceInvalidFieldsSkipped", "place '%#' has invalid fields", pID );
        return false;
    }

    bool ScheduleCatalog::loadSpot( const XMLNode& node, ValidationContext& context, const utf8* pID )
    {
        auto [spot, bSpotRead] = XMLFields::readProperties<ScheduleSpotDef>( node, context );
        if ( bSpotRead == false ) // 종류 · 위치 필수, 수용 >= 1
        {
            context.addError( "ScheduleCatalog.SpotInvalidFieldsSkipped", "spot '%#' has invalid fields", pID );
            return false;
        }
        if ( spot._kind.empty() )
        {
            context.addError( "ScheduleCatalog.SpotNoKindSkipped", "spot '%#' has no kind", pID );
            return false;
        }
        return GameDataXML::addUnique( spot, context, _spotCatalog );
    }

    bool ScheduleCatalog::loadInterrupt( const XMLNode& node, ValidationContext& context, const utf8* pID )
    {
        auto [interrupt, bInterruptRead] = XMLFields::readProperties<ScheduleInterruptDef>( node, context );
        if ( bInterruptRead )
            return GameDataXML::addUnique( interrupt, context, _interruptCatalog );
        context.addError( "ScheduleCatalog.InterruptInvalidFieldsSkipped", "interrupt '%#' has invalid fields", pID );
        return false;
    }

    bool ScheduleCatalog::loadAppointment( const XMLNode& node, ValidationContext& context, const utf8* pID )
    {
        using Internal             = ScheduleCatalogInternal;
        auto [appointment, bValid] = XMLFields::readProperties<ScheduleAppointmentDef>( node, context, &XMLFields::isFieldName<ScheduleConditionParams> );
        appointment._startMinute   = Internal::readClock( node, appointment, appointment._startText, context, pID, bValid ).value_or( -1 );
        appointment._endMinute     = Internal::readClock( node, appointment, appointment._endText, context, pID, bValid ).value_or( -1 );
        bValid                     = appointment._condition.load( node, _conditionSchema, context, pID ) && bValid;
        const bool bBadSpan        = appointment._startMinute < 0 || appointment._endMinute <= appointment._startMinute;
        if ( bValid && bBadSpan )
        {
            context.addError( "Schedule.AppointmentTimeOrder", "appointment '%#' needs start < end", pID );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( appointment, context, _appointmentCatalog );
    }

    bool ScheduleCatalog::readRoutineChildren( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerID, vector<ScheduleRoutineDef>& outListRoutine ) const
    {
        /** 비공개 읽기를 부르므로 함수 안의 형식으로 둔다. */
        struct RoutineReader
        {
            const ScheduleCatalog&      _catalog;
            const XMLSourceText&        _source;
            string_view                 _ownerID;
            vector<ScheduleRoutineDef>& _listRoutine;

            bool readRoutine( const XMLNode& child, ValidationContext& readContext )
            {
                auto [routine, bRoutineRead] = _catalog.readRoutine( child, _source, readContext, _ownerID );
                if ( bRoutineRead )
                    _listRoutine.push_back( std::move( routine ) );
                return bRoutineRead;
            }
        };
        using Element                          = XMLCatalogElement<RoutineReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&RoutineReader::readRoutine>( "Routine" ),
        };
        RoutineReader reader{ *this, source, ownerID, outListRoutine };
        return XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).isClean();
    }

    bool ScheduleCatalog::readBlockChildren( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerName, bool bInRoutine, vector<ScheduleBlockDef>& inoutListBlock ) const
    {
        /** 비공개 읽기를 부르므로 함수 안의 형식으로 둔다. */
        struct BlockReader
        {
            const ScheduleCatalog&    _catalog;
            string_view               _ownerName;
            bool                      _bInRoutine;
            vector<ScheduleBlockDef>& _listBlock;

            bool readBlock( const XMLNode& child, ValidationContext& readContext )
            {
                _catalog.readBlock( child, readContext, _ownerName, _bInRoutine, _listBlock );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<BlockReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&BlockReader::readBlock>( "Block" ),
        };
        BlockReader reader{ *this, ownerName, bInRoutine, inoutListBlock };
        return XMLElementReadResult::readChildren( reader, node, context, kArrElement, source ).isClean();
    }

    bool ScheduleCatalog::loadArchetype( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID )
    {
        auto [archetype, bArchetypeRead] = XMLFields::readProperties<ScheduleArchetypeDef>( node, context );
        if ( bArchetypeRead == false )
            return false;
        const bool bRoutineListRead = readRoutineChildren( node, source, context, pID, archetype._listRoutine );
        return bRoutineListRead && GameDataXML::addUnique( archetype, context, _archetypeCatalog );
    }

    bool ScheduleCatalog::loadNPC( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID )
    {
        auto [npc, bNPCRead] = XMLFields::readProperties<NPCScheduleDef>( node, context );
        if ( bNPCRead == false ) // 속도 >= 0.01 은 PROPERTY 가 본다
        {
            context.addError( "ScheduleCatalog.NpcInvalidFieldsSkipped", "npc '%#' has invalid fields", pID );
            return false;
        }
        if ( npc._idleActivity.empty() )
            npc._idleActivity = hashed_string( "StayHome" ); // 적지 않으면 집에 머문다
        const ScheduleActivityDef* pIdle = getActivityRegistry().findActivity( npc._idleActivity );
        if ( pIdle == nullptr || pIdle->_target != ScheduleActivityTarget::Home )
        {
            context.addError( "ScheduleCatalog.NpcIdleActivityNot", "npc '%#' has idle activity '%#' that is not a home activity - the catalog does not load", pID, npc._idleActivity.c_str() );
            _bUnknownIdleActivity = SW_TRUE; // 코드 등록 이름이라 표가 보지 못한다 — 블록의 활동과 같은 정책(로드 실패)
            return false;
        }
        const bool bRoutineListRead = readRoutineChildren( node, source, context, pID, npc._listRoutine );
        return bRoutineListRead && GameDataXML::addUnique( npc, context, _npcCatalog );
    }

    bool ScheduleCatalog::loadEvent( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, const utf8* pID )
    {
        auto [event, bValid] = XMLFields::readProperties<ScheduleEventDef>( node, context, &XMLFields::isFieldName<ScheduleConditionParams> );
        bValid               = event._condition.load( node, _conditionSchema, context, pID ) && bValid;
        if ( bValid == false )
        {
            context.addError( "ScheduleCatalog.EventInvalidFieldsSkipped", "event '%#' has invalid fields", pID );
            return false;
        }
        const bool bBlocksRead = readBlockChildren( node, source, context, pID, false, event._listBlock );
        warnOverlappingBlocks( event._listBlock, context, pID );
        return bBlocksRead && GameDataXML::addUnique( event, context, _eventCatalog );
    }

    PropertyReadResult<ScheduleRoutineDef> ScheduleCatalog::readRoutine( const XMLNode& node, const XMLSourceText& source, ValidationContext& context, string_view ownerName ) const
    {
        PropertyReadResult<ScheduleRoutineDef> read    = XMLFields::readProperties<ScheduleRoutineDef>( node, context, &XMLFields::isFieldName<ScheduleConditionParams> );
        ScheduleRoutineDef&                    routine = read._value;
        if ( routine._id.empty() )
        {
            context.addError( "ScheduleCatalog.RoutineWithoutIdSkipped", "'%#' has a <Routine> without an id", ownerName );
            read._bValid = false;
        }
        read._bValid = routine._condition.load( node, _conditionSchema, context, ownerName ) && read._bValid;
        read._bValid = readBlockChildren( node, source, context, ownerName, true, routine._listBlock ) && read._bValid;
        warnOverlappingBlocks( routine._listBlock, context, ownerName );
        return read;
    }

    void ScheduleCatalog::readBlock( const XMLNode& node, ValidationContext& context, string_view ownerName, bool bInRoutine, vector<ScheduleBlockDef>& inoutListBlock ) const
    {
        ScheduleBlockDef block;
        int32            tailEndMinute{ -1 };
        if ( readSingleBlock( node, context, ownerName, bInRoutine, block, tailEndMinute ) == false )
            return;
        inoutListBlock.push_back( block );
        if ( tailEndMinute > 0 )
        {
            // 자정을 넘는 칸의 다음 날 새벽 쪽이다 — 같은 활동 · 장소 · 조건이고 0:00 에서 시작한다.
            ScheduleBlockDef tail        = block;
            tail._startMinute            = 0;
            tail._endMinute              = tailEndMinute;
            tail._onStart                = GameActionCall{}; // 나뉘어도 활동은 하나다 — 시작은 앞 칸, 끝은 뒤 칸에서 한 번씩 부른다
            inoutListBlock.back()._onEnd = GameActionCall{};
            inoutListBlock.push_back( tail );
        }
    }

    bool ScheduleCatalog::readSingleBlock( const XMLNode& node, ValidationContext& context, string_view ownerName, bool bInRoutine, ScheduleBlockDef& outBlock,
                                           int32& outTailEndMinute ) const
    {
        using Internal   = ScheduleCatalogInternal;
        outTailEndMinute = -1;
        // 시각은 시계 표기이고 자정 넘김은 칸이 아니라 시각을 고치는 표시다. 이 칸의 판정은 문맥에 적고 칸을 다 본 자리에서 낸다.
        auto [blockDef, bPropertiesValid] = XMLFields::readProperties<ScheduleBlockDef>( node, context, &XMLFields::isFieldName<ScheduleConditionParams> );
        outBlock                          = std::move( blockDef );
        bPropertiesValid                  = outBlock._condition.load( node, _conditionSchema, context, ownerName ) && bPropertiesValid;
        if ( node.hasAttribute( XMLFields::getFieldAttributeName( outBlock, outBlock._onStartText ).c_str() ) )
            bPropertiesValid = GameActionCall::compileText( outBlock._onStartText, context.getSourceLabel(), outBlock._onStart ) && bPropertiesValid;
        if ( node.hasAttribute( XMLFields::getFieldAttributeName( outBlock, outBlock._onEndText ).c_str() ) )
            bPropertiesValid = GameActionCall::compileText( outBlock._onEndText, context.getSourceLabel(), outBlock._onEnd ) && bPropertiesValid;
        if ( bPropertiesValid == false )
        {
            context.addError( "ScheduleCatalog.BlockInvalidFieldsSkipped", "'%#' has a block with invalid fields - skipped", ownerName );
            return false;
        }

        // 모르는 활동 · 장소는 로드 실패다(활동은 `validateActivityNames`, 장소는 참조 표가 남긴다) — 여기서는 그 칸만 빼고 다시 알리지 않는다.
        const ScheduleActivityDef* pActivity     = getActivityRegistry().findActivity( outBlock._activity );
        const bool                 bUnknownPlace = outBlock._place.empty() == false && findPlace( outBlock._place ) == nullptr;
        if ( pActivity == nullptr || bUnknownPlace )
            return false;

        bool bValid = true;
        switch ( pActivity->_target )
        {
            case ScheduleActivityTarget::Place:
            case ScheduleActivityTarget::Wander:
            {
                if ( outBlock._place.empty() )
                {
                    context.addError( "Schedule.BlockWithoutPlace", "'%#' has a %# block without a place", ownerName, outBlock._activity.c_str() );
                    return false;
                }
                break;
            }
            case ScheduleActivityTarget::SmartObject:
            {
                if ( outBlock._objectKind.empty() )
                {
                    context.addWarning( "Schedule.BlockWithoutObjectKind", "'%#' has a %# block without an objectKind - skipped", ownerName, outBlock._activity.c_str() );
                    return false;
                }
                break;
            }
            case ScheduleActivityTarget::Appointment:
            {
                if ( bInRoutine == false )
                {
                    context.addWarning( "ScheduleCatalog.BlockAppointmentOutsideRoutine", "'%#' has a %# block outside a routine - skipped", ownerName, outBlock._activity.c_str() );
                    return false;
                }
                const ScheduleAppointmentDef* pAppointment = findAppointment( outBlock._appointment );
                if ( pAppointment == nullptr )
                    return false; // 모르는 약속은 참조 표가 남기고 로드를 실패시킨다(빈 약속은 Required 가 아니라 여기서 빠진다)
                if ( outBlock._startText.empty() == false || outBlock._endText.empty() == false )
                    context.addWarning( "ScheduleCatalog.BlockOwnStartEnd", "'%#' has a %# block with its own start/end - the appointment's time is used", ownerName, outBlock._activity.c_str() );
                outBlock._startMinute = pAppointment->_startMinute;
                outBlock._endMinute   = pAppointment->_endMinute;
                outBlock._place       = pAppointment->_place;
                return true;
            }
            case ScheduleActivityTarget::Home:
            {
                break;
            }
        }
        outBlock._startMinute = Internal::readClock( node, outBlock, outBlock._startText, context, ownerName, bValid ).value_or( -1 );
        outBlock._endMinute   = Internal::readClock( node, outBlock, outBlock._endText, context, ownerName, bValid ).value_or( -1 );
        // `overnight="true"` 인 칸은 끝이 시작보다 이른 것이 정상이다(22:00–6:00, 자정을 넘는다). 끝이 0:00 이면 24:00 으로 읽는다.
        // 표시가 없는 칸의 start ≥ end 는 실수라서 아래에서 경고하고 뺀다.
        const bool bWrapsMidnight = bValid && outBlock._bOvernight && outBlock._startMinute > 0 && 0 <= outBlock._endMinute &&
                                    outBlock._endMinute < outBlock._startMinute;
        if ( bWrapsMidnight )
        {
            outTailEndMinute    = outBlock._endMinute;
            outBlock._endMinute = constant::time::kMinutesPerDay;
            if ( outTailEndMinute == 0 )
                outTailEndMinute = -1; // 24:00 에서 끝나는 칸일 뿐, 새벽 쪽은 없다
        }
        const bool bBadSpan = outBlock._startMinute < 0 || outBlock._endMinute <= outBlock._startMinute;
        if ( bValid && bBadSpan )
        {
            context.addWarning( "Schedule.BlockTimeOrder", "'%#' has a %# block that needs start < end - skipped", ownerName, outBlock._activity.c_str() );
            bValid = false;
        }
        return bValid;
    }

    void ScheduleCatalog::warnOverlappingBlocks( const vector<ScheduleBlockDef>& listBlock, ValidationContext& context, string_view ownerName ) const
    {
        // 조건이 없는 칸끼리 겹치면 늘 뒤 칸이 지므로 실수다. 조건이 있는 칸은 "그 조건이면 이것" 이라 겹쳐도 되고(앞 칸이 이긴다),
        // 약속 칸은 약속의 우선순위로 그 시간을 덮는 것이라 겹쳐도 된다(약속이 깨지면 아래 칸이 드러난다).
        vector<int32> listOrder;
        for ( int32 blockIndex = 0; blockIndex < static_cast<int32>( listBlock.size() ); ++blockIndex )
        {
            const ScheduleBlockDef& block = listBlock[static_cast<size_t>( blockIndex )];
            if ( block._condition.isEmpty() && block._appointment.empty() )
                listOrder.push_back( blockIndex );
        }
        VectorUtil::sort<SortStability::Stable>( listOrder, ScheduleCatalogInternal::BlockStartLess{ &listBlock } );
        for ( size_t orderIndex = 1; orderIndex < listOrder.size(); ++orderIndex )
        {
            const ScheduleBlockDef& previous = listBlock[static_cast<size_t>( listOrder[orderIndex - 1] )];
            const ScheduleBlockDef& current  = listBlock[static_cast<size_t>( listOrder[orderIndex] )];
            if ( current._startMinute < previous._endMinute )
                context.addWarning( "Schedule.BlocksOverlap", "'%#' has overlapping blocks (%# and %#)", ownerName, previous._activity.c_str(), current._activity.c_str() );
        }
    }

    void ScheduleCatalog::resolveReferences( ValidationContext& context )
    {
        // 묶음 순환 — 부모를 묶음 수보다 많이 따라가면 순환이다. 그 묶음의 부모를 끊는다.
        const size_t archetypeCount = _archetypeCatalog.getCount();
        for ( size_t archetypeIndex = 0; archetypeIndex < archetypeCount; ++archetypeIndex )
        {
            ScheduleArchetypeDef archetype = _archetypeCatalog.getAt( archetypeIndex );
            hashed_string        current   = archetype._parent;
            size_t               step      = 0;
            for ( ; step <= archetypeCount && current.empty() == false && current != archetype._id; ++step )
            {
                const ScheduleArchetypeDef* pParent = findArchetype( current );
                if ( pParent == nullptr )
                    break; // 모르는 부모는 참조 표가 남기고 로드를 실패시킨다
                current = pParent->_parent;
            }
            const bool bCycle = current.empty() == false && ( current == archetype._id || step > archetypeCount );
            if ( bCycle )
            {
                context.addWarning( "Schedule.ArchetypeParentCycle", "archetype '%#' is part of a parent cycle - parent dropped", archetype._id.c_str() );
                archetype._parent = hashed_string{};
                (void)_archetypeCatalog.replace( archetype );
            }
        }

        // NPC 루틴 — 자기 것 다음에 묶음 사슬의 것(같은 id 는 가까운 쪽이 덮는다). 약속 참가자를 모은다.
        vector<vector<hashed_string>> listAttendeePerAppointment( _appointmentCatalog.getCount() );
        for ( size_t npcIndex = 0; npcIndex < _npcCatalog.getCount(); ++npcIndex )
        {
            NPCScheduleDef        npc = _npcCatalog.getAt( npcIndex );
            vector<hashed_string> listRoutineID;
            for ( const ScheduleRoutineDef& routine : npc._listRoutine )
            {
                listRoutineID.push_back( routine._id );
            }
            hashed_string current = npc._archetype;
            for ( size_t step = 0; step <= archetypeCount && current.empty() == false; ++step )
            {
                const ScheduleArchetypeDef* pArchetype = findArchetype( current );
                if ( pArchetype == nullptr )
                    break;
                for ( const ScheduleRoutineDef& routine : pArchetype->_listRoutine )
                {
                    if ( VectorUtil::addUnique( listRoutineID, routine._id ) == false )
                        continue;
                    npc._listRoutine.push_back( routine );
                }
                current = pArchetype->_parent;
            }
            for ( const ScheduleRoutineDef& routine : npc._listRoutine )
            {
                for ( const ScheduleBlockDef& block : routine._listBlock )
                {
                    const optional<int32> appointmentIndex = _appointmentCatalog.findIndex( block._appointment );
                    if ( block._appointment.empty() || appointmentIndex.has_value() == false )
                        continue;
                    vector<hashed_string>& listAttendee = listAttendeePerAppointment[static_cast<size_t>( *appointmentIndex )];
                    VectorUtil::addUnique( listAttendee, npc._id );
                }
            }
            (void)_npcCatalog.replace( npc );
        }
        for ( size_t appointmentIndex = 0; appointmentIndex < _appointmentCatalog.getCount(); ++appointmentIndex )
        {
            ScheduleAppointmentDef appointment = _appointmentCatalog.getAt( appointmentIndex );
            appointment._listAttendee          = listAttendeePerAppointment[appointmentIndex];
            if ( appointment._listAttendee.size() < 2 )
            {
                context.addWarning( "ScheduleCatalog.AppointmentReferencedNpcMeeting", "appointment '%#' is referenced by %# npc(s) - a meeting needs two", appointment._id.c_str(),
                                    static_cast<uint32>( appointment._listAttendee.size() ) );
            }
            (void)_appointmentCatalog.replace( appointment );
        }
    }

    bool ScheduleCatalog::validateActivityNames( const XMLNode& root, ValidationContext& context ) const
    {
        const ScheduleActivityRegistry& registry = getActivityRegistry();
        bool                            bKnown   = true;
        ScheduleCatalogInternal::visitBlocks( root, [&]( const XMLNode& block )
        {
            ValidationContext discarded;
            const string      activity = XMLFields::readProperties<ScheduleBlockActivityParams>( block, discarded, &ScheduleCatalogInternal::acceptAnyName )._value._activity;
            if ( activity.empty() == false && registry.findActivity( hashed_string( activity ) ) != nullptr )
                return;
            context.addError( "Schedule.BlockActivityUnknown", "a <Block> names an unknown activity '%#' - the catalog does not load", activity.c_str() );
            bKnown = false;
        } );
        return bKnown;
    }
} // namespace sw

namespace sw
{
    /** @brief `ScheduleCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Schedules, ScheduleCatalog, SW_GAME_API, ScheduleCatalog::kAssetType.withLoader( AssetTypeLoader::of<ScheduleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
