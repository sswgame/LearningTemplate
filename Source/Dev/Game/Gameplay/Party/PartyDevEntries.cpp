#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PartyDevEntries
     * @brief `PartyComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PartyDevEntries final : DevEntryExtension<PartyDevEntries, PartyComponent>
    {
        REFLECT_BODY();

        /** @brief 개발 명령 `party.activate <object> <id>` — 대기 중인 일원을 편성에 넣습니다. */
        FUNCTION( DevCommand = "party.activate", Tooltip = "Put a member into the active party" )
        bool activateByName( const hashed_string& id ) { return ReflectedMethod<bool( const hashed_string&, bool )>::call( getTarget(), "setMemberActive", id, true ); }
        /** @brief 개발 명령 `party.deactivate <object> <id>` — 일원을 편성에서 빼 대기시킵니다. */
        FUNCTION( DevCommand = "party.deactivate", Tooltip = "Move a member out of the active party" )
        bool deactivateByName( const hashed_string& id ) { return ReflectedMethod<bool( const hashed_string&, bool )>::call( getTarget(), "setMemberActive", id, false ); }
        FUNCTION( DevCommand = "party.dismiss", Tooltip = "Dismiss a member by id" )
        bool dismissByName( const hashed_string& id ) { return ReflectedMethod<bool( const hashed_string& )>::call( getTarget(), "dismiss", id ); }
        FUNCTION( Watch = "Party.ActiveCount", Tooltip = "Members that are out (companions and pets)" )
        int32 getActiveCount() const
        {
            int32 count = 0;
            for ( const PartyMember& member : getTarget().getMembers() )
            {
                count += member._bActive ? 1 : 0;
            }
            return count;
        }
        FUNCTION( Watch = "Party.MemberCount", Tooltip = "Recruited members including reserves" )
        int32 getMemberCount() const { return static_cast<int32>( getTarget().getMembers().size() ); }
        FUNCTION( Watch = "Party.Order", Tooltip = "PartyOrder of the member named by key; no value when not a member" )
        optional<PartyOrder> findOrder( const hashed_string& id ) const
        {
            const PartyMember* pMember = getTarget().findMember( id );
            if ( pMember == nullptr )
                return nullopt;
            return pMember->_order;
        }
    };
} // namespace sw

#include "PartyDevEntries.cpp.gen.inl"
