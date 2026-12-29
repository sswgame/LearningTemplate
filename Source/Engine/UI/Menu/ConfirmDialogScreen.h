/**
 * @file ConfirmDialogScreen.h
 * @brief 공통 확인 대화 상자입니다. 제목 · 본문 · [확인] · [취소] 를 보이고 고른 답을 델리게이트로 한 번 알립니다(엔진 문서 `EngineDefaultAssets::_uiConfirmDialog`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 확인 대화 상자의 답입니다. */
    ENUM()
    enum class ConfirmDialogResult : uint8
    {
        Accepted = 0, ///< [확인]
        Cancelled,    ///< [취소] · 뒤로 가기(`UI.Back`, Esc, 패드 B)
    };

    /**
     * @struct ConfirmDialogDesc
     * @brief 대화 상자에 보일 글과 성격입니다. 글 넷은 모두 필수이며 현지화 키 · 메시지(`LocalizedMessage`) · 원문입니다(`TextWidget::setText` 와 같은 규칙 — 바인딩이 문화권으로 해석한다).
     */
    struct ConfirmDialogDesc
    {
        string _title{};
        string _message{};
        string _acceptText{};
        string _cancelText{};
        bool   _bFocusCancel{ false }; ///< 기본 포커스를 [취소]에 둔다 — [확인]이 되돌릴 수 없는 일일 때(연달아 누른 확인 키가 지우지 않게)
    };

    /** @class ConfirmDialogViewModel @brief 대화 상자 문서가 `{bind:_title}` · `_message` · `_acceptText` · `_cancelText` 로 읽는 값입니다. */
    REFLECT()
    class SW_API ConfirmDialogViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        void apply( const ConfirmDialogDesc& desc );

    private:
        PROPERTY( DisplayName = "Title" )
        string _title{};
        PROPERTY( DisplayName = "Message" )
        string _message{};
        PROPERTY( DisplayName = "Accept Text" )
        string _acceptText{};
        PROPERTY( DisplayName = "Cancel Text" )
        string _cancelText{};
    };

    /**
     * @class ModalDialogScreen
     * @brief 확인 · 취소로 한 번 답하는 모달 창의 바탕입니다(`ConfirmDialogScreen` · `QuantityDialogScreen`). 명령 `Accept` · `Cancel` 과 뒤로 가기를 답으로 바꾼다.
     * @details 답은 정확히 한 번이다 — 같은 프레임에 두 단추를 눌러도, 닫기 애니메이션 동안 다시 눌러도 두 번째는 버린다(구매 확인의 중복 누름).
     *          파생은 `answer` 에서 화면을 닫고 델리게이트를 부른다(`invokeOnce`).
     */
    REFLECT( Abstract )
    class SW_API ModalDialogScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        // 문서의 두 단추 이름이자 명령 글이다(명령 글은 아래 명령 함수 `accept` · `cancel` 의 이름이다). 배열이라야 `hashed_string( kAcceptCommand )` 이 컴파일 때 해시가 된다.
        static constexpr utf8 kAcceptCommand[] = "Accept";
        static constexpr utf8 kCancelCommand[] = "Cancel";

        ModalDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~ModalDialogScreen() override;

        // 문서의 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        FUNCTION( Category = "Dialog Command", Tooltip = "Answer accepted" )
        void accept();
        FUNCTION( Category = "Dialog Command", Tooltip = "Answer cancelled" )
        void cancel();
        /** @brief 뒤로 가기는 취소입니다. */
        bool onBack() override;

    protected:
        /** @brief 처음 한 번만 답합니다(`answer`). */
        void finish( ConfirmDialogResult result );
        /** @brief 첫 답입니다. 파생이 화면을 닫고 답을 알린다. */
        virtual void answer( ConfirmDialogResult result ) = 0;

        /** @brief @p inoutDelegate 를 비우고 그 사본을 부릅니다 — 받는 쪽이 새 화면을 열어도 이 객체의 칸을 읽지 않게 한다. */
        template <typename TDelegate, typename... TArgs>
        static void invokeOnce( TDelegate& inoutDelegate, TArgs... args )
        {
            const TDelegate onResult = inoutDelegate;
            inoutDelegate            = TDelegate{};
            if ( onResult.isBound() )
                onResult( args... );
        }

        /** @brief 답을 이미 냈는지입니다(닫기 애니메이션 동안 true). */
        bool hasFinished() const { return _bFinished == SW_TRUE; }

    private:
        friend struct ModalDialogScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        uint8 _bFinished;
    };

    /**
     * @class ConfirmDialogScreen
     * @brief 모달 확인 대화 상자입니다(언리얼 CommonUI 의 `UCommonGameDialog` · Lyra 의 `ULyraConfirmationScreen`, 유니티 · Godot 의 `ConfirmationDialog`).
     * @details 키트 · 게임이 저마다 "정말 끝낼까요?" 창을 다시 만들지 않게 엔진에 하나 둔다. 문서는 명령 `Accept` · `Cancel` 단추를 가진다. 답은 한 번이다(`ModalDialogScreen`).
     *          덮였던 화면의 포커스는 닫힐 때 화면 스택이 돌려준다(`UIScreen::_lastFocused`). 델리게이트는 닫기를 요청한 뒤에 부르므로 그 안에서 새 화면을 열어도 된다.
     */
    class SW_API ConfirmDialogScreen : public ModalDialogScreen
    {
    public:
        using ResultDelegate = Delegate<void( ConfirmDialogResult result )>;

        ConfirmDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~ConfirmDialogScreen() override;

        /**
         * @brief 엔진 확인 대화 상자 문서(`UISubsystem::getEngineDefaultAssets()._uiConfirmDialog.get()`)로 창을 엽니다.
         * @details 글이 하나라도 비었거나 문서가 없으면 오류를 남기고 무효 핸들입니다(빈 단추를 띄우지 않는다). @p onResult 는 묶여 있어야 합니다.
         */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, const ConfirmDialogDesc& desc, const ResultDelegate& onResult );

    protected:
        /** @brief 닫고 답을 알립니다. */
        void answer( ConfirmDialogResult result ) override;

    private:
        friend struct ConfirmDialogScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 이 창에 글 @p desc 와 답을 받을 @p onResult 를 겁니다(`open` 이 문서 화면을 만든 뒤 부른다). 이미 답을 냈으면 아무것도 하지 않습니다. */
        void present( const ConfirmDialogDesc& desc, const ResultDelegate& onResult );

    private:
        ConfirmDialogViewModel _viewModel;
        ResultDelegate         _onResult;
    };
} // namespace sw
