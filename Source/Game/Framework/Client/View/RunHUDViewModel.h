/**
 * @file RunHUDViewModel.h
 * @brief 한 판(로그라이트 · 덱 빌딩) HUD 문서(`run_hud.ui.xml`)가 보이는 글 세 줄입니다 — 현황, 고른 자리의 이름, 이야기 한 줄(죽음 대사).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RunHUDViewModel
     * @brief 클라이언트 뷰 컴포넌트가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Run HUD View Model" )
    class SW_GAME_API RunHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 세 줄을 넣습니다. 값이 같으면 알리지 않으므로 매 프레임 불러도 됩니다. */
        void setLines( const string& status, const string& choice, const string& dialogue );

    private:
        PROPERTY( DisplayName = "Status", Tooltip = "HP, level and money of the run (plain text)" )
        string _status{};
        PROPERTY( DisplayName = "Choice", Tooltip = "Name of the picked slot (plain text)" )
        string _choice{};
        PROPERTY( DisplayName = "Dialogue", Tooltip = "Line shown after a death (plain text)" )
        string _dialogue{};
    };
} // namespace sw
