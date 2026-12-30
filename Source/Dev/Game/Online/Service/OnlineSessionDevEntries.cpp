#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kOnlineSessionField{};
        template <>
        constexpr PrivateField<&OnlineSessionSubsystem::_client> kOnlineSessionField<struct Client>{};
        template <>
        constexpr PrivateField<&OnlineSessionSubsystem::_listClient> kOnlineSessionField<struct ListClient>{};
    } // namespace

    /**
     * @struct OnlineSessionDevEntries
     * @brief `OnlineSessionSubsystem` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct OnlineSessionDevEntries final : DevEntryExtension<OnlineSessionDevEntries, OnlineSessionSubsystem>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Online.SessionState", Tooltip = "OnlineClientState name of the online session" )
        OnlineClientState getState() const { return kOnlineSessionField<Client>.read( getTarget() ).getState(); }
        FUNCTION( Watch = "Online.SessionClientCount", Tooltip = "Kit clients the online session built from the loaded kits" )
        int32 getClientCount() const { return static_cast<int32>( kOnlineSessionField<ListClient>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "OnlineSessionDevEntries.cpp.gen.inl"
