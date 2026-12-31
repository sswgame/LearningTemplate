#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Samples/Hub/Online/Client/HubOnlineKioskComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kHubOnlineKioskField{};
        template <>
        constexpr PrivateField<&HubOnlineKioskComponent::_listRow> kHubOnlineKioskField<struct ListRow>{};
    } // namespace

    /**
     * @struct HubOnlineKioskDevEntries
     * @brief `HubOnlineKioskComponent` 의 감시 값 · 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct HubOnlineKioskDevEntries final : DevEntryExtension<HubOnlineKioskDevEntries, HubOnlineKioskComponent>
    {
        REFLECT_BODY();

        /** @brief 화면의 @p row 번째 줄 단추와 같은 길입니다. 머리 줄 · 없는 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool pickRow( int32 row )
        {
            vector<PanelRow> listRow;
            getTarget().populateRows( listRow );
            if ( VectorUtil::isValidIndex( listRow, row ) == false || listRow[static_cast<size_t>( row )]._command.empty() )
                return false;
            getTarget().handleRow( row );
            return true;
        }
        /** @brief @p action(줄 명령 함수 이름)의 @p nth 번째 줄을 누릅니다. 줄 차례가 데이터에 따라 달라지는 길드 창을 시나리오가 누릅니다. 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool pickAction( const string& action, int32 nth )
        {
            return RowPanelScreen::pressNthRow<&HubOnlineKioskComponent::populateRows, &HubOnlineKioskComponent::handleRow>( getTarget(), hashed_string( action.c_str() ), nth );
        }
        /** @brief 열린 화면의 글 칸에 @p text 를 넣습니다(초대할 이름 · 공지). 화면이나 글 칸이 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "Demo", DevCommand )
        bool typeText( const string& text ) { return getTarget().setInputText( text ); }

        FUNCTION( Watch = "Hub.OnlinePanelOpen", Tooltip = "Whether the online counter screen is open" )
        bool isPanelOpen() const { return getTarget().hasOpenScreen(); }
        FUNCTION( Watch = "Hub.OnlinePanelRows", Tooltip = "Rows of the online counter as last built" )
        int32 countPanelRows() const { return static_cast<int32>( kHubOnlineKioskField<ListRow>.read( getTarget() ).size() ); }
    };
} // namespace sw

#include "HubOnlineKioskDevEntries.cpp.gen.inl"
