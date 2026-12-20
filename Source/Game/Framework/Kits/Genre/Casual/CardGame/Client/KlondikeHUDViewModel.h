/**
 * @file KlondikeHUDViewModel.h
 * @brief 클론다이크 HUD 문서(`klondike.ui.xml`)가 보이는 값입니다 — 클라이언트 뷰 컴포넌트는 판을 넣기만 하고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Presentation/UIViewModel.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class KlondikeGame;

    /**
     * @class KlondikeHUDViewModel
     * @brief 클론다이크 판의 글 모습입니다. `KlondikeViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 게임 스레드만.
     * @details 카드는 기호 글이다(`CardPile::makeStandardCardText`). 위 줄은 스톡 장수 · 웨이스트 맨 위 · 파운데이션 넷의 맨 위이고, 열마다 한 줄에 뒤집힌 장수(`N#`)와 앞면 카드를 아래에서 위로 적는다.
     *          고른 출발 자리 앞에 `>` 를 붙인다. 세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 바인딩은 바뀐 칸만 쓴다.
     */
    REFLECT( DisplayName = "Klondike HUD View Model" )
    class SW_KIT_CLIENT_API KlondikeHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY();

        REFLECT_TYPE_INFO_OVERRIDE();

        /** @brief 판 @p game 과 고른 출발 자리 @p selectedSource(`KlondikeGameModeComponent::kWasteSource` 가 웨이스트), 판 결과 @p result 를 글로 풀어 넣습니다. */
        void setBoard( const KlondikeGame& game, int32 selectedSource, MatchResult result );

    private:
        PROPERTY( DisplayName = "Header", Tooltip = "Stock count, waste top and the four foundation tops (plain text)" )
        string _header{};
        PROPERTY( DisplayName = "Column 0" )
        string _column0{};
        PROPERTY( DisplayName = "Column 1" )
        string _column1{};
        PROPERTY( DisplayName = "Column 2" )
        string _column2{};
        PROPERTY( DisplayName = "Column 3" )
        string _column3{};
        PROPERTY( DisplayName = "Column 4" )
        string _column4{};
        PROPERTY( DisplayName = "Column 5" )
        string _column5{};
        PROPERTY( DisplayName = "Column 6" )
        string _column6{};
        PROPERTY( DisplayName = "Status", Tooltip = "Move count, then WIN or LOSE when the deal is over (plain text)" )
        string _status{};
    };
} // namespace sw
