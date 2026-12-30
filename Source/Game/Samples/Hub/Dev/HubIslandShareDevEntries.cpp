#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Online/HubIslandShareComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubIslandShareField{};
        template <>
        constexpr PrivateField<&HubIslandShareComponent::_replyState> kHubIslandShareField<struct ReplyState>{};
    } // namespace

    /**
     * @struct HubIslandShareDevEntries
     * @brief `HubIslandShareComponent` 의 감시 값 가운데 요청 답(`HubIslandShareReplyState`)에서 읽는 것입니다. 칸 그대로인 감시 값은 그 형식의 `PROPERTY( Watch )` 다.
     */
    REFLECT()
    struct HubIslandShareDevEntries final : DevEntryExtension<HubIslandShareDevEntries, HubIslandShareComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "Hub.IslandShareUploads", Tooltip = "Islands of this player the server accepted" )
        int32 getUploadCount() const { return getReplyState().getUploadCount(); }
        FUNCTION( Watch = "Hub.IslandShareListed", Tooltip = "Shared islands in the last list reply" )
        int32 getListedCount() const { return getReplyState().getListedCount(); }
        FUNCTION( Watch = "Hub.IslandShareReports", Tooltip = "Reports of this player the server accepted" )
        int32 getReportCount() const { return getReplyState().getReportCount(); }
        FUNCTION( Watch = "Hub.IslandShareRemoves", Tooltip = "Own shared islands the server removed" )
        int32 getRemoveCount() const { return getReplyState().getRemoveCount(); }
        /** @brief 마지막 공유 요청의 결과 이름입니다(`Ok` · 업무 결과 · 공통 오류). 비면 아직 답이 없습니다. */
        FUNCTION( Watch = "Hub.IslandShareLastReply", Tooltip = "Outcome name of the last island share request" )
        string getLastReply() const { return getReplyState().getResultName(); }

    private:
        const HubIslandShareReplyState& getReplyState() const { return *kHubIslandShareField<ReplyState>.read( getTarget() ); }
    };
} // namespace sw

#include "HubIslandShareDevEntries.cpp.gen.inl"
