#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Online/Client/HubCashShopComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubCashShopField{};
        template <>
        constexpr PrivateField<&HubCashShopComponent::_replyState> kHubCashShopField<struct ReplyState>{};
    } // namespace

    /**
     * @struct HubCashShopDevEntries
     * @brief `HubCashShopComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubCashShopDevEntries final : DevEntryExtension<HubCashShopDevEntries, HubCashShopComponent>
    {
        REFLECT_BODY();

        /** @brief 마지막 거래 요청의 결과 이름입니다. 거절도 남습니다. 비면 아직 답이 없습니다. 새로 고침의 거절은 화면 줄만 보입니다(`HubReplyState`). */
        FUNCTION( Watch = "Hub.CashShopLastReply", Tooltip = "Outcome name of the last trade request of this counter" )
        string getLastReply() const { return kHubCashShopField<ReplyState>.read( getTarget() )->_lastResult; }
    };
} // namespace sw

#include "HubCashShopDevEntries.cpp.gen.inl"
