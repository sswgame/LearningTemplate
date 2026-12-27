/**
 * @file GhostHuntHUDViewModel.h
 * @brief 유령 사냥 HUD 문서가 보이는 값입니다 — 뷰 컴포넌트가 칸에 값을 넣고(`set`), 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class GhostHuntHUDViewModel
     * @brief 유령 사냥 HUD 의 뷰모델입니다. `GhostHuntViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 글은 문서의 번역 키다 — 여기는 수와 보임만 든다. `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 된다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Ghost Hunt HUD View Model" )
    class SW_KIT_CLIENT_API GhostHuntHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Dark Rooms" )
        int32 _darkRooms{ 0 }; ///< 불을 켜야 할 남은 방 수입니다
        PROPERTY( DisplayName = "Coins" )
        int32 _coins{ 0 }; ///< 모은 동전입니다
        PROPERTY( DisplayName = "Keys" )
        int32 _keys{ 0 }; ///< 가방의 열쇠 수입니다
        PROPERTY( DisplayName = "Health Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _healthRatio{ 0.0f }; ///< 체력 비율입니다
        PROPERTY( DisplayName = "Surge Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _surgeRatio{ 0.0f }; ///< 서지 게이지입니다
    };
} // namespace sw
