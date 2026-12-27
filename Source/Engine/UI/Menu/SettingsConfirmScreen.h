/**
 * @file SettingsConfirmScreen.h
 * @brief 설정 확인 카운트다운 창입니다. 화면 방식이나 해상도처럼 `confirm` 가 있는 설정을 적용한 뒤 "유지할까요? 0:15" 를 보여 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class UserSettingsSubsystem;

    /** @class SettingsConfirmViewModel @brief 확인 창이 보여 주는 값입니다. 남은 초를 가집니다(`{bind:_secondsLeft, converter=Seconds}`). */
    REFLECT()
    class SW_API SettingsConfirmViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        void setSecondsLeft( float32 secondsLeft );

    private:
        PROPERTY( DisplayName = "Seconds Left", Units = s )
        float32 _secondsLeft{ 0.0f };
    };

    /**
     * @class SettingsConfirmScreen
     * @brief 확인 대기(`UserSettingsSubsystem::isAwaitingConfirm`) 동안 뜨는 모달입니다. [유지]는 `confirmChanges` 를, [되돌리기]와 뒤로 가기는 지금 되돌리기를 부릅니다.
     * @details 시간이 다 되면 매니저가 스스로 되돌리고(호스트가 프레임마다 `update` 를 부른다), 이 창은 확인 대기가 끝난 것을 보고 스스로 닫는다. 창이 시간을 세지 않는다.
     */
    REFLECT( Abstract )
    class SW_API SettingsConfirmScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        SettingsConfirmScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~SettingsConfirmScreen() override;

        /** @brief 문서 @p documentPath 로 창을 열고 설정 @p settings 의 카운트다운을 붙입니다. 열지 못하면 무효 핸들입니다. */
        static UIScreenHandle open( UISubsystem& ui, UserSettingsSubsystem& settings, string_view documentPath );

        // 문서의 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        FUNCTION( Category = "Settings Confirm Command", Tooltip = "Keep the applied values and close" )
        void keep();
        /** @brief 확인 대기의 남은 시간을 지금 다 써서 되돌립니다(매니저의 시간이 다 된 것과 같은 길). */
        FUNCTION( Category = "Settings Confirm Command", Tooltip = "Revert the applied values now and close" )
        void revert();
        bool onBack() override;
        void onTick( float32 deltaSeconds ) override;

    private:
        SettingsConfirmViewModel _viewModel;
        UserSettingsSubsystem*   _pSettings; ///< 카운트다운을 가진 설정입니다(창보다 오래 사는 엔진 서비스).
    };
} // namespace sw
