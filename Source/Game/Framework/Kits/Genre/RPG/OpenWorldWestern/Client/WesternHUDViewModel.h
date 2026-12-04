/**
 * @file WesternHUDViewModel.h
 * @brief 서부극 HUD 문서가 보이는 값(탑승 상태 글 · 말 스태미나 · 무법자 글)입니다 — 기수 뷰 컴포넌트는 세터만 부르고, 문서의 `{bind:필드}` 가 위젯 칸에 잇습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Engine/Presentation/UIViewModel.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WesternHUDViewModel
     * @brief 서부극 플레이어 HUD 의 뷰모델입니다. `WesternRiderViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 칸은 승마의 것이라 키트가 가집니다. 슈터의 무기 이름 · 체력 칸을 빌려 쓰지 않습니다(한 HUD 에 뷰모델 하나, `HUDControllerComponent::attachViewModel`).
     *          세터는 값이 같으면 알리지 않으므로 매 프레임 불러도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Western HUD View Model" )
    class SW_KIT_CLIENT_API WesternHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY();

        WesternHUDViewModel();
        ~WesternHUDViewModel() override;

        const TypeInfo* getTypeInfo() const override;

        /** @brief 탑승 상태 한 줄입니다(걸어 다니는 중 · 탄 말과 걸음새 · 조작 안내). 현지화하지 않은 글입니다. */
        void setRideStatus( string_view rideStatus );
        /** @brief 말 스태미나(보이는 정수 — 소수는 올림)와 비율(0..1, 막대)입니다. 말에 타지 않았으면 0 입니다. */
        void setStamina( float32 stamina, float32 ratio );
        /** @brief 명예 · 수배 · 현상금 · 가죽 · 돈 · 허기 한 줄입니다. 아무 일도 없으면 빈 글이라 그려지지 않습니다. 현지화하지 않은 글입니다. */
        void setOutlawStatus( string_view outlawStatus );

        const string& getRideStatus() const { return _rideStatus; }
        const string& getOutlawStatus() const { return _outlawStatus; }
        int32         getStamina() const { return _stamina; }
        float32       getStaminaRatio() const { return _staminaRatio; }

    private:
        PROPERTY( DisplayName = "Ride Status", Tooltip = "One line about the ride: on foot, or the horse, its gait and speed" )
        string _rideStatus{};
        PROPERTY( DisplayName = "Outlaw Status", Tooltip = "One line about honor, the law, pelts, money and hunger; empty while nothing happened" )
        string _outlawStatus{};
        PROPERTY( DisplayName = "Stamina" )
        int32 _stamina{ 0 };
        PROPERTY( DisplayName = "Stamina Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _staminaRatio{ 0.0f };
    };
} // namespace sw
