#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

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
            /**
             * @brief 시각 칸 @p text(@p def 의 PROPERTY)를 분으로 바꾼다. 적지 않았거나 깨졌으면(깨진 경우 @p inoutbValid 를 내린다) 값이 없다.
             *        없을 때의 값은 호출부가 정한다.
             */
            template <typename TDef>
            [[nodiscard]] static optional<int32> readClock( const TDef& def, const optional<string>& text, ValidationContext& context, string_view ownerName, bool& inoutbValid )
            {
                if ( text.has_value() == false )
                    return nullopt;
                int32 minutes = 0;
                if ( ScheduleCatalog::parseClockMinutes( *text, minutes ) )
                    return minutes;
                context.addWarning( "Schedule.TimeInvalid", "'%#' has an invalid %# time '%#' (expected H:MM in 0:00..24:00)", ownerName,
                                    XMLFields::getFieldAttributeName( def, text ).c_str(), text->c_str() );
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
        };
    } // namespace

    ScheduleLocation SchedulePlaceDef::getLocation() const
    {
        return ScheduleLocation{ _position, _area };
    }

    ScheduleLocation ScheduleSpotDef::getLocation() const
    {
        return ScheduleLocation{ _position, _area };
    }

    ScheduleCatalog::ScheduleCatalog() = default;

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
        const bool  bMinuteValid      = 0 <= minutes && minutes < constant::time::kMinutesPerHour;
        const int32 total             = hours * constant::time::kMinutesPerHour + minutes;
        const bool  bInvalidClockTime = bMinuteValid == false || hours < 0 || total > constant::time::kMinutesPerDay;
        if ( bInvalidClockTime )
            return false;
        outMinutes = total;
        return true;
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
        // 가리켜지는 것을 먼저 읽어 파일 안 순서와 상관없이 이름을 검사한다 — 칸으로 읽는 달력 · 장소 · 자리 · 끼어들기 → 약속 → 묶음 → NPC · 행사.
        using Element                          = XMLCatalogElement<ScheduleCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&ScheduleCatalog::loadAppointment>( "Appointment" ).uncounted(),
            Element::of<&ScheduleCatalog::loadArchetype>( "Archetype" ).uncounted(),
            Element::of<&ScheduleCatalog::loadNPC>( "NPC" ),
            Element::of<&ScheduleCatalog::loadEvent>( "Event" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( *this, root, context, _elementRows.with( kArrElement ) );
        resolveReferences( context );
        return result;
    }

    bool ScheduleCatalog::loadAppointment( const XMLNode& node, ValidationContext& context )
    {
        using Internal             = ScheduleCatalogInternal;
        auto [appointment, bValid] = XMLFields::readProperties<ScheduleAppointmentDef>( node, context );
        const utf8* const pID      = appointment._id.c_str();
        appointment._startMinute   = Internal::readClock( appointment, appointment._startText, context, pID, bValid ).value_or( int32{ constant::InvalidIndex::kInt32 } );
        appointment._endMinute     = Internal::readClock( appointment, appointment._endText, context, pID, bValid ).value_or( int32{ constant::InvalidIndex::kInt32 } );
        bValid                     = appointment._condition.compile( appointment, _conditionSchema, context, pID ) && bValid;
        const bool bBadSpan        = appointment._startMinute < 0 || appointment._endMinute <= appointment._startMinute;
        if ( bValid && bBadSpan )
        {
            context.addError( "Schedule.AppointmentTimeOrder", "appointment '%#' needs start < end", pID );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( appointment, context, _appointmentCatalog );
    }

    bool ScheduleCatalog::loadArchetype( const XMLNode& node, ValidationContext& context )
    {
        auto [archetype, bValid] = XMLFields::readProperties<ScheduleArchetypeDef>( node, context );
        bValid                   = bValid && compileRoutines( archetype._listRoutine, context, archetype._id.c_str() );
        return bValid && GameDataXML::addUnique( archetype, context, _archetypeCatalog );
    }

    bool ScheduleCatalog::loadNPC( const XMLNode& node, ValidationContext& context )
    {
        auto [npc, bValid] = XMLFields::readProperties<NPCScheduleDef>( node, context );
        if ( bValid == false )
            return false;
        if ( npc._idleActivity.empty() )
            npc._idleActivity = hashed_string( "StayHome" ); // 적지 않으면 집에 머문다
        const ScheduleActivityEntry* pIdle = ScheduleActivityRegistry::find( npc._idleActivity.view() );
        if ( pIdle == nullptr || pIdle->_target._bGoesToPlace )
        {
            context.addError( "ScheduleCatalog.NpcIdleActivityNot", "npc '%#' has idle activity '%#' that is not a home activity - the catalog does not load", npc._id.c_str(), npc._idleActivity.c_str() );
            return false;
        }
        return compileRoutines( npc._listRoutine, context, npc._id.c_str() ) && GameDataXML::addUnique( npc, context, _npcCatalog );
    }

    bool ScheduleCatalog::loadEvent( const XMLNode& node, ValidationContext& context )
    {
        auto [event, bValid]  = XMLFields::readProperties<ScheduleEventDef>( node, context );
        const utf8* const pID = event._id.c_str();
        bValid                = event._condition.compile( event, _conditionSchema, context, pID ) && bValid;
        if ( bValid == false )
        {
            context.addError( "ScheduleCatalog.EventInvalidFieldsSkipped", "event '%#' has invalid fields", pID );
            return false;
        }
        compileBlocks( event._listBlock, context, pID, false );
        return GameDataXML::addUnique( event, context, _eventCatalog );
    }

    bool ScheduleCatalog::compileRoutines( vector<ScheduleRoutineDef>& inoutListRoutine, ValidationContext& context, string_view ownerName ) const
    {
        bool bValid = true;
        for ( ScheduleRoutineDef& routine : inoutListRoutine )
        {
            bValid = routine._condition.compile( routine, _conditionSchema, context, ownerName ) && bValid;
            compileBlocks( routine._listBlock, context, ownerName, true );
        }
        return bValid;
    }

    void ScheduleCatalog::compileBlocks( vector<ScheduleBlockDef>& inoutListBlock, ValidationContext& context, string_view ownerName, bool bInRoutine ) const
    {
        vector<ScheduleBlockDef> listCompiled;
        for ( ScheduleBlockDef& block : inoutListBlock )
        {
            int32 tailEndMinute{ constant::InvalidIndex::kInt32 };
            if ( compileBlock( block, context, ownerName, bInRoutine, tailEndMinute ) == false )
                continue;
            listCompiled.push_back( block );
            if ( tailEndMinute > 0 )
            {
                // 자정을 넘는 칸의 다음 날 새벽 쪽이다 — 같은 활동 · 장소 · 조건이고 0:00 에서 시작한다.
                ScheduleBlockDef tail      = block;
                tail._startMinute          = 0;
                tail._endMinute            = tailEndMinute;
                tail._onStart              = GameActionCall{}; // 나뉘어도 활동은 하나다 — 시작은 앞 칸, 끝은 뒤 칸에서 한 번씩 부른다
                listCompiled.back()._onEnd = GameActionCall{};
                listCompiled.push_back( tail );
            }
        }
        inoutListBlock = std::move( listCompiled );
        warnOverlappingBlocks( inoutListBlock, context, ownerName );
    }

    bool ScheduleCatalog::compileBlock( ScheduleBlockDef& inoutBlock, ValidationContext& context, string_view ownerName, bool bInRoutine, int32& outTailEndMinute ) const
    {
        using Internal        = ScheduleCatalogInternal;
        outTailEndMinute      = constant::InvalidIndex::kInt32;
        bool bPropertiesValid = inoutBlock._condition.compile( inoutBlock, _conditionSchema, context, ownerName );
        if ( inoutBlock._onStartText.has_value() )
            bPropertiesValid = GameActionCall::compileText( *inoutBlock._onStartText, context.getSourceLabel(), inoutBlock._onStart ) && bPropertiesValid;
        if ( inoutBlock._onEndText.has_value() )
            bPropertiesValid = GameActionCall::compileText( *inoutBlock._onEndText, context.getSourceLabel(), inoutBlock._onEnd ) && bPropertiesValid;
        if ( bPropertiesValid == false )
        {
            context.addError( "ScheduleCatalog.BlockInvalidFieldsSkipped", "'%#' has a block with invalid fields - skipped", ownerName );
            return false;
        }

        const ScheduleActivityEntry* pActivity = ScheduleActivityRegistry::find( inoutBlock._activity.view() );
        if ( pActivity == nullptr )
        {
            context.addError( "Schedule.BlockActivityUnknown", "'%#' has a <Block> with an unknown activity '%#' - the catalog does not load", ownerName, inoutBlock._activity.c_str() );
            return false;
        }
        if ( inoutBlock._place.empty() == false && findPlace( inoutBlock._place ) == nullptr )
            return false; // 모르는 장소는 참조 표가 남기고 로드를 실패시킨다

        bool                          bValid = true;
        const ScheduleActivityTarget& target = pActivity->_target;
        if ( target._bNeedsPlace && inoutBlock._place.empty() )
        {
            context.addError( "Schedule.BlockWithoutPlace", "'%#' has a %# block without a place", ownerName, inoutBlock._activity.c_str() );
            return false;
        }
        if ( target._bNeedsObjectType && inoutBlock._objectType.empty() )
        {
            context.addWarning( "Schedule.BlockWithoutObjectType", "'%#' has a %# block without an objectType - skipped", ownerName, inoutBlock._activity.c_str() );
            return false;
        }
        if ( target._bNeedsAppointment )
        {
            if ( bInRoutine == false )
            {
                context.addWarning( "ScheduleCatalog.BlockAppointmentOutsideRoutine", "'%#' has a %# block outside a routine - skipped", ownerName, inoutBlock._activity.c_str() );
                return false;
            }
            const ScheduleAppointmentDef* pAppointment = findAppointment( inoutBlock._appointment );
            if ( pAppointment == nullptr )
                return false; // 모르는 약속은 참조 표가 남기고 로드를 실패시킨다(빈 약속은 Required 가 아니라 여기서 빠진다)
            if ( inoutBlock._startText.has_value() || inoutBlock._endText.has_value() )
                context.addWarning( "ScheduleCatalog.BlockOwnStartEnd", "'%#' has a %# block with its own start/end - the appointment's time is used", ownerName, inoutBlock._activity.c_str() );
            inoutBlock._startMinute = pAppointment->_startMinute;
            inoutBlock._endMinute   = pAppointment->_endMinute;
            inoutBlock._place       = pAppointment->_place;
            return true;
        }
        inoutBlock._startMinute = Internal::readClock( inoutBlock, inoutBlock._startText, context, ownerName, bValid ).value_or( int32{ constant::InvalidIndex::kInt32 } );
        inoutBlock._endMinute   = Internal::readClock( inoutBlock, inoutBlock._endText, context, ownerName, bValid ).value_or( int32{ constant::InvalidIndex::kInt32 } );
        // `overnight="true"` 인 칸은 끝이 시작보다 이른 것이 정상이다(22:00–6:00, 자정을 넘는다). 끝이 0:00 이면 24:00 으로 읽는다.
        // 표시가 없는 칸의 start ≥ end 는 실수라서 아래에서 경고하고 뺀다.
        const bool bWrapsMidnight = bValid && inoutBlock._bOvernight && inoutBlock._startMinute > 0 && 0 <= inoutBlock._endMinute &&
                                    inoutBlock._endMinute < inoutBlock._startMinute;
        if ( bWrapsMidnight )
        {
            outTailEndMinute      = inoutBlock._endMinute;
            inoutBlock._endMinute = constant::time::kMinutesPerDay;
            if ( outTailEndMinute == 0 )
                outTailEndMinute = constant::InvalidIndex::kInt32; // 24:00 에서 끝나는 칸일 뿐, 새벽 쪽은 없다
        }
        const bool bBadSpan = inoutBlock._startMinute < 0 || inoutBlock._endMinute <= inoutBlock._startMinute;
        if ( bValid && bBadSpan )
        {
            context.addWarning( "Schedule.BlockTimeOrder", "'%#' has a %# block that needs start < end - skipped", ownerName, inoutBlock._activity.c_str() );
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

    /** @brief `ScheduleCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Schedules, ScheduleCatalog, SW_GAME_API, ScheduleCatalog::kAssetType.withLoader( AssetTypeLoader::of<ScheduleCatalog>( MemoryTag::Game ) ) );
} // namespace sw
