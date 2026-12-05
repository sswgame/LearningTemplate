/**
 * @file EditorPopup.h
 * @brief 모달 및 비도킹 플로팅 에디터 팝업 인터페이스 (Common/GUI 계층)
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw::editor
{
    /**
     * @class EditorPopup
     * @brief 모달 · 플로팅 팝업 창의 추상 기반 인터페이스입니다.
     */
    class EditorPopup
    {
    public:
        virtual ~EditorPopup() = default;

        /** @brief 팝업의 고유 식별자(ID)를 반환합니다. */
        virtual const utf8* getPopupID() const = 0;

        /** @brief 팝업의 표시 타이틀을 반환합니다. 기본값은 ID와 동일합니다. */
        virtual const utf8* getPopupTitle() const { return getPopupID(); }

        /** @brief 팝업이 열려 있는지 여부를 반환합니다. */
        bool isOpen() const { return _bOpen == SW_TRUE; }

        /** @brief 팝업을 엽니다. */
        void open()
        {
            if ( _bOpen == SW_FALSE )
            {
                _bOpen = SW_TRUE;
                onOpen();
            }
        }

        /** @brief 팝업을 닫습니다. */
        void close()
        {
            if ( _bOpen == SW_TRUE )
            {
                _bOpen = SW_FALSE;
                onClose();
            }
        }

        /** @brief 팝업 열림/닫힘 상태를 토글합니다. */
        void toggle()
        {
            if ( _bOpen == SW_TRUE )
                close();
            else
                open();
        }

        /** @brief 팝업 열림 상태를 직접 설정합니다. */
        void setOpen( bool bOpen )
        {
            if ( bOpen )
                open();
            else
                close();
        }

        /**
         * @brief 팝업을 그리는 진입점입니다(열려 있으면 drawContent 를 부릅니다).
         * @details ImGui 의 `p_open` 에는 이 프레임의 복사본을 넘기고, 창이 그것을 false 로 쓰면 `close()` 로 닫는다. 열림 칸의 주소를 넘기면
         *          X 버튼 · Esc 가 `close()` 를 지나지 않아 `onClose()` 가 빠진다.
         */
        void draw()
        {
            if ( _bOpen == SW_FALSE )
                return;
            bool bKeepOpen = true;
            drawContent( bKeepOpen );
            if ( bKeepOpen == false )
                close();
        }

    protected:
        explicit EditorPopup( bool bOpenByDefault = false )
            : _bOpen{ bOpenByDefault ? SW_TRUE : SW_FALSE }
        {
        }

        /** @brief 팝업 본문을 렌더링합니다. 창이 닫기를 요청하면 @p inoutKeepOpen 을 false 로 씁니다(ImGui `p_open` 에 `&inoutKeepOpen` 을 넘긴다). */
        virtual void drawContent( bool& inoutKeepOpen ) = 0;

        /** @brief 팝업이 열릴 때 불립니다. */
        virtual void onOpen() {}

        /** @brief 팝업이 닫힐 때 불립니다. */
        virtual void onClose() {}

    private:
        uint8 _bOpen : 1; ///< `open()` · `close()` 로만 바꾼다(훅이 짝으로 돈다)
    };
} // namespace sw::editor
