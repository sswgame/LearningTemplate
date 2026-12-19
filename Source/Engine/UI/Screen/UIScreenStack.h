/**
 * @file UIScreenStack.h
 * @brief UI 화면 스택(`UIScreenStack`)입니다. 화면을 그리기 순서(레이어, 쌓인 순서)로 들고 화면 핸들 번호를 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Screen/UIScreenDef.h"

namespace sw
{
    class UIScreen;

    /**
     * @class UIScreenStack
     * @brief 올린 화면 목록입니다. 그리기 순서는 레이어 순서, 같은 레이어 안에서는 쌓인 순서이고 입력은 그 역순입니다.
     * @details 언리얼 CommonUI 의 `UCommonActivatableWidgetStack` 이 레이어마다 위젯을 쌓는 자리다. 활성 화면 · 포커스 · 닫기 지연은
     *          `UISubsystem` 이 정하고, 이 형식은 목록과 번호만 맡는다. 문서 묶음(`UIScreenDocuments`)도 다시 읽기 알림 때 이 목록을 돈다.
     */
    class SW_API UIScreenStack final
    {
    public:
        UIScreenStack();
        ~UIScreenStack();
        UIScreenStack( const UIScreenStack& )            = delete;
        UIScreenStack& operator=( const UIScreenStack& ) = delete;

        /** @brief 새 화면 핸들입니다. 스택 밖 화면(`UIScreenDocuments::createScreen`)도 같은 번호 줄을 쓴다. 번호는 다시 쓰지 않는다. */
        UIScreenHandle allocateHandle() { return UIScreenHandle{ _handleAllocator.allocate() }; }
        /** @brief @p screen 을 그 레이어의 맨 위에 끼웁니다. 쌓인 순서를 매기고 끼운 자리를 반환합니다. */
        uint32 insert( unique_ptr<UIScreen> screen );
        /** @brief 자리 @p index 의 화면을 목록에서 빼서 돌려줍니다. */
        [[nodiscard]] unique_ptr<UIScreen> removeAt( uint32 index );
        /** @brief 핸들 @p handle 의 화면입니다. 없으면 nullptr 입니다. */
        UIScreen* find( UIScreenHandle handle ) const;
        /** @brief 그리기 순서의 화면 목록입니다. */
        const vector<unique_ptr<UIScreen>>& getScreens() const { return _listScreen; }

        /**
         * @brief 입력을 받을 수 있는 화면 범위의 아래 끝 색인입니다. 위에서부터 보아 처음 만나는 입력 차단 화면(`receivesInput` 이고 `shouldBlockLowerInput`)의 색인, 없으면 0 이다.
         * @details 포인터 대상 찾기(`UIInputRouter`)와 접근성 화면 모으기(`UIAccessibilitySubsystem`)가 이 색인 위에서 `UIScreen::receivesInput` 인 화면만 본다.
         */
        static uint32 getInputBarrierIndex( const vector<unique_ptr<UIScreen>>& listScreen );

    private:
        vector<unique_ptr<UIScreen>> _listScreen;      ///< 그리기 순서(레이어, 쌓인 순서)로 정렬한 목록
        IDAllocator<uint32>          _handleAllocator; ///< 화면 핸들 번호
        uint32                       _nextPushOrder;   ///< 다음에 올릴 화면의 쌓인 순서
    };
} // namespace sw
